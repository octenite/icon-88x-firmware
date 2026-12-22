/*
 * The chained loader, after its self-check (entry.c). Plan sections 6 and 7.
 *
 * Normal start (BOOT_RUN_A): read the request cell, check slot A, jump.
 * Nothing else: no peripheral is written, no interrupt enabled, no flash
 * operation (constraint C3), so the application starts in exactly the
 * state the vendor bootloader left (gate G1). The only register read is
 * CRM_CTRLSTS, which reading does not change.
 *
 * Every other path touches hardware and therefore ends in a system reset,
 * never in a jump: the install (then the next start is a normal one), the
 * update mode (after COMMIT or RESET), and the vendor update request (the
 * flag writer resets).
 *
 * The update mode runs USB polled, with interrupts masked (PRIMASK) for its
 * whole life; TinyUSB's handler is called from the loop. Time comes from
 * the DWT cycle counter. Nothing of this survives the reset that ends it.
 */
#include <stdint.h>

#include "at32f403a_407.h"
#include "boot_cell.h"
#include "boot_layout.h"
#include "config.h"
#include "flow.h"
#include "flash_drv.h"
#include "image.h"
#include "journal.h"
#include "proto.h"
#include "tusb.h"
#include "device/dcd.h"
#include "update_flag.h"
#include "usb_midi.h"
#include "wdt.h"
#ifdef UB_SPIKE
#include "ub_spike.h" /* UB0 size spike only, never flashed */
#endif

#define CRM_CTRLSTS_REG (*(volatile uint32_t *)0x40021024u)
#define PWC_CTRL_REG (*(volatile uint32_t *)0x40007000u)
#define PWC_CTRLSTS_REG (*(volatile uint32_t *)0x40007004u)
#define USB_BASE_ADDR 0x40005C00u
#define UID_BASE 0x1FFFF7E8u
#define CYCLES_PER_MS 192000u /* PLL at 192 MHz, as the vendor bootloader leaves it */
#define DETACH_MS 20u
#define AFTER_REPLY_MS 50u
#define AFTER_REPLY_MAX_MS 2000u

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss;

static volatile boot_cell *const cell = (volatile boot_cell *)BOOT_CELL_ADDR;
static const uint8_t loader_version[4] = BOOT_LOADER_VERSION;

/* --- time: DWT cycle counter, update mode only ---------------------------- */

static uint32_t ms_base, last_cyc;

static void time_start(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    ms_base = 0;
    last_cyc = 0;
}

uint32_t tusb_time_millis_api(void)
{
    const uint32_t c = DWT->CYCCNT;
    const uint32_t d = (c - last_cyc) / CYCLES_PER_MS;
    ms_base += d;
    last_cyc += d * CYCLES_PER_MS;
    return ms_base;
}

static void delay_ms(uint32_t ms)
{
    const uint32_t t0 = tusb_time_millis_api();
    while (tusb_time_millis_api() - t0 < ms) {
        wdt_feed_if_running();
    }
}

/* --- reset and jump -------------------------------------------------------- */

static void __attribute__((noreturn)) system_reset(void)
{
    __DSB();
    SCB->AIRCR = 0x05FA0004u;
    __DSB();
    for (;;) {
    }
}

static void __attribute__((noreturn)) jump(uint32_t base)
{
    const uint32_t sp = ((const volatile uint32_t *)base)[0];
    const uint32_t pc = ((const volatile uint32_t *)base)[1];
    __asm__ __volatile__("msr msp, %0\n\tbx %1" : : "r"(sp), "r"(pc) : "memory");
    __builtin_unreachable();
}

/* --- flash for the pure modules ------------------------------------------ */

static const uint8_t *dev_map(void *ctx, uint32_t addr)
{
    (void)ctx;
    return (const uint8_t *)addr;
}

static int dev_erase(void *ctx, uint32_t addr)
{
    (void)ctx;
    wdt_feed_if_running();
    bflash_arm();
    const int r = bflash_erase(addr);
    bflash_disarm();
    return r;
}

static int dev_program(void *ctx, uint32_t addr, const uint8_t *src, uint32_t n)
{
    (void)ctx;
    wdt_feed_if_running();
    bflash_arm();
    const int r = bflash_program(addr, src, n);
    bflash_disarm();
    return r;
}

/* The supply monitor at its highest level (2.9 V setting: 2.88 V rising,
 * 2.78 V falling, DS Table 15). PVMOF set means the supply is below it. */
static bool dev_supply_ok(void *ctx)
{
    (void)ctx;
    static bool on;
    if (!on) {
        crm_periph_clock_enable(CRM_PWC_PERIPH_CLOCK, TRUE);
        /* PWC_CTRL: PVMSEL [7:5] = 7 (2.9 V), PVMEN [4] (at32f403a_407_pwc.h) */
        PWC_CTRL_REG = (PWC_CTRL_REG & ~0xF0u) | (7u << 5) | (1u << 4);
        for (volatile uint32_t i = 0; i < 2000u; i++) { /* > 10 us settle */
        }
        on = true;
    }
    return !(PWC_CTRLSTS_REG & (1u << 2)); /* PVMOF */
}

static const flash_ops dev_flash = {dev_map, dev_erase, dev_program, dev_supply_ok, 0};

static journal jr; /* loaded by boot_flow; IDENTIFY and COMMIT use it */

/* --- update mode ------------------------------------------------------------ */

void dcd_connect(uint8_t rhport)
{
    (void)rhport;
    *(volatile uint32_t *)(USB_BASE_ADDR + 0x40) &= ~(1u << 1);
    *(volatile uint32_t *)(USB_BASE_ADDR + 0x60) &= ~(1u << 1);
}

void dcd_disconnect(uint8_t rhport)
{
    (void)rhport;
    *(volatile uint32_t *)(USB_BASE_ADDR + 0x40) |= (1u << 1);
    *(volatile uint32_t *)(USB_BASE_ADDR + 0x60) |= (1u << 1);
}

#define TXQ 64u
static uint8_t txq[TXQ][4];
static uint32_t tq_head, tq_tail;
static proto_state ps;
static proto_env env;
static config_parser cp;

static void queue(uint8_t (*p)[4], uint32_t n)
{
    for (uint32_t i = 0; i < n && tq_head - tq_tail < TXQ; i++) {
        for (int k = 0; k < 4; k++) {
            txq[tq_head % TXQ][k] = p[i][k];
        }
        tq_head++;
    }
}

/* True if no IN endpoint holds a packet for the host (STAT_TX != VALID on
 * every endpoint register). TinyUSB re-arms the next packet within
 * microseconds of the host taking one, so this stays true for a whole
 * AFTER_REPLY_MS only once everything queued has been read. */
static bool usb_in_idle(void)
{
    for (uint32_t i = 0; i < 8u; i++) {
        if (((*(volatile uint32_t *)(USB_BASE_ADDR + 4u * i) >> 4) & 3u) == 3u) {
            return false;
        }
    }
    return true;
}

static void on_packet(const uint8_t pk[4])
{
    uint8_t out[PROTO_MAX_REPLY_PACKETS][4];
    config_feed(&cp, pk);
    queue(out, proto_feed(&ps, &env, pk, out));
#ifdef UB_SPIKE
    queue(out, ub_vproto_feed(pk, &dev_flash, BOOT_SLOT_B, 44u, out));
#endif
}

static void __attribute__((noreturn)) update_mode(uint32_t reset_cause)
{
    __disable_irq();
    crm_usb_clock_source_select(CRM_USB_CLOCK_SOURCE_PLL);
    crm_usb_clock_div_set(CRM_USB_DIV_4);
    crm_periph_clock_enable(CRM_GPIOA_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_USB_PERIPH_CLOCK, TRUE);
    time_start();

    proto_init(&ps);
    config_init(&cp);
    env.flash = dev_flash;
    for (int i = 0; i < 4; i++) {
        env.loader_version[i] = loader_version[i];
    }
    env.reset_cause = reset_cause;
    env.journal = &jr;

    const volatile uint32_t *u = (const volatile uint32_t *)UID_BASE;
    const uint32_t uid[3] = {u[0], u[1], u[2]};
    dcd_disconnect(0);
    delay_ms(DETACH_MS);
    usb_midi_start(uid);

    bool vendor = false;
    uint32_t done_at = 0, idle_at = 0;
    bool done = false, idle = false;
    bool cell_cleared = false;
    for (;;) {
        wdt_feed_if_running(); /* O9 false: a trial's watchdog may outlive the reset */
        tud_int_handler(0);
        usb_midi_task(on_packet);
        if (!cell_cleared && tud_mounted()) {
            boot_cell_clear(cell); /* the loader works: forget any fault count */
            cell_cleared = true;
        }
        if (cp.version_requested) {
            uint8_t r[CONFIG_VERSION_REPLY_PACKETS][4];
            cp.version_requested = false;
#ifdef UB_SPIKE
            static const uint8_t isp_version[4] = {0, 0, 0, 0}; /* iMap: "ISP mode" */
            config_version_reply(isp_version, r);
#else
            config_version_reply(loader_version, r);
#endif
            queue(r, CONFIG_VERSION_REPLY_PACKETS);
        }
        if (cp.update_requested) {
            vendor = true;
        }
#ifdef UB_SPIKE
        uint32_t ub_len, ub_crc;
        if (ub_vproto_take_install(&ub_len, &ub_crc)) {
            ps.after = PROTO_AFTER_RESET; /* the real code records the install first */
        }
#endif
        while (tq_tail != tq_head && usb_midi_send(txq[tq_tail % TXQ])) {
            tq_tail++;
        }
        /* After a reply that ends the session: act once the host has read
         * everything (IN idle for AFTER_REPLY_MS), or after AFTER_REPLY_MAX_MS
         * if it never does (host gone). */
        if ((vendor || ps.after != PROTO_AFTER_NONE) && tq_tail == tq_head) {
            const uint32_t now = tusb_time_millis_api();
            if (!done) {
                done = true;
                done_at = now;
                idle = false;
            }
            if (!usb_in_idle()) {
                idle = false;
            } else if (!idle) {
                idle = true;
                idle_at = now;
            }
            if ((idle && now - idle_at >= AFTER_REPLY_MS) || now - done_at >= AFTER_REPLY_MAX_MS) {
                dcd_disconnect(0);
                delay_ms(DETACH_MS);
                if (vendor) {
                    update_flag_write_and_reset();
                }
                if (ps.after == PROTO_AFTER_RESET_INSTALLED) {
                    boot_cell_write(cell, BOOT_REQ_INSTALLED, 0);
                }
                system_reset();
            }
        }
    }
}

/* --- start ---------------------------------------------------------------- */

void loader_main(void) __attribute__((noreturn));
void loader_main(void)
{
    bflash_disarm(); /* its word sits outside .bss (linker script) */
    wdt_feed_if_running();      /* a reload only; it never starts the watchdog */
    const uint32_t *src = &_sidata;
    for (uint32_t *dst = &_sdata; dst < &_edata;) {
        *dst++ = *src++;
    }
    for (uint32_t *dst = &_sbss; dst < &_ebss;) {
        *dst++ = 0u;
    }

#ifdef UB_SPIKE
    ub_hw_start();
    ub_panel_start();
    const bool ub_force_update = ub_buttons_update();
#endif
    uint32_t arg = 0;
    const boot_request req = boot_cell_read(cell, &arg);
    if (req != BOOT_REQ_FAULT) {
        boot_cell_clear(cell);
    }
    const uint32_t reset_cause = CRM_CTRLSTS_REG;
#ifdef BOOT_PROBE_FP
    /* Guard probe only (probe_boot_fp): one floating-point operation. */
    volatile float probe_f = (float)reset_cause;
    probe_f *= 1.5f;
#endif
#ifdef BOOT_PROBE_USD
    /* Guard probe only (probe_boot_usd): the user-system-data unlock, outside
     * the pinned windows. The guard refuses it for the key: GCC builds both
     * 0x1FFFF800 and 0x40022008 as a shared base plus an offset, and the
     * guard finds constants, not sums (flash_guard.py, Limits). */
    *(volatile uint32_t *)0x40022008u = 0x45670123u;
#endif
#ifdef UB_SPIKE
    if (ub_force_update) {
        update_mode(reset_cause);
    }
#endif
    const flow_result r = boot_flow(&jr, &dev_flash, req == BOOT_REQ_FAULT ? BOOT_REQ_NONE : req, arg);
    switch (r.action) {
    case FLOW_RUN_A:
        boot_cell_clear(cell);
#ifdef UB_SPIKE
        ub_handoff();
#endif
        jump(BOOT_SLOT_A);
    case FLOW_RUN_A_TRIAL:
        /* The only start with a watchdog (C4): the journal holds a complete
         * install with the trial flag, and the trial start was recorded at
         * the previous start. Nothing else is written here. */
        boot_cell_write(cell, r.cell_req, r.cell_arg);
        wdt_start();
        jump(BOOT_SLOT_A);
    case FLOW_RESET:
        if (r.cell_req != BOOT_REQ_NONE) {
            boot_cell_write(cell, r.cell_req, r.cell_arg);
        }
        system_reset();
    case FLOW_VENDOR_UPDATE:
        update_flag_write_and_reset();
    case FLOW_UPDATE_MODE:
    default:
        update_mode(reset_cause);
    }
}

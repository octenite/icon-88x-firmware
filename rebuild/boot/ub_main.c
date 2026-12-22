#include <stddef.h>
/*
 * The unified bootloader (research/UNIFIED-BOOTLOADER-DESIGN.md).
 *
 * Start (section 3): clock, pins as the vendor left them, the panel cleared,
 * the Channel < + Channel > scan, then the start flow (uflow.c) on the
 * request cell, the update flag and the journal. A normal start writes no
 * flash (C3) and hands off through ub_handoff_jump (section 4).
 *
 * Update mode (section 5): USB with the vendor's update-mode identity, polled
 * with interrupts masked, as the chained loader's. Every received packet goes
 * to three parsers: the version query (answered 0.00 on cable 0, as the
 * vendor), v2 (proto.c, protocol 3) and the vendor protocol (vproto.c). It
 * ends only in a reset: after an install, an end packet with a good slot A,
 * or a v2 RESET, the update flag is set back to 0x0001 first.
 */
#include <stdint.h>

#include "at32f403a_407.h"
#include "boot_cell.h"
#include "boot_layout.h"
#include "config.h"
#include "flash_drv.h"
#include "image.h"
#include "journal.h"
#include "proto.h"
#include "slotcheck.h"
#include "tusb.h"
#include "device/dcd.h"
#include "ub_hw.h"
#include "uflow.h"
#include "usb_midi.h"
#include "vproto.h"
#include "wdt.h"

#define CRM_CTRLSTS_REG (*(volatile uint32_t *)0x40021024u)
#define PWC_CTRL_REG (*(volatile uint32_t *)0x40007000u)
#define PWC_CTRLSTS_REG (*(volatile uint32_t *)0x40007004u)
#define USB_BASE_ADDR 0x40005C00u
#define UID_BASE 0x1FFFF7E8u
#define CYCLES_PER_MS 192000u /* PLL at 192 MHz (ub_clock_init) */
#define DETACH_MS 20u
#define AFTER_REPLY_MS 50u
#define AFTER_REPLY_MAX_MS 2000u

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss;
int ub_flag_set_run(void);    /* ub_flag.c, the pinned window */
uint16_t ub_flag_read(void); /* ub_flag.c, the pinned window */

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

static void __attribute__((noreturn)) system_reset(void)
{
    __DSB();
    SCB->AIRCR = 0x05FA0004u;
    __DSB();
    for (;;) {
    }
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

/* The supply monitor at its highest level (2.9 V setting), as the loader. */
static bool dev_supply_ok(void *ctx)
{
    (void)ctx;
    static bool on;
    if (!on) {
        crm_periph_clock_enable(CRM_PWC_PERIPH_CLOCK, TRUE);
        PWC_CTRL_REG = (PWC_CTRL_REG & ~0xF0u) | (7u << 5) | (1u << 4);
        for (volatile uint32_t i = 0; i < 2000u; i++) {
        }
        on = true;
    }
    return !(PWC_CTRLSTS_REG & (1u << 2));
}

static const flash_ops dev_flash = {dev_map, dev_erase, dev_program, dev_supply_ok, 0};

static journal jr;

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
static vproto vp;

static void queue(uint8_t (*p)[4], uint32_t n)
{
    for (uint32_t i = 0; i < n && tq_head - tq_tail < TXQ; i++) {
        for (int k = 0; k < 4; k++) {
            txq[tq_head % TXQ][k] = p[i][k];
        }
        tq_head++;
    }
}

static bool usb_in_idle(void)
{
    for (uint32_t i = 0; i < 8u; i++) {
        if (((*(volatile uint32_t *)(USB_BASE_ADDR + 4u * i) >> 4) & 3u) == 3u) {
            return false;
        }
    }
    return true;
}

/* iMap's version query, F0 1D 03 20 29 00 01 00 F7, on the update mode's one
 * cable (0), as the vendor matches it whole (FINDINGS: FUN_08000c38). The
 * shared parser (core/config.c) answers only on cable 2, the application's. */
static uint8_t vq_stage;
static bool vq_requested;

static void version_query_feed(const uint8_t pk[4])
{
    static const uint8_t q[3][3] = {{0xF0, 0x1D, 0x03}, {0x20, 0x29, 0x00}, {0x01, 0x00, 0xF7}};
    const uint8_t *b = &pk[1];
    if (b[0] == q[0][0] && b[1] == q[0][1] && b[2] == q[0][2]) {
        vq_stage = 1;
        return;
    }
    if (vq_stage >= 1 && vq_stage <= 2 && b[0] == q[vq_stage][0] && b[1] == q[vq_stage][1] &&
        b[2] == q[vq_stage][2]) {
        if (++vq_stage == 3) {
            vq_requested = true;
            vq_stage = 0;
        }
        return;
    }
    vq_stage = 0;
}

static void on_packet(const uint8_t pk[4])
{
    uint8_t out[PROTO_MAX_REPLY_PACKETS][4];
    if ((pk[0] & 0x0Fu) >= 0x4u && (pk[0] & 0x0Fu) <= 0x7u) {
        version_query_feed(pk);
    }
    config_feed(&cp, pk);
    queue(out, proto_feed(&ps, &env, pk, out));
    queue(out, vproto_feed(&vp, &env.flash, pk, out));
}

/* iMap's "ISP mode" answer, as the vendor sends it (design 5.2):
 * F0 1D 03 20 29 00 01 00 00 00 00 F7 in four packets with header 0x09. */
static void queue_isp_version(void)
{
    static uint8_t r[4][4] = {{0x09, 0xF0, 0x1D, 0x03},
                              {0x09, 0x20, 0x29, 0x00},
                              {0x09, 0x01, 0x00, 0x00},
                              {0x09, 0x00, 0x00, 0xF7}};
    queue(r, 4);
}

/* Sends what is queued, waits until the host has read it (or AFTER_REPLY_MAX_MS),
 * leaves USB, sets the flag to "run" and resets. */
static void __attribute__((noreturn)) leave(void)
{
    const uint32_t t0 = tusb_time_millis_api();
    uint32_t idle_at = 0;
    bool idle = false;
    for (;;) {
        wdt_feed_if_running();
        tud_int_handler(0);
        tud_task();
        while (tq_tail != tq_head && usb_midi_send(txq[tq_tail % TXQ])) {
            tq_tail++;
        }
        const uint32_t now = tusb_time_millis_api();
        if (tq_tail == tq_head && usb_in_idle()) {
            if (!idle) {
                idle = true;
                idle_at = now;
            }
        } else {
            idle = false;
        }
        if ((idle && now - idle_at >= 5u) || now - t0 >= AFTER_REPLY_MAX_MS) {
            break;
        }
    }
    dcd_disconnect(0);
    (void)ub_flag_set_run();
    delay_ms(DETACH_MS);
    system_reset();
}

static void __attribute__((noreturn)) update_mode(uint32_t reset_cause)
{
    __disable_irq();
    ub_panel_update_mode();
    crm_usb_clock_source_select(CRM_USB_CLOCK_SOURCE_PLL);
    crm_usb_clock_div_set(CRM_USB_DIV_4);
    crm_periph_clock_enable(CRM_GPIOA_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_USB_PERIPH_CLOCK, TRUE);
    time_start();

    proto_init(&ps);
    config_init(&cp);
    vproto_init(&vp, BOOT_SLOT_B);
    env.flash = dev_flash;
    for (int i = 0; i < 4; i++) {
        env.loader_version[i] = loader_version[i];
    }
    env.reset_cause = reset_cause;
    env.journal = &jr;
    env.loader_crc = ((const volatile image_header *)(BOOT_LOADER_BASE + BOOT_HEADER_OFFSET))->image_crc;

    const volatile uint32_t *u = (const volatile uint32_t *)UID_BASE;
    const uint32_t uid[3] = {u[0], u[1], u[2]};
    dcd_disconnect(0);
    delay_ms(DETACH_MS);
    usb_midi_start(uid);

    bool cell_cleared = false;
    uint32_t shown = 0xFFFFFFFFu;
    for (;;) {
        wdt_feed_if_running();
        tud_int_handler(0);
        usb_midi_task(on_packet);
        if (!cell_cleared && tud_mounted()) {
            boot_cell_clear(cell); /* the bootloader works: forget any fault count */
            cell_cleared = true;
        }
        if (vq_requested || cp.version_requested) {
            vq_requested = false;
            cp.version_requested = false;
            queue_isp_version();
        }
        cp.update_requested = false; /* already in update mode */
        while (tq_tail != tq_head && usb_midi_send(txq[tq_tail % TXQ])) {
            tq_tail++;
        }
        /* progress on the panel: KB received (vendor protocol) or percent (v2) */
        const uint32_t prog = vp.blocks ? vp.blocks / 2u : (ps.len ? (ps.hw * 100u) / ps.len : 0xFFFFFFFFu);
        if (prog != shown && prog != 0xFFFFFFFFu) {
            ub_panel_number(prog);
            shown = prog;
        }
        if (vp.after == VP_AFTER_INSTALL) {
            const int committed = vproto_commit(&vp, &jr, &dev_flash); /* needs vp.after set */
            vp.after = VP_AFTER_NONE;
            if (committed == BOOT_OK) {
                leave();
            }
            ub_panel_error(2);
        } else if (vp.after == VP_AFTER_LEAVE) {
            vp.after = VP_AFTER_NONE;
            if (SLOT_RUNNABLE(slot_check(&dev_flash, &jr, BOOT_SLOT_A, NULL))) {
                leave();
            }
        }
        if (ps.after != PROTO_AFTER_NONE && tq_tail == tq_head) {
            leave();
        }
    }
}

/* --- start ---------------------------------------------------------------- */

void ub_main(void) __attribute__((noreturn));
void ub_main(void)
{
    bflash_disarm(); /* its word sits outside .bss (linker script) */
    wdt_feed_if_running();
    const uint32_t *src = &_sidata;
    for (uint32_t *dst = &_sdata; dst < &_edata;) {
        *dst++ = *src++;
    }
    for (uint32_t *dst = &_sbss; dst < &_ebss;) {
        *dst++ = 0u;
    }

    const bool clock_ok = ub_clock_init();
    ub_pins_reference();
    ub_panel_init();
    if (!clock_ok) {
        ub_panel_error(1); /* E r 1: the crystal did not start; stop (design 3) */
        for (;;) {
        }
    }
    const bool buttons = ub_buttons_update();

    uint32_t arg = 0;
    const boot_request req = boot_cell_read(cell, &arg);
    if (req != BOOT_REQ_FAULT) {
        boot_cell_clear(cell);
    }
    const uint32_t reset_cause = CRM_CTRLSTS_REG;
    const uint16_t flag = ub_flag_read();
    const flow_result r =
        ub_flow(&jr, &dev_flash, req == BOOT_REQ_FAULT ? BOOT_REQ_NONE : req, arg, flag, buttons);
    switch (r.action) {
    case FLOW_RUN_A:
        boot_cell_clear(cell);
        ub_handoff_jump(BOOT_SLOT_A);
    case FLOW_RUN_A_TRIAL:
        boot_cell_write(cell, r.cell_req, r.cell_arg);
        wdt_start();
        ub_handoff_jump(BOOT_SLOT_A);
    case FLOW_RESET:
        if (r.cell_req != BOOT_REQ_NONE) {
            boot_cell_write(cell, r.cell_req, r.cell_arg);
        }
        system_reset();
    case FLOW_UPDATE_MODE:
    default:
        update_mode(reset_cause);
    }
}

/*
 * UB0 size spike (research/UNIFIED-BOOTLOADER-PLAN.md 3.1). NEVER FLASHED.
 *
 * Realistic drafts of the parts a unified bootloader at 0x08000000 adds to
 * the loader, built only to measure their size:
 *   - the chip's start-up from reset: clock (board/clock.c, linked in),
 *     the SWD-keeping pin remap, the button-board GPIO;
 *   - the Channel < + Channel > scan, keybed lines driven first;
 *   - the CH423S panel: set-up, update-mode pattern, progress on the digits;
 *   - the vendor update protocol (FINDINGS "The vendor bootloader"),
 *     hardened, writing into slot B through flash_ops;
 *   - the hand-off state stock expects.
 * Written from FINDINGS and the chip manuals only (C7); no vendor bytes.
 * Not reviewed for correctness: the real code is written at UB4.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "at32f403a_407.h"
#include "clock.h"
#include "crc32.h"
#include "flash_ops.h"
#include "ub_spike.h"

/* --- start-up ------------------------------------------------------------- */

#define IOMUX_REMAP_REG (*(volatile uint32_t *)0x40010004u)
#define IOMUX_REMAP_VALUE 0x30100302u /* JTAG off, SWD on (SAFETY 22) */

/* Pin modes, 4 bits per pin (RM 7.2): 0x2 push-pull out, 0x6 open-drain
 * out, 0x8 input with pull (ODT selects up). */
static void pin_mode(gpio_type *port, uint32_t pin, uint32_t mode)
{
    volatile uint32_t *cfg = pin < 8u ? &port->cfglr : &port->cfghr;
    const uint32_t sh = (pin & 7u) * 4u;
    *cfg = (*cfg & ~(0xFu << sh)) | (mode << sh);
}

#define PIN_SET(port, pin) ((port)->scr = 1u << (pin))
#define PIN_CLR(port, pin) ((port)->clr = 1u << (pin))

void ub_hw_start(void)
{
    clock_init();
    crm_periph_clock_enable(CRM_IOMUX_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_GPIOB_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_GPIOC_PERIPH_CLOCK, TRUE);
    IOMUX_REMAP_REG = IOMUX_REMAP_VALUE;
    /* Keybed drive lines low before any scan (SAFETY 15e). The real pin
     * list comes from drivers/keybed_hw.c at UB4. */
    for (uint32_t pin = 5; pin <= 7u; pin++) {
        PIN_CLR(GPIOB, pin);
        pin_mode(GPIOB, pin, 0x2u);
    }
    /* 74HC138 address PB3/PB4/PA15, return lines PC0-PC7 with pull-ups */
    pin_mode(GPIOB, 3, 0x2u);
    pin_mode(GPIOB, 4, 0x2u);
    pin_mode(GPIOA, 15, 0x2u);
    GPIOC->odt |= 0xFFu;
    for (uint32_t pin = 0; pin < 8u; pin++) {
        pin_mode(GPIOC, pin, 0x8u);
    }
    /* CH423S bus PB8 SCL / PB9 SDA, open drain, released high */
    PIN_SET(GPIOB, 8);
    PIN_SET(GPIOB, 9);
    pin_mode(GPIOB, 8, 0x6u);
    pin_mode(GPIOB, 9, 0x6u);
}
static void settle(void)
{
    for (volatile uint32_t i = 0; i < 400u; i++) {
    }
}

/* Row 1 = PB3 high, PB4 low, PA15 low; Channel < = bit 0x10, > = 0x04 */
bool ub_buttons_update(void)
{
    uint8_t hits = 0;
    for (int pass = 0; pass < 4; pass++) {
        PIN_SET(GPIOB, 3);
        PIN_CLR(GPIOB, 4);
        PIN_CLR(GPIOA, 15);
        settle();
        const uint8_t row1 = (uint8_t)~GPIOC->idt;
        if ((row1 & 0x14u) == 0x14u) {
            hits++;
        }
        PIN_CLR(GPIOB, 3);
        settle();
    }
    return hits == 4u;
}

/* --- CH423S (FINDINGS "LED and display driver") -------------------------- */

static void bus_delay(void)
{
    for (volatile uint32_t i = 0; i < 20u; i++) {
    }
}

static void scl(bool h) { if (h) PIN_SET(GPIOB, 8); else PIN_CLR(GPIOB, 8); bus_delay(); }
static void sda(bool h) { if (h) PIN_SET(GPIOB, 9); else PIN_CLR(GPIOB, 9); bus_delay(); }

static void ch_frame(uint16_t word)
{
    const uint8_t b[2] = {(uint8_t)(((word >> 7) & 0x3Eu) | 0x40u), (uint8_t)word};
    sda(true); scl(true); sda(false); scl(false); /* start */
    for (int k = 0; k < 2; k++) {
        for (int i = 7; i >= 0; i--) {
            sda((b[k] >> i) & 1u);
            scl(true);
            scl(false);
        }
        sda(true); scl(true); scl(false); /* ninth clock, not read */
    }
    sda(false); scl(true); sda(true); /* stop */
}

static void ch_reg(uint8_t n, uint8_t v) { ch_frame((uint16_t)(((0x60u + 2u * n) << 7) & 0x1F00u) | v); }

static const uint8_t font[16] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07,
                                 0x7F, 0x6F, 0x77, 0x7C, 0x39, 0x5E, 0x79, 0x71};

void ub_panel_start(void)
{
    for (uint8_t n = 0; n < 16u; n++) {
        ch_reg(n, 0);
    }
    ch_frame(0x0817u); /* system parameter 0x17 */
    for (uint8_t n = 0; n < 16u; n++) {
        ch_reg(n, 0);
    }
    ch_reg(2, 0x73); /* "P" */
    ch_reg(3, 0x3E); /* "U" */
    ch_reg(4, 0x40); /* "-" */
}

void ub_panel_progress(uint32_t done, uint32_t total)
{
    uint32_t pct = total ? (done * 100u) / total : 0u;
    if (pct > 99u) {
        pct = 99u;
    }
    ch_reg(2, 0x73);
    ch_reg(3, font[pct / 10u]);
    ch_reg(4, font[pct % 10u]);
}

void ub_panel_error(uint8_t code)
{
    ch_reg(2, 0x79);
    ch_reg(3, 0x50);
    ch_reg(4, font[code & 0x0Fu]);
}

/* --- the vendor update protocol, hardened -------------------------------- */

#define VP_HDR_LEN 14u
#define VP_CMD_LEN 17u
#define VP_DATA_LEN 530u
#define VP_BLOCK 512u

static const uint8_t vp_header[VP_HDR_LEN] = {0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
                                              0x55, 0x55, 0x55, 0x1D, 0x03, 0x00, 0x49};

typedef struct {
    uint8_t buf[VP_DATA_LEN];
    uint32_t n;
    uint8_t sum;
    uint32_t blocks;     /* blocks written into slot B */
    uint8_t last_block;  /* block byte of the last accepted data packet */
    bool erased;         /* a "model" command prepared slot B */
    bool complete;       /* an end packet after at least one block */
    uint32_t crc;
    uint32_t crc_table[256];
} vproto;

static vproto vp;

static uint32_t reply(uint8_t (*out)[4], uint8_t cmd, bool ok)
{
    out[0][0] = 0x09;
    out[0][1] = 0x9F;
    out[0][2] = cmd;
    out[0][3] = ok ? 0x00 : 0x7F;
    return 1;
}

static void resync(void)
{
    /* Drop bytes up to the next possible header start. */
    uint32_t k = 1;
    while (k < vp.n && vp.buf[k] != 0x55u) {
        k++;
    }
    memmove(vp.buf, vp.buf + k, vp.n - k);
    vp.n -= k;
    vp.sum = 0;
    for (uint32_t i = 0; i < vp.n; i++) {
        vp.sum = (uint8_t)(vp.sum + vp.buf[i]);
    }
}

static uint32_t command(const flash_ops *f, uint32_t slot_b, uint32_t slot_sectors, uint8_t (*out)[4])
{
    const uint8_t cmd = vp.buf[14];
    const uint32_t len = vp.n;
    const bool sum_ok = vp.buf[len - 1u] == (uint8_t)(vp.sum - vp.buf[len - 1u]);
    if (!sum_ok) {
        return reply(out, cmd, false);
    }
    switch (cmd) {
    case 0x7F: /* hello */
        return reply(out, cmd, true);
    case 0x00: /* "model": erase, whatever count arrives, maps onto slot B only */
        for (uint32_t s = 0; s < slot_sectors; s++) {
            if (!f->supply_ok(f->ctx) || f->erase(f->ctx, slot_b + s * 0x800u) != BOOT_OK) {
                ub_panel_error(1);
                return reply(out, cmd, false);
            }
            ub_panel_progress(s, slot_sectors * 2u);
        }
        vp.erased = true;
        vp.blocks = 0;
        vp.last_block = 0xFF;
        vp.complete = false;
        vp.crc = 0;
        return reply(out, cmd, true);
    case 0x01: { /* data */
        const uint8_t block = vp.buf[15];
        if (!vp.erased || vp.blocks >= (slot_sectors * 0x800u) / VP_BLOCK) {
            return reply(out, cmd, false);
        }
        if (vp.blocks && block == vp.last_block) {
            return reply(out, cmd, true); /* sent again after a lost ack: not written twice */
        }
        const uint8_t *data = vp.buf + 16;
        if (f->program(f->ctx, slot_b + vp.blocks * VP_BLOCK, data, VP_BLOCK) != BOOT_OK) {
            ub_panel_error(2);
            return reply(out, cmd, false);
        }
        vp.crc = crc32_update(vp.crc_table, vp.crc, data, VP_BLOCK);
        vp.blocks++;
        vp.last_block = block;
        ub_panel_progress(slot_sectors + vp.blocks / 4u, slot_sectors * 2u);
        return reply(out, cmd, true);
    }
    case 0x02: /* end: install only after a complete upload; otherwise just leave */
        vp.complete = vp.erased && vp.blocks > 0;
        return reply(out, cmd, true);
    default:
        return reply(out, cmd, false);
    }
}

uint32_t ub_vproto_feed(const uint8_t pk[4], const flash_ops *f, uint32_t slot_b, uint32_t slot_sectors,
                        uint8_t (*out)[4])
{
    if (pk[1] != 0x9Fu) {
        return 0;
    }
    if (vp.crc_table[1] == 0) {
        crc32_make_table(vp.crc_table);
    }
    const uint8_t byte = (uint8_t)((pk[2] << 4) | (pk[3] & 0x0Fu));
    if (vp.n >= sizeof vp.buf) {
        resync();
    }
    vp.buf[vp.n++] = byte;
    vp.sum = (uint8_t)(vp.sum + byte);
    if (vp.n <= VP_HDR_LEN && vp.buf[vp.n - 1u] != vp_header[vp.n - 1u]) {
        resync();
        return 0;
    }
    const uint32_t need = (vp.n > 14u && vp.buf[14] == 0x01u) ? VP_DATA_LEN : VP_CMD_LEN;
    if (vp.n < need) {
        return 0;
    }
    const uint32_t r = command(f, slot_b, slot_sectors, out);
    vp.n = 0;
    vp.sum = 0;
    return r;
}

bool ub_vproto_take_install(uint32_t *len, uint32_t *crc)
{
    if (!vp.complete) {
        return false;
    }
    vp.complete = false;
    *len = vp.blocks * VP_BLOCK;
    *crc = vp.crc;
    return true;
}

/* --- hand-off: the state stock 1.06 expects (FINDINGS, FIRMWARE-PLAN 3.5) -- */

void ub_handoff(void)
{
    NVIC_DisableIRQ(USBFS_L_CAN1_RX0_IRQn);
    NVIC_ClearPendingIRQ(USBFS_L_CAN1_RX0_IRQn);
    crm_periph_clock_enable(CRM_USB_PERIPH_CLOCK, FALSE);
    crm_periph_clock_enable(CRM_GPIOA_PERIPH_CLOCK, FALSE);
    crm_periph_reset(CRM_USB_PERIPH_RESET, TRUE);
    crm_periph_reset(CRM_USB_PERIPH_RESET, FALSE);
    NVIC_SetPriorityGrouping(3);
    SCB->VTOR = 0x08006000u;
}

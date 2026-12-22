#include "keybed_hw.h"

#include "at32f403a_407.h"

/* Debug cycle counter (ARMv7-M): DEMCR.TRCENA, DWT_CTRL.CYCCNTENA. */
#define DEMCR      (*(volatile uint32_t *)0xE000EDFCu)
#define DWT_CTRL   (*(volatile uint32_t *)0xE0001000u)
#define DWT_CYCCNT (*(volatile uint32_t *)0xE0001004u)

typedef struct {
    gpio_type *port;
    uint16_t pin;
    uint8_t byte; /* index into cur[] */
} keybed_line;

/* Stock FUN_0801195C's order (pairs from the top, first contact first). */
static const keybed_line scan_order[KEYBED_LINES] = {
    {GPIOD, 1u << 2, 20},  {GPIOC, 1u << 12, 21}, {GPIOC, 1u << 11, 18}, {GPIOC, 1u << 10, 19},
    {GPIOB, 1u << 5, 16},  {GPIOA, 1u << 8, 17},  {GPIOC, 1u << 9, 14},  {GPIOC, 1u << 8, 15},
    {GPIOB, 1u << 15, 12}, {GPIOB, 1u << 14, 13}, {GPIOB, 1u << 13, 10}, {GPIOB, 1u << 12, 11},
    {GPIOB, 1u << 11, 8},  {GPIOB, 1u << 10, 9},  {GPIOB, 1u << 1, 6},   {GPIOB, 1u << 0, 7},
    {GPIOA, 1u << 7, 4},   {GPIOA, 1u << 6, 5},   {GPIOA, 1u << 5, 2},   {GPIOA, 1u << 4, 3},
    {GPIOB, 1u << 7, 0},   {GPIOB, 1u << 6, 1},
};

static uint32_t settle_cycles;

/* Sets the 4-bit configuration of every pin in mask (read-modify-write of
 * CFGLR/CFGHR, so other pins, e.g. PA9-PA14, keep theirs). */
static void pins_config(gpio_type *port, uint16_t mask, uint32_t nibble)
{
    for (unsigned n = 0; n < 16; n++) {
        if (!(mask & (1u << n))) {
            continue;
        }
        volatile uint32_t *reg = n < 8 ? &port->cfglr : &port->cfghr;
        const unsigned shift = (n % 8) * 4;
        *reg = (*reg & ~(0xFu << shift)) | (nibble << shift);
    }
}

void keybed_hw_init(void)
{
    crm_periph_clock_enable(CRM_IOMUX_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_GPIOA_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_GPIOB_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_GPIOC_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_GPIOD_PERIPH_CLOCK, TRUE);

    /* FUN_080066F4: PB3, PB4, PA15 output push-pull (nibble 1), then high. */
    pins_config(GPIOB, (1u << 3) | (1u << 4), 0x1);
    pins_config(GPIOA, 1u << 15, 0x1);
    GPIOB->scr = (1u << 3) | (1u << 4);
    GPIOA->scr = 1u << 15;

    /* FUN_08006784: PC0-PC7 input with pull (nibble 8); drive lines output
     * push-pull (nibble 1). Then, in stock's order, the set-high writes:
     * PC0-7 (pull-up), PB0, PB1, PB3, PB4, PB10-15, PA4-8, PA15, PC8-12,
     * PD2. Stock never sets PB5, PB6, PB7, so they stay low until the first
     * scan reaches them, and a key held at power-on on those lines (keys 0-7,
     * 64-71) reads as phantom contacts on the other lines. Fix K18 (the
     * user's decision, 2026-12-20): set them high with the others. */
    pins_config(GPIOC, 0x00FF, 0x8);
    pins_config(GPIOB, 0xFCE3, 0x1);
    pins_config(GPIOA, 0x01F0, 0x1);
    pins_config(GPIOC, 0x1F00, 0x1);
    pins_config(GPIOD, 0x0004, 0x1);
    GPIOC->scr = 0x00FF;
    GPIOB->scr = 0x0003 | 0x0018 | 0x00E0 | 0xFC00;
    GPIOA->scr = 0x01F0 | 0x8000;
    GPIOC->scr = 0x1F00;
    GPIOD->scr = 0x0004;

    DEMCR |= 1u << 24;
    DWT_CYCCNT = 0;
    DWT_CTRL |= 1u;
    settle_cycles = (system_core_clock / 1000000u) * KEYBED_SETTLE_US;
}

/* Waits at least the settle time, running idle() meanwhile (the USB
 * service: it touches no keybed pin). Bounded by an iteration count too, so a
 * cycle counter that does not run cannot hang the scan: then each line takes
 * settle_cycles calls of idle() instead (slow, but USB keeps working). */
void keybed_hw_settle(void (*idle)(void))
{
    const uint32_t start = DWT_CYCCNT;
    uint32_t n = 0;
    do {
        if (idle) {
            idle();
        }
    } while (DWT_CYCCNT - start < settle_cycles && ++n < settle_cycles);
}

void keybed_hw_scan(keybed_state *s, void (*idle)(void))
{
    keybed_begin_scan(s);
    for (unsigned i = 0; i < KEYBED_LINES; i++) {
        const keybed_line *l = &scan_order[i];
        l->port->clr = l->pin;
        keybed_hw_settle(idle);
        s->cur[l->byte] = (uint8_t)(GPIOC->idt & 0xFFu);
        l->port->scr = l->pin;
    }
    keybed_end_scan(s);
}

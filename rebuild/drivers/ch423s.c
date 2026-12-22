#include "ch423s.h"

#include "at32f403a_407.h"

/* Debug cycle counter (ARMv7-M), as keybed_hw.c. */
#define DEMCR      (*(volatile uint32_t *)0xE000EDFCu)
#define DWT_CTRL   (*(volatile uint32_t *)0xE0001000u)
#define DWT_CYCCNT (*(volatile uint32_t *)0xE0001004u)

/* At least 280 CPU cycles (about 1.5 us at 192 MHz) after every SCL or SDA
 * edge: the bootloader's delay (boot/ub_hw.c, proven on the unit at UB-L6)
 * is a 40-pass loop of 7 instructions, so at least 280 cycles; stock has
 * none. Counted on the cycle counter, so the compiler cannot change it,
 * and bounded so a stopped counter cannot hang. */
#define BUS_DELAY_CYCLES 280u

#define SCL_PIN (1u << 8)
#define SDA_PIN (1u << 9)

uint8_t ch423s_shadow[16];

static void bus_delay(void)
{
    const uint32_t start = DWT_CYCCNT;
    for (uint32_t n = 0; DWT_CYCCNT - start < BUS_DELAY_CYCLES && n < BUS_DELAY_CYCLES; n++) {
    }
}

static void scl(uint32_t h)
{
    if (h) {
        GPIOB->scr = SCL_PIN;
    } else {
        GPIOB->clr = SCL_PIN;
    }
    bus_delay();
}

static void sda(uint32_t h)
{
    if (h) {
        GPIOB->scr = SDA_PIN;
    } else {
        GPIOB->clr = SDA_PIN;
    }
    bus_delay();
}

static void frame(uint8_t cmd, uint8_t data)
{
    const uint8_t b[2] = {cmd, data};
    sda(1);
    scl(1);
    sda(0); /* start */
    scl(0);
    for (unsigned k = 0; k < 2u; k++) {
        for (int i = 7; i >= 0; i--) {
            sda((b[k] >> i) & 1u);
            scl(1);
            scl(0);
        }
        sda(1); /* the ninth clock: acknowledge slot, not read */
        scl(1);
        scl(0);
    }
    sda(0);
    scl(1);
    sda(1); /* stop */
}

void ch423s_write(uint8_t reg, uint8_t value)
{
    ch423s_shadow[reg & 15u] = value;
    frame((uint8_t)(0x60u + 2u * (reg & 15u)), value);
}

void ch423s_sync(const uint8_t *regs, uint8_t n)
{
    static uint8_t next;
    for (uint8_t r = 0; r < n; r++) {
        if (ch423s_shadow[r] != regs[r]) {
            ch423s_write(r, regs[r]);
        }
    }
    if (next >= n) {
        next = 0;
    }
    ch423s_write(next, regs[next]);
    next++;
}

void ch423s_init(void)
{
    crm_periph_clock_enable(CRM_GPIOB_PERIPH_CLOCK, TRUE);
    DEMCR |= 1u << 24;
    DWT_CTRL |= 1u;
    GPIOB->scr = SCL_PIN | SDA_PIN;
    /* PB8, PB9: output open drain, 10 MHz (nibble 5), read-modify-write so
     * PB10-PB15 keep theirs. */
    GPIOB->cfghr = (GPIOB->cfghr & ~0xFFu) | 0x55u;
    for (uint8_t n = 0; n < 16u; n++) {
        ch423s_write(n, 0);
    }
    frame(0x48, 0x17);
    for (uint8_t n = 0; n < 16u; n++) {
        ch423s_write(n, 0);
    }
}

/*
 * The watchdog (WDT, RM 16) for the trial start only (plan 7.3, BD6, C4).
 * The loader starts it just before jumping to an image on trial; that image
 * feeds it while it waits to confirm, for at most BOOT_TRIAL_FEED_MS.
 * No image runs with it except on trial. The loader itself only reloads it
 * (0xAAAA, which never starts it), and only if its clock runs: at start,
 * around every flash operation and in update mode, so that a watchdog that
 * outlives a reset (O9 false) cannot reset the loader in a loop.
 *
 * Registers (at32f403a_407_wdt.h): CMD 0x00 (0x5555 unlock DIV/RLD, 0xAAAA
 * reload, 0xCCCC enable), DIV 0x04 (/4 << n), RLD 0x08 (12 bits), STS 0x0C
 * (DIVF, RLDF: an update still in progress). The clock is the LICK RC
 * oscillator, about 40 kHz, which the enable starts by itself.
 *
 * Whether a system reset stops it (O9) is unproven on the chip: RM 4.2.1
 * implies it. The confirmation reset relies on it, so the trial start goes
 * live only after the BL7 check on the unit.
 */
#ifndef BOOT_WDT_H
#define BOOT_WDT_H

#include <stdint.h>

#define WDT_BASE_ADDR 0x40003000u
#define WDT_CMD_REG (*(volatile uint32_t *)(WDT_BASE_ADDR + 0x00u))
#define WDT_DIV_REG (*(volatile uint32_t *)(WDT_BASE_ADDR + 0x04u))
#define WDT_RLD_REG (*(volatile uint32_t *)(WDT_BASE_ADDR + 0x08u))
#define WDT_STS_REG (*(volatile uint32_t *)(WDT_BASE_ADDR + 0x0Cu))

/* /256 (DIV 6): about 156 Hz; 1250 counts: about 8 s (LICK's spread makes
 * it 5-11 s). */
#define BOOT_WDT_DIV 6u
#define BOOT_WDT_RELOAD 1250u

/* How long an image on trial feeds the watchdog while it waits for a
 * version query. After that it stops feeding, so a trial that never
 * confirms (no USB, no host) always ends in a reset; three such starts and
 * the loader returns to the previous image, about 3 x (30 + 8) s. */
#define BOOT_TRIAL_FEED_MS 30000u

static inline __attribute__((always_inline)) void wdt_start(void)
{
    WDT_CMD_REG = 0x5555u;
    WDT_DIV_REG = BOOT_WDT_DIV;
    WDT_RLD_REG = BOOT_WDT_RELOAD;
    for (uint32_t n = 0x100000u; (WDT_STS_REG & 3u) && n; n--) {
    }
    WDT_CMD_REG = 0xAAAAu;
    WDT_CMD_REG = 0xCCCCu;
}

static inline __attribute__((always_inline)) void wdt_feed(void)
{
    WDT_CMD_REG = 0xAAAAu;
}

/* The loader's reload: only if the watchdog's clock runs (CRM_CTRLSTS
 * LICKSTBL, bit 1), which outside a trial means a reset failed to stop it
 * (O9 false). Otherwise the watchdog is not touched at all (G1, G3). */
#define WDT_CRM_CTRLSTS_REG (*(volatile uint32_t *)0x40021024u)

static inline __attribute__((always_inline)) void wdt_feed_if_running(void)
{
    if (WDT_CRM_CTRLSTS_REG & 2u) {
        /* Keeps this a branch, not an IT block: the emulator (Unicorn) lost
         * the IT state after a conditional store to the watchdog and ran the
         * next function under it (BOOTLOADER-PLAN 18.9). The chip is fine
         * either way; the gate must run the same code. */
        __asm__ volatile("" ::: "memory");
        WDT_CMD_REG = 0xAAAAu;
    }
}

#endif

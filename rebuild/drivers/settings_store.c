/* The settings record writer and reader; see settings_store.h for the
 * contract and why each outcome is safe. Self-contained on purpose: no calls
 * out of the .settings_writer window (the helpers are always_inline), every
 * constant in its own literal pool. Register layout from Artery's
 * at32f403a_407_flash.h (library v2.2.3); the unlock, erase and program
 * sequence is the flag writer's (drivers/update_flag.c). */
#include <stdint.h>

#include "settings_store.h"

#ifdef SETTINGS_PROBE_TAMPER
/* Guard probe only (probe_settings_tamper): a meaningful wrong change, the
 * sector moved down by one (sector 120). The window's bytes then differ from
 * the reviewed ones and the build must fail. */
#undef SETTINGS_SECTOR_ADDR
#define SETTINGS_SECTOR_ADDR 0x0803C000u
#endif

#define FLASH_UNLOCK (*(volatile uint32_t *)0x40022004u)
#define FLASH_STS (*(volatile uint32_t *)0x4002200Cu)
#define FLASH_CTRL (*(volatile uint32_t *)0x40022010u)
#define FLASH_ADDR (*(volatile uint32_t *)0x40022014u)

#define STS_OBF 0x01u      /* operation busy */
#define STS_PRGMERR 0x04u
#define STS_EPPERR 0x10u
#define STS_ODF 0x20u      /* operation done */
#define CTRL_FPRGM 0x01u   /* flash program */
#define CTRL_SECERS 0x02u  /* sector erase */
#define CTRL_ERSTR 0x40u   /* erase start */
#define CTRL_OPLK 0x80u    /* operation lock */

#define SECTOR ((volatile uint16_t *)SETTINGS_SECTOR_ADDR)

/* Bounded busy wait, as the flag writer's: a 2 KB sector erase takes
 * milliseconds; this allows far more and then carries on (the read-back
 * decides the result). */
__attribute__((always_inline)) static inline void wait_idle(void)
{
    uint32_t n = 0x01000000u;
    while ((FLASH_STS & STS_OBF) && --n) {
    }
}

__attribute__((always_inline)) static inline void erase_sector(void)
{
    wait_idle();
    FLASH_STS = STS_PRGMERR | STS_EPPERR | STS_ODF;
    FLASH_CTRL |= CTRL_SECERS;
    FLASH_ADDR = SETTINGS_SECTOR_ADDR;
    FLASH_CTRL |= CTRL_ERSTR;
    wait_idle();
    FLASH_CTRL &= ~CTRL_SECERS;
}

__attribute__((always_inline)) static inline int program_pair(unsigned k, uint16_t r)
{
    volatile uint16_t *const p = &SECTOR[2u * k];
    const uint16_t c = (uint16_t)~r;
    wait_idle();
    FLASH_STS = STS_PRGMERR | STS_EPPERR | STS_ODF;
    FLASH_CTRL |= CTRL_FPRGM;
    p[0] = r;
    wait_idle();
    p[1] = c;
    wait_idle();
    FLASH_CTRL &= ~CTRL_FPRGM;
    return p[0] == r && p[1] == c;
}

__attribute__((section(".settings_writer"), noinline, used))
int settings_store_write(uint16_t record)
{
    uint32_t primask;
    __asm__ __volatile__("mrs %0, primask" : "=r"(primask));
    __asm__ __volatile__("cpsid i" ::: "memory");

    int ok = 0;
    FLASH_UNLOCK = 0x45670123u;
    FLASH_UNLOCK = 0xCDEF89ABu;
    if (!(FLASH_CTRL & CTRL_OPLK)) {
        unsigned k = 0;
        while (k < SETTINGS_RECORDS && !(SECTOR[2u * k] == 0xFFFFu && SECTOR[2u * k + 1u] == 0xFFFFu)) {
            k++;
        }
        /* At most two passes: a full sector is erased first; a record that
         * does not read back is retried once, in slot 0 of an erased
         * sector. Written as one loop so each sequence is inlined once. */
        int erased = 0;
        for (;;) {
            if (k == SETTINGS_RECORDS) {
                erase_sector();
                erased = 1;
                k = 0;
            }
            ok = program_pair(k, record);
            if (ok || erased) {
                break;
            }
            k = SETTINGS_RECORDS;
        }
        FLASH_CTRL |= CTRL_OPLK;
    }

    __asm__ __volatile__("msr primask, %0" ::"r"(primask) : "memory");
    return ok ? 0 : -1;
}

__attribute__((section(".settings_writer"), noinline, used))
int settings_store_read(uint8_t tag)
{
    int value = -1;
    for (unsigned k = 0; k < SETTINGS_RECORDS; k++) {
        const uint16_t r = SECTOR[2u * k], c = SECTOR[2u * k + 1u];
        if (r == 0xFFFFu && c == 0xFFFFu) {
            break;
        }
        if ((uint16_t)~r == c && (r >> 8) == tag) {
            value = r & 0xFFu;
        }
    }
    return value;
}

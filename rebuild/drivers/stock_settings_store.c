/* The stock-settings writer and the pages' reader; see
 * stock_settings_store.h for the contract and why each outcome is
 * acceptable. Self-contained on purpose: no calls out of the
 * .stock_settings_writer window (the helpers are always_inline), every
 * constant in its own literal pool. Register layout from Artery's
 * at32f403a_407_flash.h (library v2.2.3); the unlock, erase and program
 * sequence is the flag writer's (drivers/update_flag.c) and the debounce
 * writer's (drivers/settings_store.c). */
#include <stddef.h>
#include <stdint.h>

#include "stock_settings_store.h"

#define CURVE_BASE 0x0803D000u
#define PAGE_A_BASE 0x0803D800u
#define PAGE_B_BASE 0x0803E000u
#define RECORD_BASE 0x0803F000u

#ifdef STOCK_SETTINGS_PROBE_TAMPER
/* Guard probe only (probe_stock_tamper): a meaningful wrong change, the
 * record moved onto the update flag's page. The window's bytes then differ
 * from the reviewed ones and the build must fail. */
#undef RECORD_BASE
#define RECORD_BASE 0x0803E800u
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

/* The record's halfword holding the marker (bytes 0x20-0x21), programmed
 * last. */
#define RECORD_COMMIT 0x10u

/* Bounded busy wait, as the other two writers': a 2 KB sector erase takes
 * milliseconds; this allows far more and then carries on (the read-back
 * decides the result). */
__attribute__((always_inline)) static inline void wait_idle(void)
{
    uint32_t n = 0x01000000u;
    while ((FLASH_STS & STS_OBF) && --n) {
    }
}

__attribute__((always_inline)) static inline uint16_t image_hw(const uint8_t *image, unsigned k)
{
    return (uint16_t)(image[2u * k] | (image[2u * k + 1u] << 8));
}

__attribute__((always_inline)) static inline void program_hw(volatile uint16_t *p, unsigned k, uint16_t v)
{
    wait_idle();
    FLASH_STS = STS_PRGMERR | STS_EPPERR | STS_ODF;
    FLASH_CTRL |= CTRL_FPRGM;
    p[k] = v;
    wait_idle();
    FLASH_CTRL &= ~CTRL_FPRGM;
}

__attribute__((section(".stock_settings_writer"), noinline, used))
int stock_settings_write(unsigned page, const uint8_t *image)
{
    uint32_t base;
    unsigned n;              /* halfwords */
    unsigned commit;         /* programmed last; n = none */
    switch (page) {
    case STOCK_PAGE_CURVE:
        base = CURVE_BASE;
        n = STOCK_PAGE_CURVE_LEN / 2u;
        commit = n;
        break;
    case STOCK_PAGE_A:
        base = PAGE_A_BASE;
        n = STOCK_PAGE_A_LEN / 2u;
        commit = n;
        break;
    case STOCK_PAGE_B:
        base = PAGE_B_BASE;
        n = STOCK_PAGE_B_LEN / 2u;
        commit = n;
        break;
    case STOCK_PAGE_RECORD:
        base = RECORD_BASE;
        n = STOCK_PAGE_RECORD_LEN / 2u;
        commit = RECORD_COMMIT;
        break;
    default:
        return -2;           /* no other page: nothing touched */
    }
    volatile uint16_t *const p = (volatile uint16_t *)base;

    uint32_t primask;
    __asm__ __volatile__("mrs %0, primask" : "=r"(primask));
    __asm__ __volatile__("cpsid i" ::: "memory");

    int ok = 0;
    FLASH_UNLOCK = 0x45670123u;
    FLASH_UNLOCK = 0xCDEF89ABu;
    if (!(FLASH_CTRL & CTRL_OPLK)) {
        /* At most two passes: erase, program, read back; once more on a
         * mismatch. Written as one loop so each sequence is inlined once. */
        for (unsigned pass = 0; pass < 2u && !ok; pass++) {
            wait_idle();
            FLASH_STS = STS_PRGMERR | STS_EPPERR | STS_ODF;
            FLASH_CTRL |= CTRL_SECERS;
            FLASH_ADDR = base;
            FLASH_CTRL |= CTRL_ERSTR;
            wait_idle();
            FLASH_CTRL &= ~CTRL_SECERS;
            for (unsigned k = 0; k <= n; k++) {
                /* k < n: every halfword but the commit one, ascending;
                 * k == n: the commit halfword, if the page has one. */
                const unsigned at = k < n ? k : commit;
                if ((k < n && k == commit) || at >= n) {
                    continue;
                }
                program_hw(p, at, image_hw(image, at));
            }
            ok = 1;
            for (unsigned k = 0; k < n; k++) {
                if (p[k] != image_hw(image, k)) {
                    ok = 0;
                }
            }
        }
        FLASH_CTRL |= CTRL_OPLK;
    }

    __asm__ __volatile__("msr primask, %0" ::"r"(primask) : "memory");
    return ok ? 0 : -1;
}

__attribute__((section(".stock_settings_writer"), noinline, used))
const uint8_t *stock_settings_page(unsigned page)
{
    switch (page) {
    case STOCK_PAGE_CURVE:
        return (const uint8_t *)CURVE_BASE;
    case STOCK_PAGE_A:
        return (const uint8_t *)PAGE_A_BASE;
    case STOCK_PAGE_B:
        return (const uint8_t *)PAGE_B_BASE;
    case STOCK_PAGE_RECORD:
        return (const uint8_t *)RECORD_BASE;
    default:
        return NULL;
    }
}

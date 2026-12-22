/* The update-flag writer; see update_flag.h for the contract and why each
 * outcome is safe. Self-contained on purpose: no calls out of the
 * .flag_writer window, every constant in its own literal pool. Register
 * layout from Artery's at32f403a_407_flash.h (library v2.2.3); the sequence
 * is the one stock's FUN_080066CC and the bootloader's FUN_08001868 use. */
#include <stdint.h>

#include "update_flag.h"

#ifdef UPDATE_FLAG_PROBE_TAMPER
/* Guard probe only (probe_flagwriter_tamper): a meaningful wrong change,
 * writing "start the application" instead of "update mode". The window's
 * bytes then differ from the reviewed ones and the build must fail. */
#undef UPDATE_FLAG_ENTER
#define UPDATE_FLAG_ENTER 0x0001u
#endif

#define FLASH_UNLOCK (*(volatile uint32_t *)0x40022004u)
#define FLASH_STS (*(volatile uint32_t *)0x4002200Cu)
#define FLASH_CTRL (*(volatile uint32_t *)0x40022010u)
#define FLASH_ADDR (*(volatile uint32_t *)0x40022014u)
#define SCB_AIRCR (*(volatile uint32_t *)0xE000ED0Cu)

#define STS_OBF 0x01u      /* operation busy */
#define STS_PRGMERR 0x04u
#define STS_EPPERR 0x10u
#define STS_ODF 0x20u      /* operation done */
#define CTRL_FPRGM 0x01u   /* flash program */
#define CTRL_SECERS 0x02u  /* sector erase */
#define CTRL_ERSTR 0x40u   /* erase start */
#define CTRL_OPLK 0x80u    /* operation lock */

/* Bounded busy wait: a 2 KB sector erase takes milliseconds; this allows
 * far more (16 M polls) and then carries on, because every outcome of a
 * stuck operation is still safe (update_flag.h). */
#define WAIT_IDLE()                                                       \
    do {                                                                  \
        uint32_t n_ = 0x01000000u;                                        \
        while ((FLASH_STS & STS_OBF) && --n_) {                           \
        }                                                                 \
    } while (0)

__attribute__((section(".flag_writer"), noinline, used, noreturn))
void update_flag_write_and_reset(void)
{
    volatile uint16_t *const flag = (volatile uint16_t *)UPDATE_FLAG_ADDR;

    __asm__ __volatile__("cpsid i" ::: "memory");

    FLASH_UNLOCK = 0x45670123u;
    FLASH_UNLOCK = 0xCDEF89ABu;
    if (!(FLASH_CTRL & CTRL_OPLK)) {
        WAIT_IDLE();
        FLASH_STS = STS_PRGMERR | STS_EPPERR | STS_ODF;

        FLASH_CTRL |= CTRL_SECERS;
        FLASH_ADDR = UPDATE_FLAG_ADDR;
        FLASH_CTRL |= CTRL_ERSTR;
        WAIT_IDLE();
        FLASH_CTRL &= ~CTRL_SECERS;

        if (*flag == 0xFFFFu) {
            FLASH_CTRL |= CTRL_FPRGM;
            *flag = UPDATE_FLAG_ENTER;
            WAIT_IDLE();
            FLASH_CTRL &= ~CTRL_FPRGM;
        }
        FLASH_CTRL |= CTRL_OPLK;
    }

    /* About 2 ms at 192 MHz before the reset, as stock (FUN_0800B52C). */
    for (volatile uint32_t i = 0; i < 100000u; i++) {
    }
    __asm__ __volatile__("dsb" ::: "memory");
    SCB_AIRCR = 0x05FA0004u; /* VECTKEY | SYSRESETREQ */
    __asm__ __volatile__("dsb" ::: "memory");
    for (;;) {
    }
}

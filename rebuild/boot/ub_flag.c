/*
 * The unified bootloader's update-flag writer (UNIFIED-BOOTLOADER-DESIGN.md
 * 5.5). Derived from drivers/update_flag.c (reviewed, pinned): the same
 * register sequence, the same self-contained window, but it writes 0x0001
 * ("start the application") and returns instead of resetting. It is the
 * only code of the bootloader that reaches the flag page; the flash driver
 * (flash_drv.c) cannot, by its range.
 *
 * Called only when the bootloader leaves update mode on purpose, before its
 * reset: after a successful install, after an end packet with a good slot A,
 * after a v2 RESET. Every outcome is safe: power lost between the erase and
 * the program leaves 0xFFFF, which is update mode again; 0x0001 untouched
 * means nothing happened.
 *
 * Placed by the linker at exactly 0x08000200 in the window .flag_writer,
 * padded to 256 bytes; flash_guard.py allows the unlock keys and the flag
 * address only inside that window and pins its bytes once reviewed.
 */
#include <stdint.h>

#define UB_FLAG_ADDR 0x0803E800u
#define UB_FLAG_RUN 0x0001u

#define FLASH_UNLOCK (*(volatile uint32_t *)0x40022004u)
#define FLASH_STS (*(volatile uint32_t *)0x4002200Cu)
#define FLASH_CTRL (*(volatile uint32_t *)0x40022010u)
#define FLASH_ADDR (*(volatile uint32_t *)0x40022014u)

#define STS_OBF 0x01u
#define STS_PRGMERR 0x04u
#define STS_EPPERR 0x10u
#define STS_ODF 0x20u
#define CTRL_FPRGM 0x01u
#define CTRL_SECERS 0x02u
#define CTRL_ERSTR 0x40u
#define CTRL_OPLK 0x80u

#define WAIT_IDLE()                                                       \
    do {                                                                  \
        uint32_t n_ = 0x01000000u;                                        \
        while ((FLASH_STS & STS_OBF) && --n_) {                           \
        }                                                                 \
    } while (0)

/* Sets the update flag to 0x0001 if it is not already. Returns 1 if the
 * flag reads 0x0001 afterwards. */
__attribute__((section(".flag_writer"), noinline, used))
int ub_flag_set_run(void)
{
    volatile uint16_t *const flag = (volatile uint16_t *)UB_FLAG_ADDR;
    if (*flag == UB_FLAG_RUN) {
        return 1;
    }
    FLASH_UNLOCK = 0x45670123u;
    FLASH_UNLOCK = 0xCDEF89ABu;
    if (!(FLASH_CTRL & CTRL_OPLK)) {
        WAIT_IDLE();
        FLASH_STS = STS_PRGMERR | STS_EPPERR | STS_ODF;
        FLASH_CTRL |= CTRL_SECERS;
        FLASH_ADDR = UB_FLAG_ADDR;
        FLASH_CTRL |= CTRL_ERSTR;
        WAIT_IDLE();
        FLASH_CTRL &= ~CTRL_SECERS;
        if (*flag == 0xFFFFu) {
            FLASH_CTRL |= CTRL_FPRGM;
            *flag = UB_FLAG_RUN;
            WAIT_IDLE();
            FLASH_CTRL &= ~CTRL_FPRGM;
        }
        FLASH_CTRL |= CTRL_OPLK;
    }
    return *flag == UB_FLAG_RUN;
}

/* Reads the update flag (the start flow's input). Here, so that the flag
 * page's address appears nowhere but in this pinned window (flash_guard.py
 * unified mode). */
__attribute__((section(".flag_writer"), noinline, used))
uint16_t ub_flag_read(void)
{
    return *(volatile uint16_t *)UB_FLAG_ADDR;
}
/* See flash_drv.h. Self-contained on purpose: no calls out of .boot_flash
 * (the helpers are forced inline), every constant in the section's own
 * literal pool. Register layout from Artery's at32f403a_407_flash.h
 * (library v2.2.3), the same as the flag writer's. */
#include "flash_drv.h"

#include "boot_layout.h"
#include "flash_ops.h"

#ifdef BOOT_PROBE_WIDE_LIMIT
/* Guard probe only (probe_boot_widelimit): a driver whose lower limit
 * reaches into the vendor bootloader. Its window differs from the reviewed
 * bytes, and the emulated unit must stop it (gate G5, layer 4). */
#undef BOOT_WRITE_LO
#define BOOT_WRITE_LO 0x08000000u
#endif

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

#define ARM_WORD 0x5AFEF1A5u
#define SECTOR_LO ((BOOT_WRITE_LO - BOOT_FLASH_BASE) / BOOT_SECTOR_SIZE)
#define SECTOR_HI ((BOOT_WRITE_HI - BOOT_FLASH_BASE) / BOOT_SECTOR_SIZE)

#define S __attribute__((section(".boot_flash")))
#define INL __attribute__((always_inline)) static inline

/* First word of RAM (linker script), so its address in the window's
 * literal pool never moves. */
__attribute__((section(".bss.boot_armed"))) static volatile uint32_t armed;

S void bflash_arm(void)
{
    armed = ARM_WORD;
}

S void bflash_disarm(void)
{
    armed = 0;
}

INL int in_range(uint32_t a)
{
    return a >= BOOT_WRITE_LO && a < BOOT_WRITE_HI;
}

/* Bounded wait; the CPU stalls on its own instruction fetch while an
 * operation runs (RM 5.2.2), so this normally ends at once. */
INL int wait_idle(void)
{
    uint32_t n = 0x01000000u;
    while ((FLASH_STS & STS_OBF) && --n) {
    }
    return n != 0;
}

INL int unlock(void)
{
    FLASH_UNLOCK = 0x45670123u;
    FLASH_UNLOCK = 0xCDEF89ABu;
    return !(FLASH_CTRL & CTRL_OPLK);
}

INL void lock(void)
{
    FLASH_CTRL |= CTRL_OPLK;
}

S int bflash_erase(uint32_t addr)
{
    if (armed != ARM_WORD) {
        return BOOT_ERR_FLASH;
    }
    if (!in_range(addr) || (addr & (BOOT_SECTOR_SIZE - 1u))) {
        return BOOT_ERR_RANGE;
    }
    /* The sector number against its own limits. (The compiler may fold this
     * into the address check above; the volatile re-check below stays.) */
    const uint32_t sec = (addr - BOOT_FLASH_BASE) / BOOT_SECTOR_SIZE;
    if (sec < SECTOR_LO || sec >= SECTOR_HI) {
        return BOOT_ERR_RANGE;
    }
    /* A volatile copy, read again after the unlock: the compiler would
     * otherwise drop the second check as redundant, and that check is what
     * stops a stray jump past the first one. */
    volatile uint32_t target = addr;
    if (!unlock()) {
        return BOOT_ERR_FLASH;
    }
    int ok = wait_idle();
    FLASH_STS = STS_PRGMERR | STS_EPPERR | STS_ODF;
    const uint32_t t = target;
    if (ok && armed == ARM_WORD && in_range(t) && !(t & (BOOT_SECTOR_SIZE - 1u)) && t == addr) {
        FLASH_CTRL |= CTRL_SECERS;
        FLASH_ADDR = t;
        FLASH_CTRL |= CTRL_ERSTR;
        ok = wait_idle();
        FLASH_CTRL &= ~CTRL_SECERS;
    } else {
        ok = 0;
    }
    const uint32_t sts = FLASH_STS;
    lock();
    if (!ok || (sts & (STS_PRGMERR | STS_EPPERR))) {
        return BOOT_ERR_FLASH;
    }
    const volatile uint32_t *p = (const volatile uint32_t *)addr;
    for (uint32_t i = 0; i < BOOT_SECTOR_SIZE / 4u; i++) {
        if (p[i] != 0xFFFFFFFFu) {
            return BOOT_ERR_FLASH;
        }
    }
    return BOOT_OK;
}

S int bflash_program(uint32_t addr, const uint8_t *src, uint32_t n)
{
    if (armed != ARM_WORD) {
        return BOOT_ERR_FLASH;
    }
    if ((addr & 3u) || (n & 3u) || n == 0 || n > BOOT_SECTOR_SIZE) {
        return BOOT_ERR_ARGS;
    }
    if (!in_range(addr) || addr > BOOT_WRITE_HI - n) {
        return BOOT_ERR_RANGE;
    }
    if (!unlock()) {
        return BOOT_ERR_FLASH;
    }
    int ok = wait_idle();
    FLASH_STS = STS_PRGMERR | STS_EPPERR | STS_ODF;
    FLASH_CTRL |= CTRL_FPRGM;
    for (uint32_t i = 0; ok && i < n; i += 4u) {
        const uint32_t a = addr + i;
        if (armed != ARM_WORD || !in_range(a)) {
            ok = 0;
            break;
        }
        const uint32_t w = (uint32_t)src[i] | (uint32_t)src[i + 1] << 8 | (uint32_t)src[i + 2] << 16 |
                           (uint32_t)src[i + 3] << 24;
        *(volatile uint32_t *)a = w;
        ok = wait_idle() && !(FLASH_STS & (STS_PRGMERR | STS_EPPERR));
    }
    FLASH_CTRL &= ~CTRL_FPRGM;
    lock();
    if (!ok) {
        return BOOT_ERR_FLASH;
    }
    const volatile uint8_t *p = (const volatile uint8_t *)addr;
    for (uint32_t i = 0; i < n; i++) {
        if (p[i] != src[i]) {
            return BOOT_ERR_MISMATCH;
        }
    }
    return BOOT_OK;
}

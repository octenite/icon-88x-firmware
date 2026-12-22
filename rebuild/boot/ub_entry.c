/*
 * The unified bootloader's first sector (0x08000000-0x080007FF):
 * vectors, header, the pinned flag writer (0x08000200, ub_flag.c), the
 * pinned flash driver (0x08000300, flash_drv.c) and the code in this file
 * (UNIFIED-BOOTLOADER-DESIGN.md section 2).
 *
 * No self-check fallback: the chained loader fell back to the vendor's
 * update mode, and there is no vendor bootloader now. A damaged bootloader
 * is a J6 case (UB-L4 proved that recovery on the unit).
 *
 * boot_fault catches a fault of the bootloader: it resets, counting in the
 * request cell; after three faults in a row it asks for update mode, so a
 * fault in the start path does not keep the unit from being reinstalled.
 */
#include <stdint.h>

#include "boot_cell.h"
#include "boot_layout.h"
#include "image.h"

#define S0 __attribute__((section(".boot_s0")))
#define SCB_AIRCR (*(volatile uint32_t *)0xE000ED0Cu)

extern uint32_t _estack;
void ub_main(void) __attribute__((noreturn));
void boot_reset(void) __attribute__((noreturn));
void boot_fault(void) __attribute__((noreturn));

typedef void (*vector_t)(void);

__attribute__((section(".boot_vectors"), used))
const vector_t boot_vectors[16] = {
    [0] = (vector_t)(uintptr_t)&_estack,
    [1] = boot_reset,
    [2] = boot_fault, [3] = boot_fault, [4] = boot_fault, [5] = boot_fault, [6] = boot_fault,
    [7] = boot_fault, [8] = boot_fault, [9] = boot_fault, [10] = boot_fault, [11] = boot_fault,
    [12] = boot_fault, [13] = boot_fault, [14] = boot_fault, [15] = boot_fault,
};

/* image_len and image_crc are filled in by tools/boot_pack.py (unified). */
__attribute__((section(".boot_header"), used))
const image_header boot_header = {
    .magic = IMAGE_MAGIC,
    .header_version = IMAGE_HEADER_VERSION,
    .header_size = sizeof(image_header),
    .kind = IMAGE_KIND_UNIFIED,
    .link_addr = BOOT_LOADER_BASE,
    .image_len = 0,
    .image_crc = 0,
    .version = BOOT_LOADER_VERSION,
    .flags = 0,
};

S0 void boot_reset(void)
{
    ub_main();
}

S0 void boot_fault(void)
{
    volatile boot_cell *c = (volatile boot_cell *)BOOT_CELL_ADDR;
    uint32_t n = 0;
    if (boot_cell_read(c, &n) != BOOT_REQ_FAULT) {
        n = 0;
    }
    n++;
    if (n >= 3u) {
        boot_cell_write(c, BOOT_REQ_UPDATE, 0);
    } else {
        boot_cell_write(c, BOOT_REQ_FAULT, n);
    }
    __asm__ __volatile__("dsb" ::: "memory");
    SCB_AIRCR = 0x05FA0004u; /* VECTKEY | SYSRESETREQ */
    __asm__ __volatile__("dsb" ::: "memory");
    for (;;) {
    }
}

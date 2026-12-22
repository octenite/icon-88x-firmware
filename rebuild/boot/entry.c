/*
 * The loader's first sector (0x08006000-0x080067FF): vectors, header, the
 * pinned flag writer (0x08006200, drivers/update_flag.c), and the code in
 * this file. Plan 6.1 step 2.
 *
 * The vendor bootloader writes an upload in order, so this sector is the
 * first part of the loader to be complete. Everything here is
 * self-contained (section .boot_s0; it calls only the CRC in the same
 * section and the flag writer), so it runs correctly even when the rest of
 * the loader is missing or half-written:
 *   - boot_reset checks the CRC of the whole loader against its header;
 *     on a mismatch it calls the flag writer, and the unit comes back in
 *     the vendor's update mode instead of running a damaged loader;
 *   - boot_fault catches any fault of the loader: it resets, counting in
 *     the request cell, and after three faults in a row it calls the flag
 *     writer too.
 * Neither ever writes anything but the update flag.
 */
#include <stdint.h>

#include "boot_cell.h"
#include "boot_layout.h"
#include "crc32.h"
#include "image.h"
#include "update_flag.h"

#define S0 __attribute__((section(".boot_s0")))
#define SCB_AIRCR (*(volatile uint32_t *)0xE000ED0Cu)

extern uint32_t _estack;
void loader_main(void) __attribute__((noreturn));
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

/* image_len and image_crc are filled in by tools/boot_pack.py. */
__attribute__((section(".boot_header"), used))
const image_header boot_header = {
    .magic = IMAGE_MAGIC,
    .header_version = IMAGE_HEADER_VERSION,
    .header_size = sizeof(image_header),
    .kind = IMAGE_KIND_LOADER,
    .link_addr = BOOT_LOADER_BASE,
    .image_len = 0,
    .image_crc = 0,
    .version = BOOT_LOADER_VERSION,
    .flags = 0,
};

S0 static int loader_intact(void)
{
    /* Read through a volatile pointer: the compiler must not use the
     * placeholder values of boot_header above. */
    const volatile image_header *h = (const volatile image_header *)(BOOT_LOADER_BASE + BOOT_HEADER_OFFSET);
    const uint32_t len = h->image_len;
    const uint32_t want = h->image_crc;
    if (h->magic != IMAGE_MAGIC || h->kind != IMAGE_KIND_LOADER || h->link_addr != BOOT_LOADER_BASE ||
        len < 0x800u || len > BOOT_LOADER_SIZE || (len & 3u)) {
        return 0;
    }
    uint32_t t[256];
    crc32_make_table(t);
    const uint8_t *base = (const uint8_t *)BOOT_LOADER_BASE;
    const uint32_t f = (uint32_t)IMAGE_CRC_FIELD_OFFSET;
    uint32_t crc = crc32_update(t, 0, base, f);
    crc = crc32_update(t, crc, base + f + 4u, len - f - 4u);
    return crc == want;
}

S0 void boot_reset(void)
{
    if (!loader_intact()) {
        update_flag_write_and_reset();
    }
    loader_main();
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
        boot_cell_clear(c);
        update_flag_write_and_reset();
    }
    boot_cell_write(c, BOOT_REQ_FAULT, n);
    __asm__ __volatile__("dsb" ::: "memory");
    SCB_AIRCR = 0x05FA0004u; /* VECTKEY | SYSRESETREQ */
    __asm__ __volatile__("dsb" ::: "memory");
    for (;;) {
    }
}

#include "install.h"

#include <string.h>

#include "boot_layout.h"

#define CHUNK 256u

int install_copy(const flash_ops *f, uint32_t a, uint32_t b, uint32_t len)
{
    if ((len & 3u) || len == 0 || len > BOOT_SLOT_SIZE) {
        return BOOT_ERR_ARGS;
    }
    if (memcmp(f->map(f->ctx, a), f->map(f->ctx, b), len) == 0) {
        return BOOT_OK;
    }
    for (uint32_t off = 0; off < len; off += BOOT_SECTOR_SIZE) {
        if (!f->supply_ok(f->ctx)) {
            return BOOT_ERR_SUPPLY;
        }
        int st = f->erase(f->ctx, a + off);
        if (st != BOOT_OK) {
            return st;
        }
        const uint32_t end = (off + BOOT_SECTOR_SIZE < len) ? off + BOOT_SECTOR_SIZE : len;
        for (uint32_t o = off; o < end; o += CHUNK) {
            const uint32_t n = (end - o < CHUNK) ? end - o : CHUNK;
            st = f->program(f->ctx, a + o, f->map(f->ctx, b + o), n);
            if (st != BOOT_OK) {
                return st;
            }
        }
    }
    if (memcmp(f->map(f->ctx, a), f->map(f->ctx, b), len) != 0) {
        return BOOT_ERR_MISMATCH;
    }
    return BOOT_OK;
}

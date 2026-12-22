#include "slotcheck.h"

#include "boot_layout.h"
#include "image.h"

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Bytes up to the end of the last sector of the slot that is not all 0xFF. */
static uint32_t used_sectors_len(const flash_ops *f, uint32_t base)
{
    for (uint32_t s = BOOT_SLOT_SIZE; s > 0; s -= BOOT_SECTOR_SIZE) {
        const uint8_t *p = f->map(f->ctx, base + s - BOOT_SECTOR_SIZE);
        for (uint32_t i = 0; i < BOOT_SECTOR_SIZE; i++) {
            if (p[i] != 0xFFu) {
                return s;
            }
        }
    }
    return 0;
}

/* The vector table of an image linked at BOOT_SLOT_A looks like one. */
static bool vectors_sane(const uint8_t *p)
{
    const uint32_t sp = rd32(p), pc = rd32(p + 4);
    return sp > BOOT_RAM_BASE && sp <= BOOT_RAM_BASE + 0x18000u && (sp & 3u) == 0 && (pc & 1u) &&
           (pc & ~1u) >= BOOT_SLOT_A + 8u && (pc & ~1u) < BOOT_SLOT_A + BOOT_SLOT_SIZE;
}

slot_verdict slot_check(const flash_ops *f, const journal *j, uint32_t base, uint32_t *len_out)
{
    const uint8_t *p = f->map(f->ctx, base);
    image_header h;
    const image_status st = image_check(p, BOOT_SLOT_SIZE, BOOT_SLOT_A, IMAGE_KIND_APP, &h);
    if (st == IMAGE_OK) {
        if (len_out) {
            *len_out = h.image_len;
        }
        return SLOT_RUN_HEADER;
    }
    if (st != IMAGE_BAD_MAGIC) {
        return SLOT_BAD_HEADER;
    }
    for (uint32_t i = 0; i < JOURNAL_IMG_LIVE; i++) {
        const journal_img *r = &j->img[i];
        const uint32_t len = (uint32_t)r->blocks * 512u;
        if (r->valid && len <= BOOT_SLOT_SIZE && boot_crc32(0, p, len) == r->crc) {
            /* Recorded and whole, but not a program for this slot (an upload
             * of data, or an image linked elsewhere): starting it could only
             * lock the core up. Nothing runnable -> update mode (UB5). */
            if (!vectors_sane(p)) {
                return SLOT_EMPTY;
            }
            if (len_out) {
                *len_out = len;
            }
            return SLOT_RUN_RECORD;
        }
    }
    if (journal_img_count(j)) {
        return SLOT_BAD_RECORD;
    }
    if (!vectors_sane(p)) {
        return SLOT_EMPTY;
    }
    if (len_out) {
        *len_out = used_sectors_len(f, base);
    }
    return SLOT_RUN_NO_RECORD;
}

uint32_t slot_used_len(const flash_ops *f, const journal *j, uint32_t base)
{
    uint32_t len = 0;
    const slot_verdict v = slot_check(f, j, base, &len);
    if (v == SLOT_RUN_HEADER || v == SLOT_RUN_RECORD) {
        return len;
    }
    return used_sectors_len(f, base);
}

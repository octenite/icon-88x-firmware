#include "swap.h"

#include <string.h>

#define CHUNK 256u

uint32_t swap_sectors(uint32_t len)
{
    return (len + BOOT_SECTOR_SIZE - 1u) / BOOT_SECTOR_SIZE;
}

/* dst <- src, one sector: erase, program, compare. */
static int copy_sector(const flash_ops *f, uint32_t dst, uint32_t src)
{
    if (!f->supply_ok(f->ctx)) {
        return BOOT_ERR_SUPPLY;
    }
    int st = f->erase(f->ctx, dst);
    if (st != BOOT_OK) {
        return st;
    }
    for (uint32_t o = 0; o < BOOT_SECTOR_SIZE; o += CHUNK) {
        st = f->program(f->ctx, dst + o, f->map(f->ctx, src + o), CHUNK);
        if (st != BOOT_OK) {
            return st;
        }
    }
    if (memcmp(f->map(f->ctx, dst), f->map(f->ctx, src), BOOT_SECTOR_SIZE) != 0) {
        return BOOT_ERR_MISMATCH;
    }
    return BOOT_OK;
}

static uint32_t a_sec(uint32_t i)
{
    return BOOT_SLOT_A + i * BOOT_SECTOR_SIZE;
}

static uint32_t b_sec(uint32_t i)
{
    return BOOT_SLOT_B + i * BOOT_SECTOR_SIZE;
}

int swap_run(journal *j, const flash_ops *f)
{
    if (j->mode != JOURNAL_SWAP || j->n == 0 || j->n > SWAP_MAX_SECTORS) {
        return BOOT_ERR_STATE;
    }
    const uint32_t n = j->n, total = 3u * n;
    while (j->steps < total) {
        const uint32_t s = j->steps;
        int st;
        if (s < n) {
            const uint32_t k = n - 1u - s;
            st = copy_sector(f, a_sec(k + 1u), a_sec(k));
        } else {
            const uint32_t t = s - n, i = t / 2u;
            st = (t & 1u) ? copy_sector(f, b_sec(i), a_sec(i + 1u)) : copy_sector(f, a_sec(i), b_sec(i));
        }
        if (st != BOOT_OK) {
            return st;
        }
        st = journal_append(j, f, JOURNAL_REC_STEP, s);
        if (st != BOOT_OK) {
            return st;
        }
    }
    return journal_append(j, f, JOURNAL_REC_DONE, 0);
}

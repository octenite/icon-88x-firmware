#include <stddef.h>
#include "uinstall.h"

#include "boot_layout.h"
#include "image.h"
#include "install.h"
#include "slotcheck.h"
#include "swap.h"

/* A record for slot A's image if it is headerless and unrecorded. */
static int record_slot_a(journal *j, const flash_ops *f)
{
    uint32_t len = 0;
    if (slot_check(f, j, BOOT_SLOT_A, &len) != SLOT_RUN_NO_RECORD || len == 0) {
        return BOOT_OK;
    }
    if (len / UINSTALL_BLOCK > 0xFFu) {
        return BOOT_OK; /* too long to record (49 sectors): it is copied over, not swapped */
    }
    return journal_append_image(j, f, len / UINSTALL_BLOCK, boot_crc32(0, f->map(f->ctx, BOOT_SLOT_A), len));
}

int ub_install(journal *j, const flash_ops *f, uint32_t new_len, bool record_new, uint32_t new_crc, bool trial,
               bool *copied)
{
    if (copied) {
        *copied = false;
    }
    if (j->mode != JOURNAL_IDLE || new_len == 0 || new_len > BOOT_SLOT_SIZE ||
        (record_new && (new_len % UINSTALL_BLOCK || new_len / UINSTALL_BLOCK > 0xFFu))) {
        return BOOT_ERR_STATE;
    }
    const bool a_ok = SLOT_RUNNABLE(slot_check(f, j, BOOT_SLOT_A, NULL));
    const uint32_t n_new = swap_sectors(new_len);
    const uint32_t n_old = swap_sectors(slot_used_len(f, j, BOOT_SLOT_A));
    const uint32_t n = n_new > n_old ? n_new : n_old;
    int r = journal_reserve(j, f, JOURNAL_NEED(n) + 8u);
    if (r != BOOT_OK) {
        return r;
    }
    r = record_slot_a(j, f);
    if (r != BOOT_OK) {
        return r;
    }
    if (record_new) {
        r = journal_append_image(j, f, new_len / UINSTALL_BLOCK, new_crc);
        if (r != BOOT_OK) {
            return r;
        }
    }
    if (n > SWAP_MAX_SECTORS) {
        if (copied) {
            *copied = true;
        }
        return install_copy(f, BOOT_SLOT_A, BOOT_SLOT_B, new_len);
    }
    return journal_append(j, f, JOURNAL_REC_SWAP, n | ((trial && a_ok) ? 1u << 7 : 0u));
}

int ub_swap_back(journal *j, const flash_ops *f)
{
    if (j->mode != JOURNAL_IDLE) {
        return BOOT_ERR_STATE;
    }
    uint32_t b_len = 0;
    const slot_verdict vb = slot_check(f, j, BOOT_SLOT_B, &b_len);
    if (vb != SLOT_RUN_HEADER && vb != SLOT_RUN_RECORD) {
        return BOOT_ERR_IMAGE;
    }
    const uint32_t n_b = swap_sectors(b_len), n_a = swap_sectors(slot_used_len(f, j, BOOT_SLOT_A));
    const uint32_t n = n_b > n_a ? n_b : n_a;
    if (n > SWAP_MAX_SECTORS) {
        return BOOT_ERR_RANGE;
    }
    int r = journal_reserve(j, f, JOURNAL_NEED(n) + 4u);
    if (r != BOOT_OK) {
        return r;
    }
    r = record_slot_a(j, f);
    if (r != BOOT_OK) {
        return r;
    }
    return journal_append(j, f, JOURNAL_REC_SWAP, n | 1u << 6);
}

/*
 * Which image may run, and how long it is (unified bootloader,
 * research/UNIFIED-BOOTLOADER-DESIGN.md section 6). Pure C, through
 * flash_ops; reads only.
 *
 * Order for the image in a slot (all images are linked at BOOT_SLOT_A):
 *   1. a header (IMH1 at +0x1C0)       valid -> RUN_HEADER, else BAD_HEADER
 *   2. no header, a live image record of the journal matches (length and
 *      CRC over the slot)              -> RUN_RECORD
 *   3. no header, no match:
 *      - live records exist             -> BAD_RECORD (decayed or half
 *        written; FORGET retires the records, openness rule 2)
 *      - no live record                 -> RUN_NO_RECORD if the vector
 *        table is sane (SP in RAM, reset vector odd inside slot A), else
 *        EMPTY
 * No signature, no allow-list (design section 6, BD7 withdrawn).
 */
#ifndef BOOT_SLOTCHECK_H
#define BOOT_SLOTCHECK_H

#include <stdint.h>

#include "flash_ops.h"
#include "journal.h"

typedef enum {
    SLOT_RUN_HEADER = 0,
    SLOT_RUN_RECORD = 1,
    SLOT_RUN_NO_RECORD = 2,
    SLOT_BAD_HEADER = 3,
    SLOT_BAD_RECORD = 4,
    SLOT_EMPTY = 5,
} slot_verdict;

#define SLOT_RUNNABLE(v) ((v) <= SLOT_RUN_NO_RECORD)

/* Checks the image in the slot at `base` (BOOT_SLOT_A or BOOT_SLOT_B).
 * *len_out (if not NULL) gets its length in bytes: from the header, from
 * the matching record, or, for RUN_NO_RECORD, up to the end of the last
 * sector that is not all 0xFF. */
slot_verdict slot_check(const flash_ops *f, const journal *j, uint32_t base, uint32_t *len_out);

/* Length of whatever occupies the slot, for sizing a swap: as slot_check,
 * and for anything else up to the end of the last non-erased sector. */
uint32_t slot_used_len(const flash_ops *f, const journal *j, uint32_t base);

#endif

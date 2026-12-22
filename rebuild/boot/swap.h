/*
 * Install level L2: slots A and B change places (plan 7.2, the "move"
 * method). Pure C, through flash_ops, with every step in the journal.
 *
 * For n sectors (n + 1 <= the sectors of slot A, so n <= SWAP_MAX_SECTORS):
 *   steps 0 .. n-1     move:  A[k+1] <- A[k], k = n-1 down to 0
 *   steps n .. 3n-1    swap:  t = step - n, i = t / 2
 *                             t even: A[i]   <- B[i]
 *                             t odd:  B[i]   <- A[i+1]   (the old A[i])
 * Afterwards A[0..n) holds what B held, and B[0..n) what A held. Run twice,
 * it puts everything back: the return to the previous image is the same
 * routine.
 *
 * Every step copies one whole sector: erase, program, compare. Its source
 * is not written before that step is recorded as done, so a step cut by a
 * power failure is simply done again at the next start. The journal record
 * for a step is written after the step; a torn record means the step is
 * done again, which is harmless for the same reason.
 *
 * Erases per swap: 2 per sector of slot A, 1 per sector of slot B.
 */
#ifndef BOOT_SWAP_H
#define BOOT_SWAP_H

#include <stdint.h>

#include "boot_layout.h"
#include "flash_ops.h"
#include "journal.h"

#define SWAP_MAX_SECTORS (BOOT_SLOT_SIZE / BOOT_SECTOR_SIZE - 1u)
/* The largest image an L2 install can move: one sector less than the slot. */
#define BOOT_IMAGE_MAX (SWAP_MAX_SECTORS * BOOT_SECTOR_SIZE)

/* Sectors an image of len bytes occupies. */
uint32_t swap_sectors(uint32_t len);

/* Runs the swap recorded in the journal (mode SWAP) from its next step to
 * the end, then records DONE. BOOT_OK, or the first error (the journal
 * keeps the position; the next start goes on from there). */
int swap_run(journal *j, const flash_ops *f);

#endif

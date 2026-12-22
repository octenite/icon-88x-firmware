/*
 * Install and return for the unified bootloader (research/UNIFIED-
 * BOOTLOADER-DESIGN.md sections 5.3, 5.4, 6), shared by the vendor protocol
 * (vproto.c) and v2 (proto.c). Pure C, through flash_ops.
 *
 * Order, so that a power cut at any point leaves a runnable slot A:
 *   1. slot A holds a headerless image the journal has no record of ->
 *      a record for it first;
 *   2. the new image's record, if it has no header;
 *   3. the SWAP record (the next start carries it out), or, for an image
 *      too large to swap, the copy into slot A (no way back).
 */
#ifndef BOOT_UINSTALL_H
#define BOOT_UINSTALL_H

#include <stdbool.h>
#include <stdint.h>

#include "flash_ops.h"
#include "journal.h"

#define UINSTALL_BLOCK 512u

/* Installs the image of new_len bytes waiting in slot B. record_new: it has
 * no header; new_crc is boot_crc32 over its new_len bytes (new_len a
 * multiple of 512). trial: its header asks for a trial (only taken if slot
 * A holds a runnable image to return to). *copied (if not NULL) tells
 * whether the in-place copy ran instead of a swap. BOOT_OK or an error. */
int ub_install(journal *j, const flash_ops *f, uint32_t new_len, bool record_new, uint32_t new_crc, bool trial,
               bool *copied);

/* Puts slot B's image back into slot A (v2 SWAP_BACK): only if slot B holds
 * an image with a header or a record. BOOT_OK or an error. */
int ub_swap_back(journal *j, const flash_ops *f);

#endif

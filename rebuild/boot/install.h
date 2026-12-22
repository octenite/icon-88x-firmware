/*
 * Install level L1 (plan 7.2): copy slot B over slot A. Pure C over
 * flash_ops.
 *
 * Restartable by construction: slot B is only read, so a power cut at any
 * point leaves B whole and A failing its check (its CRC covers every byte
 * the copy writes), and the next start copies again (decide.c). No journal
 * record is needed for L1.
 *
 * Wear: if A already equals B over the length, nothing is erased. Only the
 * sectors the image fills are erased, once each.
 */
#ifndef BOOT_INSTALL_H
#define BOOT_INSTALL_H

#include <stdint.h>

#include "flash_ops.h"

/* Copies len bytes (len % 4 == 0, len <= slot size) from b to a, sector by
 * sector, then compares the whole range. BOOT_OK or the first error. */
int install_copy(const flash_ops *f, uint32_t a, uint32_t b, uint32_t len);

#endif

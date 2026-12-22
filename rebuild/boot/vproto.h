/*
 * The vendor's update protocol (iMap, usbflash's vendor path), hardened, for
 * the unified bootloader (research/UNIFIED-BOOTLOADER-DESIGN.md 5.3).
 * Written from FINDINGS "The vendor bootloader" and the UB-L2 capture; no
 * vendor code (C7). Pure C, through flash_ops.
 *
 * Wire: USB-MIDI events whose MIDI message is 9F hi lo carry one byte,
 * hi << 4 | lo. Frames: 55 x10 1D 03 00 49, command, argument, ..., and the
 * 8-bit sum of every byte before it:
 *   hello  7F 00                 17 bytes
 *   model  00 <ignored>          17 bytes
 *   data   01 <n> 00 <512 bytes> 530 bytes
 *   end    02 00                 17 bytes
 * Replies: 9F <cmd> 00 (ok) or 9F <cmd> 7F (refused or bad sum).
 *
 * Hardening, against FINDINGS' list of the vendor's weaknesses:
 *   - framing resynchronises on the header, and the buffer never overruns;
 *   - "model" erases nothing outside slot B, whatever its count; it starts
 *     an upload into slot B and is acknowledged at once (iMap waits up to
 *     6 s, research/evidence/ub0-2026-12-17/imap-upload-timeouts.txt);
 *   - each slot-B sector is erased just before its first block;
 *   - block numbers: the first block sets the base (iMap starts at 0,
 *     usbflash at 1); the next must be the previous + 1 (mod 256); the same
 *     number again is acknowledged without writing (a lost ack, resent);
 *     anything else is refused;
 *   - every block is read back (flash_ops.program compares);
 *   - at most VPROTO_MAX_BLOCKS blocks;
 *   - end after a complete upload -> VP_AFTER_INSTALL; any other end ->
 *     VP_AFTER_LEAVE (the vendor's meaning, made safe by the caller: start
 *     slot A only if it passes its check).
 */
#ifndef BOOT_VPROTO_H
#define BOOT_VPROTO_H

#include <stdbool.h>
#include <stdint.h>

#include "boot_layout.h"
#include "flash_ops.h"
#include "journal.h"

#define VPROTO_BLOCK 512u
#define VPROTO_CMD_LEN 17u
#define VPROTO_DATA_LEN 530u
#define VPROTO_DATA_OFFSET 17u
/* 48 sectors: the largest image a swap can move (slot A keeps one sector
 * as the move space). */
#define VPROTO_MAX_BLOCKS ((BOOT_SLOT_SIZE / BOOT_SECTOR_SIZE - 1u) * (BOOT_SECTOR_SIZE / VPROTO_BLOCK))

enum { VP_HELLO = 0x7F, VP_MODEL = 0x00, VP_DATA = 0x01, VP_END = 0x02 };

typedef enum {
    VP_AFTER_NONE = 0,
    VP_AFTER_INSTALL, /* a complete upload ended: record it and swap */
    VP_AFTER_LEAVE,   /* an end without a complete upload: leave if slot A is good */
} vp_after;

typedef struct {
    uint8_t buf[VPROTO_DATA_LEN];
    uint32_t n;          /* bytes in buf */
    uint8_t sum;         /* 8-bit sum of buf[0..n) */
    bool active;         /* a "model" started an upload */
    uint32_t blocks;     /* blocks written into slot B */
    uint8_t last_block;  /* block number of the last accepted block */
    uint32_t crc;        /* boot_crc32 over the blocks written */
    uint32_t slot;       /* where the upload goes (BOOT_SLOT_B) */
    vp_after after;
    int last_error;      /* BOOT_ERR_* of the last refused frame, for IDENTIFY */
} vproto;

void vproto_init(vproto *v, uint32_t slot);

/* Feeds one USB-MIDI event. Returns the number of reply events written to
 * out (0 or 1); a reply is a USB-MIDI event with header 0x09. */
uint32_t vproto_feed(vproto *v, const flash_ops *f, const uint8_t ev[4], uint8_t out[1][4]);

/* After VP_AFTER_INSTALL: records the image (four journal records) and the
 * swap that brings it into slot A (no trial: a headerless image cannot
 * confirm). The next start carries the swap out (flow). Images too large to
 * swap are copied in place, with no way back (design 6). Returns BOOT_OK or
 * an error; nothing in slot A is touched before the records are written. */
int vproto_commit(const vproto *v, journal *j, const flash_ops *f);

#endif

/*
 * Upload protocol v2 (plan 8.2). Pure C: USB-MIDI packets in, USB-MIDI
 * packets out, flash through flash_ops.
 *
 * Frame on the wire (one SysEx message):
 *   F0 1D 03 20 29 7E  <body, 7-in-8 packed (sysex7.h)>  F7
 * Stock 1.06 matches "F0 1D 03" then requires "20 29 00"; 7E sends its
 * parser back to idle, and SysEx data bytes cannot contain F0, so no part
 * of a v2 frame can be read as a stock command (proven in emulation before
 * any frame reaches a unit: tools/oracle/v2_inert.py).
 *
 * Body of a request:  cmd, seq, arguments..., CRC-32 (LE) of cmd..arguments
 * Body of a reply:    cmd | 0x40, seq, status, results..., CRC-32 (LE)
 * The reply goes out on the cable the request came in on.
 *
 * Commands (all integers little-endian):
 *   0x01 IDENTIFY                         -> identify block (proto.c)
 *   0x02 BEGIN    len u32, crc u32        -> high-water u32
 *        Same len and crc as the session in progress: resume, keep what
 *        has arrived. Otherwise a new session; nothing is erased yet.
 *   0x03 DATA     offset u32, 4..256 bytes (multiple of 4)  -> high-water
 *        offset <= high-water; bytes below the high-water must equal flash
 *        (a resend is acknowledged, not written); each sector of slot B is
 *        erased when the first byte for it arrives, never twice a session.
 *   0x04 STATUS                           -> state u8, len, crc, high-water
 *   0x05 COMMIT                           -> (status only)
 *        Needs the whole image: CRC over slot B, the header and vectors for
 *        slot A. Protocol 2 (L2): records the swap in the journal; the loader
 *        resets and the next start carries it out (flow.c, swap.c), then
 *        the trial (plan 7.3). Without a journal, or when slot A holds an
 *        image too large to move, the L1 copy (install.c) runs here.
 *        BEGIN, DATA and COMMIT answer "wrong state" while a swap or a
 *        trial is open: slot B then holds the image to return to.
 *   0x06 ABORT                            -> (status only)
 *   0x07 READ_CRC slot u8 (0 A, 1 B, 2 loader), offset u32, len u32 -> crc
 *   0x08 RESET                            -> (status only), then a reset
 * No command takes an address: every write lands in slot B, and the install
 * writes only slot A.
 *
 * Protocol 3 (the unified bootloader, BOOT_UNIFIED; research/UNIFIED-
 * BOOTLOADER-DESIGN.md 5.4):
 *   IDENTIFY adds 8 bytes: bootloader kind u8 (1 = unified), the
 *        bootloader's header CRC u32, slot A and slot B verdicts u8
 *        (slotcheck.h), live image records u8.
 *   BEGIN    len u32, crc u32 [, flags u8]: flags bit 0 = a headerless image
 *        (len a multiple of 512; the bootloader records its length and CRC).
 *   COMMIT   through uinstall.c: a record for an unrecorded headerless image
 *        in slot A first, then the new one's record (headerless), then the
 *        swap; the trial only for a header that asks and a runnable slot A.
 *   0x09 SWAP_BACK                        -> (status only), then a reset:
 *        slot B's image (header or record) back into slot A.
 *   0x0A FORGET                           -> (status only): retires every
 *        image record (design section 6, openness rule 2).
 */
#ifndef BOOT_PROTO_H
#define BOOT_PROTO_H

#include <stdbool.h>
#include <stdint.h>

#include "flash_ops.h"
#include "journal.h"

/* 1: loader 0.901 (L1). 2: L2, the journal, IDENTIFY 6 bytes longer.
 * 3: the unified bootloader (headerless images, SWAP_BACK, FORGET). */
#ifdef BOOT_UNIFIED
#define PROTO_VERSION 3u
#else
#define PROTO_VERSION 2u
#endif
#define PROTO_MAX_DATA 256u
#define PROTO_PREFIX_LEN 6u
/* Raw request: cmd, seq, offset, data, crc. */
#define PROTO_MAX_RAW (2u + 4u + PROTO_MAX_DATA + 4u)
/* SysEx bytes between F0 and F7, prefix after F0 included. */
#define PROTO_MAX_SYSEX (PROTO_PREFIX_LEN - 1u + PROTO_MAX_RAW + (PROTO_MAX_RAW + 6u) / 7u)
#define PROTO_MAX_REPLY_RAW 64u
#define PROTO_MAX_REPLY_PACKETS 32u

enum {
    PROTO_IDENTIFY = 0x01,
    PROTO_BEGIN = 0x02,
    PROTO_DATA = 0x03,
    PROTO_STATUS = 0x04,
    PROTO_COMMIT = 0x05,
    PROTO_ABORT = 0x06,
    PROTO_READ_CRC = 0x07,
    PROTO_RESET = 0x08,
    PROTO_SWAP_BACK = 0x09, /* protocol 3 */
    PROTO_FORGET = 0x0A,    /* protocol 3 */
    /* ENTER, always with seq 0, so its frame is one fixed byte string that
     * the application behind the loader compares whole (app/service.c): the
     * application resets into the loader's update mode. The loader itself
     * acknowledges it (it is there already). */
    PROTO_ENTER = 0x10,
};

typedef enum { PROTO_IDLE = 0, PROTO_RECEIVING = 1 } proto_session;

/* What the loader must do once the reply has been sent. */
typedef enum { PROTO_AFTER_NONE = 0, PROTO_AFTER_RESET, PROTO_AFTER_RESET_INSTALLED } proto_after;

typedef struct {
    /* SysEx assembly */
    uint8_t sx[PROTO_MAX_SYSEX];
    uint32_t sx_len;
    bool sx_active;
    bool sx_overflow;
    uint8_t cable;
    /* session */
    proto_session state;
    uint32_t len, crc, hw, erased_upto;
    proto_after after;
#ifdef BOOT_UNIFIED
    bool raw; /* the session's image has no header */
#endif
} proto_state;

typedef struct {
    flash_ops flash;
    uint8_t loader_version[4];
    uint32_t reset_cause;
    journal *journal; /* NULL: no L2, installs copy (L1) */
#ifdef BOOT_UNIFIED
    uint32_t loader_crc; /* the bootloader's own header CRC, for IDENTIFY */
#endif
} proto_env;

void proto_init(proto_state *s);

/*
 * Feeds one USB-MIDI event packet. When it completes a v2 frame, handles
 * it and writes the reply as USB-MIDI packets to out; returns their number
 * (0 if the packet completed nothing of ours). Packets that are not SysEx
 * are ignored without disturbing a frame in progress.
 */
uint32_t proto_feed(proto_state *s, const proto_env *e, const uint8_t packet[4],
                    uint8_t out[PROTO_MAX_REPLY_PACKETS][4]);

/* Builds a request frame as SysEx bytes (F0 ... F7) into out; for the host
 * tests and as the reference for the host tool. Returns its length. */
uint32_t proto_build_request(uint8_t cmd, uint8_t seq, const uint8_t *args, uint32_t n,
                             uint8_t *out, uint32_t out_max);

#endif

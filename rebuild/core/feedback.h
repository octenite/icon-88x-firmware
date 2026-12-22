#ifndef CORE_FEEDBACK_H
#define CORE_FEEDBACK_H

#include <stdbool.h>
#include <stdint.h>

#include "buttons.h"
#include "display.h"

/* What stock 1.06 does with every USB-MIDI packet it receives: its parser
 * FUN_08006960 (8 KB), which the USB OUT handler FUN_08009F60 calls for the
 * packet in 0x20000018 (b1 b2 b3 header). Read 2026-12-21 from the decompile
 * and the disassembly and compared with stock in the emulator
 * (tools/oracle/feedback_diff.py); research/M5-PLAN.md.
 *
 * One else-if chain, in this order:
 *  1. the iCON SysEx (header table 0x08016A97, F0 1D 03 20 29 00), a state
 *     machine in 0x200003A6: F0 1D 03 -> 1; then 20 29 00 -> 2, 20 29 02
 *     -> 3, 20 29 01 -> 5 (anything else -> 0). State 2: 7F 7F = enter
 *     update (FUN_0800B52C), <12 7F = mode select (FUN_080123FC, arms the
 *     settings stream), 01 00 F7 on cable 2 = version request. State 3:
 *     02 08 00 on cable 2 -> 4 (the custom curve, collected until F7 into
 *     0x20001044); 01 00 F7 on cable 2 clears the TRANS and Octave LEDs and
 *     refreshes. State 5: 35 01 F7 = save (FUN_08012BA8). Every packet the
 *     machine looks at is consumed;
 *  2. the settings stream (0x200003AB; FUN_08012C18): every packet;
 *  3. mode 6 (Pro Tools): HUI zone/port LEDs (B0 0C zz, B0 2C 4p/0p) and
 *     the V-Pot ring of strip 1 (B0 10 vv); any cable; nothing else;
 *  4. every other mode: a byte F0 anywhere in the packet starts collecting a
 *     SysEx into 0x20001E66 (index 0x200003A4, stops at 0x40) and shows the
 *     selected channel; while collecting, every packet goes there, and at
 *     F7 the mode's Mackie LCD rules run, then the Mackie handshake reply
 *     (F0 00 00 66 14 00/1A F7: three CIN-B packets on cable 0). Otherwise,
 *     on USB cable 1 only: note-on LEDs (control records), REC/SOLO/MUTE
 *     per channel, SELECT (notes 18-1F), the V-Pot rings (B0 30-37; in mode
 *     7 the encoder's own CC instead), the fader positions (E0-E8).
 *
 * M6: the mode select as stock's parser does it (the mode into the record
 * buffer's byte 0x22 and the panel's mode, the event, which installs the
 * stored settings and the mode's table: FUN_080123FC, the app's; then the
 * stream armed at index 0), and the settings stream FUN_08012C18 (below);
 * the save and the curve's completion are reported (the app writes). The
 * version and enter-update requests are acted on by core/config (its own
 * copy of the same matching); here they only advance the state machine as
 * stock's does.
 *
 * The settings stream (0x200003AB armed; every packet that is not the iCON
 * SysEx, on any cable, goes here and nowhere else): index 0x200003AC, 8 bits.
 * A packet 9F hi lo is one byte (lo & 0x0F) | (hi << 4): bytes 0-26 into the
 * record buffer (0x200012B3), bytes 27- into the mode-7 buffer (0x20001BBE +
 * index - 27). From index 27 on, 9E 7F xx ends it: the marker 0x55 into the
 * record buffer, the stream disarmed, the record flagged for the save
 * (0x200003BF), the stream-end event (FUN_0800B53C, the app's: keybed,
 * pedal and wheel records from the buffer, and in mode 7 the active table
 * from the mode-7 buffer), REC/SOLO/MUTE (r5 bits 1-3) cleared, refresh.
 * Stock has no bound: the index is 16 bits (ldrh/strh), so bytes past 152
 * run on past the 125-byte mode-7 buffer through RAM. F4 (default) stops
 * storing at index 152 (27 + 125) and ignores further bytes; the end still
 * works. Without F4 the index runs on as stock's, but bytes past the 125
 * are not stored (the model cannot reproduce stock's overrun of its RAM;
 * stock_settings_diff.py shows it on stock).
 *
 * Stock aliases memory, and the rebuild keeps it where it is visible:
 *  - the ring values 0x2000039B[ch - 1] are read for ch 1-9; ring[8] is
 *    0x200003A3, the collecting flag (0 whenever it is read there);
 *  - the SysEx buffer is 64 bytes and 0x20001E66 + 0x40 is the fader
 *    pick-up value of channel 1 (0x20001EA6, core/analog's pickup[0]): a
 *    longer SysEx, and the LCD text of channel 9 in modes 1-2, write the
 *    pick-up values. F23 (default) gives the buffer its own 16 bytes there.
 *  - a glyph is read at 0x0801648F + c - 0x3F (or - 0x5F) for any byte c,
 *    so symbols and lowercase letters read the ROM around the letter table
 *    (stock's ROM bytes, from stock_feedback_rom, unless F8).
 *
 * Fixes (bits of fixes; FEEDBACK_FIXES_DEFAULT; STOCK-DIFFERENCES):
 *  F5  a ring value of 0 (low nibble 0) clears the ring (r5 bits 5-7, r6),
 *      at the three places stock draws a ring value;
 *  F6  Logic's offset test as evidently meant (build switch, default off);
 *  F7  Logic's shown text kept apart from the SysEx buffer;
 *  F8  past the letter table, a character's own form: lowercase as its
 *      capital, digits, '-', '_', other symbols blank (the user's decision
 *      2026-12-21);
 *  F9  the third digit's lowercase test looks at the third character
 *      (modes 4, 9, 10, 11 share the code);
 *  F23 the SysEx buffer's bytes 0x40-0x4F are its own, not the pick-up
 *      values;
 *  F4  the settings stream stores at most 152 bytes (M6). */

#define FEEDBACK_F5 (1u << 0)
#define FEEDBACK_F6 (1u << 1)
#define FEEDBACK_F7 (1u << 2)
#define FEEDBACK_F9 (1u << 3)
#define FEEDBACK_F23 (1u << 4)
#define FEEDBACK_F8 (1u << 5)
#define FEEDBACK_F4 (1u << 6)
#ifdef FEEDBACK_LOGIC_F6
#define FEEDBACK_FIXES_DEFAULT \
    (FEEDBACK_F4 | FEEDBACK_F5 | FEEDBACK_F6 | FEEDBACK_F7 | FEEDBACK_F8 | FEEDBACK_F9 | FEEDBACK_F23)
#else
#define FEEDBACK_FIXES_DEFAULT (FEEDBACK_F4 | FEEDBACK_F5 | FEEDBACK_F7 | FEEDBACK_F8 | FEEDBACK_F9 | FEEDBACK_F23)
#endif

/* m[]: stock 0x20000398-0x200003A6, in stock's order. */
enum {
    FB_REC = 0,      /* 0x20000398  REC per channel, bit ch-1 */
    FB_SOLO = 1,     /* 0x20000399 */
    FB_MUTE = 2,     /* 0x2000039A */
    FB_RING = 3,     /* 0x2000039B  V-Pot ring value per channel, 8 */
    FB_CAPTURE = 11, /* 0x200003A3  collecting a SysEx */
    FB_INDEX = 12,   /* 0x200003A4  its write index, 0-0x40 */
    FB_ZONE = 13,    /* 0x200003A5  HUI zone */
    FB_ICON = 14,    /* 0x200003A6  iCON SysEx state 0-5 */
    FB_M_SIZE = 15
};
#define FEEDBACK_SYSEX_SIZE 0x40u
#define FEEDBACK_CURVE_SIZE 0x101u
#define FEEDBACK_RECORD_SIZE 0x23u
#define FEEDBACK_MODE7_SIZE 125u    /* the mode-7 table: stream bytes 27-151 */
#define FEEDBACK_STREAM_MAX 152u    /* F4 */

typedef struct {
    uint8_t m[FB_M_SIZE];
    uint8_t sysex[FEEDBACK_SYSEX_SIZE]; /* 0x20001E66 */
    uint8_t sysex_ext[16];              /* F23: buffer bytes 0x40-0x4F */
    uint8_t pre[6];                     /* 0x20001E60-65, read at buffer index -6..-1 (stock: 0) */
    uint8_t text[3];                    /* F7: Logic's shown text (stock: buffer 0x32-0x34) */
    uint8_t curve[FEEDBACK_CURVE_SIZE]; /* 0x20001044 */
    uint16_t curve_index;               /* 0x200003BC */
    uint8_t curve_done;                 /* 0x200003BE */
    uint32_t fixes;
    /* M6 (after the fields above, whose offsets tools read). */
    uint8_t stream;                                /* 0x200003AB: the settings stream armed */
    uint8_t record_pending;                        /* 0x200003BF: the record to save */
    uint16_t stream_index;                         /* 0x200003AC, 16 bits as stock's */
    uint8_t record[FEEDBACK_RECORD_SIZE];          /* 0x200012B3: the record buffer */
    uint8_t mode7[FEEDBACK_MODE7_SIZE];            /* 0x20001BBE: stream bytes 27-151 */
    uint8_t curve_uploads;                         /* uploads completed (F7 seen); rebuild only */
} feedback_ctx;

typedef enum {
    FEEDBACK_EV_DELAY = 1,       /* stock FUN_080066B2(arg) between the handshake packets */
    FEEDBACK_EV_REFRESH = 2,     /* stock FUN_08011E88: write r0-r8 to the CH423S */
    FEEDBACK_EV_UPDATE = 3,      /* stock FUN_0800B52C: enter update (core/config acts) */
    FEEDBACK_EV_MODE_SELECT = 4, /* arg: the mode, already set (stock FUN_080123FC: the app installs) */
    FEEDBACK_EV_VERSION = 5,     /* stock 0x200003B4 = 1 (core/config acts) */
    FEEDBACK_EV_SAVE = 6,        /* stock FUN_08012BA8 (the app writes) */
    FEEDBACK_EV_STREAM_END = 7,  /* stock FUN_0800B53C (the app applies the record buffer) */
} feedback_event;

typedef void (*feedback_send_fn)(const uint8_t packet[4]);
typedef void (*feedback_event_fn)(feedback_event e, uint8_t arg);

/* Stock's power-on state (.data and .bss: all zero), with fixes. */
void feedback_init(feedback_ctx *f, uint32_t fixes);

/* One received packet {header, b1, b2, b3}. b: the shared panel state
 * (mode, channel, channel_alt, bank_state, flip, flip_timer, master_view,
 * r7/r8 normal and master); pickup: core/analog's pickup[16] (0x20001EA6);
 * table: the active mode table (0x20000253, 0x87 bytes). */
void feedback_packet(feedback_ctx *f, buttons_ctx *b, display_state *d, uint8_t pickup[16],
                     const uint8_t *table, const uint8_t packet[4], feedback_send_fn send,
                     feedback_event_fn ev);

#endif

#ifndef CORE_PANEL_H
#define CORE_PANEL_H

#include <stdbool.h>
#include <stdint.h>

/* Panel buttons and encoder: stock 1.06's state logic, pure (no hardware).
 *
 * Buttons (stock FUN_080107B0, after its four row reads). A row byte is
 * PC7..PC0 read with that row selected: a pressed button reads 0. Per row:
 *   prev_raw = raw;  raw = the new read;
 *   prev_state = state;  state = prev_raw  (stock writes
 *       prev_raw & raw | prev_raw, which is prev_raw: the state follows the
 *       raw read one scan late; there is no debounce);
 *   changed  = prev_state ^ state;
 *   pressed  = changed & prev_state   (1 -> 0: newly pressed);
 *   released = changed & state        (0 -> 1: newly released);
 *   held     = (held | pressed) & ~released.
 * RAM in stock: raw 0x2000021A, prev_raw 0x2000021E, prev_state
 * 0x2000022A, state 0x2000022E, changed 0x20000232, pressed 0x20000222,
 * released 0x20000226, held 0x20000236 (4 bytes each).
 *
 * The bit map (FINDINGS "Button map", live): row 0 READ 01, WRITE 02, JOG 04,
 * PROGRAM 08, REWIND 10, FF 20, LOOP 40, STOP 80; row 1 REC 01, PLAY 02,
 * Channel > 04, Bank > 08, Channel < 10, Bank < 20, TRANS 40, Octave >> 80;
 * row 2 Octave << 01, channel REC 02, SOLO 04, MUTE 08, MASTER 10, sustain
 * pedal 20, PAN 40, encoder push 80; row 3 FLIP 01.
 *
 * Encoder (stock FUN_08009C58, after its read of PC0 = A, PC1 = B with the
 * encoder row selected; 1 = the line reads high):
 *   prev_a = a; prev_b = b; a, b = the new reads;
 *   old_a = sa; old_b = sb;  sa = prev_a; sb = prev_b  (as for the buttons,
 *       stock's prev & cur | prev is prev);
 *   fall_a = (old_a ^ sa) & old_a;  fall_b = (old_b ^ sb) & old_b;
 *   rise_a = (old_a ^ sa) & sa;     rise_b = (old_b ^ sb) & sb;
 *   latch_a = (latch_a | fall_a) & ~rise_a;  latch_b likewise.
 * RAM in stock: a 0x2000037F, b 0x20000380, prev 0x2000037D/E, old
 * 0x20000381/2, s 0x20000383/4, fall 0x20000387/8, rise 0x20000389/A,
 * latch 0x2000038B/C (one byte each, values 0 or 1). */

#define PANEL_ROWS 4u

typedef struct {
    uint8_t raw[PANEL_ROWS];
    uint8_t prev_raw[PANEL_ROWS];
    uint8_t state[PANEL_ROWS];
    uint8_t prev_state[PANEL_ROWS];
    uint8_t changed[PANEL_ROWS];
    uint8_t pressed[PANEL_ROWS];
    uint8_t released[PANEL_ROWS];
    uint8_t held[PANEL_ROWS];
} panel_buttons;

typedef struct {
    uint8_t a, b;
    uint8_t prev_a, prev_b;
    uint8_t old_a, old_b;
    uint8_t sa, sb;
    uint8_t fall_a, fall_b;
    uint8_t rise_a, rise_b;
    uint8_t latch_a, latch_b;
} panel_encoder;

/* The power-on values are stock's initialised data (.data, read from the
 * 1.06 image; corrected in M3 stage 5, which assumed zeroed RAM before):
 * buttons raw, prev_raw, state, prev_state 0xFF (all released), the edges
 * and held 0; encoder a, b, prev, old, s 1 (both lines high), the edges and
 * latches 0. So a button held from power-on reads as pressed on the second
 * of stock's three start-up scans and is `held` after them, which is what
 * the power-on combinations test (JOG menu, factory reset, LED test). */
void panel_buttons_init(panel_buttons *s);
void panel_buttons_update(panel_buttons *s, const uint8_t rows[PANEL_ROWS]);

void panel_encoder_init(panel_encoder *e);
void panel_encoder_update(panel_encoder *e, uint8_t a, uint8_t b);

#endif

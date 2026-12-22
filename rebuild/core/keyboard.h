/*
 * Keybed notes and velocity (FIRMWARE-PLAN 5.2 core/keyboard, REFERENCE 1.5).
 *
 * Mirrors stock FUN_080130D8(key, ticks): the note number is computed and
 * stored per key at note-on and reused for its note-off; the packet is
 * {header, status, note, velocity} with header = (port nibble << 4) | 9.
 *
 * Stock (8-bit arithmetic):
 *   stored = key + octave*12 + transpose - adj_sub - 0x3F + adj_add  (8-bit)
 *   sent   = stored - 0x14, clamped to 0..127
 * so below note 0 the stored byte wraps and the lowest keys send 127, and
 * every key above 127 sends 127 (defect 17, FIRMWARE-PLAN 7).
 *
 * Rebuild (difference F17 in research/STOCK-DIFFERENCES.md; the user's
 * decision of 2026-12-16): the same sum in full
 * width, note = stored - 0x14. A key whose note falls outside 0..127, at
 * either end, sends nothing, and neither does its note-off. In range the
 * packet is identical to stock's. As in stock, the note is stored at
 * note-on and kept: a note-off reuses it (repeated note-offs repeat it), and
 * a note-off before any note-on sends note 0.
 *
 * Velocity from the elapsed ticks t (0xFF = note-off): t -= 3 when
 * 2 < t < 0x8F; t = 0 when t < 3; then by curve index:
 *   0-2 tables 1-3; 3: T1+10 (max 127) if T2 != 0 else 0;
 *   4: T1-10 if T2 > 10, 1 if T2 is 1..10, else 0; 5: 40; 6: 127
 *   (5 and 6: 0 for note-off).
 * Curve 7 (custom): stock sends a leftover stack byte (defect 3). The fix (difference F3)
 * looks the elapsed ticks up in the stored 256-byte custom curve, like
 * curves 1-3 (note-off: 0). That table format is INFERRED (FIRMWARE-PLAN 7,
 * row 3) and is confirmed against iMap's curve editor in the M6 live check.
 * D-M6-3 (the user's decision 2026-12-21): custom_curve is set only when
 * the curve is valid (all 256 values 0-127: core/settings); with
 * custom_curve NULL, curve 7 sends as curve 1 (note-off included).
 */
#ifndef CORE_KEYBOARD_H
#define CORE_KEYBOARD_H

#include <stdint.h>

#define KEYBOARD_KEYS 88
#define KEYBOARD_NOTE_OFF_TICKS 0xFF
#define KEYBOARD_NOTE_SILENT 0xFF /* note[] entry: no note sounding for this key */

typedef struct {
    uint8_t status;     /* stream byte 0, e.g. 0x90 */
    uint8_t octave;     /* stream byte 1 (default 8) */
    uint8_t transpose;  /* stream byte 2 (default 8) */
    uint8_t curve;      /* stream byte 3: 0..6 curves 1-7, 7 custom */
    uint8_t port;       /* stream byte 4; header = (port << 4) | 9 in 8 bits, as stock */
} keyboard_settings;

typedef struct {
    keyboard_settings set;
    uint8_t adj_sub;              /* stock 0x2000037C */
    uint8_t adj_add;              /* stock 0x20000219 */
    const uint8_t *custom_curve;  /* 256 valid bytes, or NULL (then curve 7 sends as curve 1) */
    uint8_t note[KEYBOARD_KEYS];  /* sent note 0..127 or KEYBOARD_NOTE_SILENT
                                     (stock keeps the 8-bit stored value at 0x20001238) */
} keyboard_state;

void keyboard_init(keyboard_state *k, const keyboard_settings *s);

/* One key event: ticks = elapsed ticks (0..254) for note-on, or
 * KEYBOARD_NOTE_OFF_TICKS. Returns 1 and writes the USB-MIDI packet to out,
 * or returns 0 (out untouched) when the key's last note-on was outside
 * 0..127. */
int keyboard_event(keyboard_state *k, uint8_t key, uint8_t ticks, uint8_t out[4]);

/* The velocity alone (exposed for tests). */
uint8_t keyboard_velocity(const keyboard_state *k, uint8_t ticks);

#endif

/* core/keyboard: properties stated in REFERENCE 1.5 (no stock image needed).
 * The exhaustive comparison with stock's own routine is the private
 * tools/oracle/keyboard_diff.py (stock's packets everywhere except the
 * intended fixes 3 and 17). */
#include "check.h"
#include "keyboard.h"
#include "stock_tables.h"

int main(void)
{
    keyboard_state k;
    const keyboard_settings factory = {0x90, 8, 8, 0, 0xF0};
    uint8_t p[4];

    /* Factory settings: key 0 = A0 (21), key 87 = C8 (108); header 09. */
    keyboard_init(&k, &factory);
    CHECK_EQ_INT(keyboard_event(&k, 0, 50, p), 1);
    CHECK_EQ_INT(p[0], 0x09);
    CHECK_EQ_INT(p[1], 0x90);
    CHECK_EQ_INT(p[2], 21);
    keyboard_event(&k, 87, 50, p);
    CHECK_EQ_INT(p[2], 108);

    /* A note-off reuses the note stored at note-on, even after an octave
     * change. */
    keyboard_event(&k, 39, 20, p);
    uint8_t on_note = p[2];
    k.set.octave = 9;
    CHECK_EQ_INT(keyboard_event(&k, 39, KEYBOARD_NOTE_OFF_TICKS, p), 1);
    CHECK_EQ_INT(p[2], on_note);
    /* As stock: a repeated note-off repeats the stored note, and a note-off
     * before any note-on sends note 0. */
    CHECK_EQ_INT(keyboard_event(&k, 39, KEYBOARD_NOTE_OFF_TICKS, p), 1);
    CHECK_EQ_INT(p[2], on_note);
    CHECK_EQ_INT(keyboard_event(&k, 50, KEYBOARD_NOTE_OFF_TICKS, p), 1);
    CHECK_EQ_INT(p[2], 0);

    /* Difference F17: keys shifted outside 0..127 send nothing, at both ends, and
     * neither does their note-off. Reachable limits: octave 4..12, transpose
     * 0..20 (FUN_0800B64C). Stock sent 127 for the wrapped low keys and
     * clamped high keys to 127. */
    keyboard_settings hi = factory, lo = factory;
    hi.octave = 12;
    hi.transpose = 20;
    keyboard_init(&k, &hi);  /* note = key + 81 */
    CHECK_EQ_INT(keyboard_event(&k, 46, 50, p), 1);
    CHECK_EQ_INT(p[2], 127);
    CHECK_EQ_INT(keyboard_event(&k, 47, 50, p), 0);
    CHECK_EQ_INT(keyboard_event(&k, 87, 50, p), 0);
    CHECK_EQ_INT(keyboard_event(&k, 87, KEYBOARD_NOTE_OFF_TICKS, p), 0);
    CHECK_EQ_INT(keyboard_event(&k, 46, KEYBOARD_NOTE_OFF_TICKS, p), 1);
    CHECK_EQ_INT(p[2], 127);

    lo.octave = 4;           /* lowest octave, factory transpose: key - 27 */
    keyboard_init(&k, &lo);
    for (int key = 0; key <= 26; key++) {
        CHECK_EQ_INT(keyboard_event(&k, (uint8_t)key, 50, p), 0);
        CHECK_EQ_INT(keyboard_event(&k, (uint8_t)key, KEYBOARD_NOTE_OFF_TICKS, p), 0);
    }
    CHECK_EQ_INT(keyboard_event(&k, 27, 50, p), 1);
    CHECK_EQ_INT(p[2], 0);
    CHECK_EQ_INT(keyboard_event(&k, 28, 50, p), 1);
    CHECK_EQ_INT(p[2], 1);
    lo.transpose = 0;        /* both lowest: key - 35 */
    keyboard_init(&k, &lo);
    CHECK_EQ_INT(keyboard_event(&k, 0, 50, p), 0);
    CHECK_EQ_INT(keyboard_event(&k, 34, 50, p), 0);
    CHECK_EQ_INT(keyboard_event(&k, 35, 50, p), 1);
    CHECK_EQ_INT(p[2], 0);

    /* A key held across an octave change into the silent range keeps its
     * note-off; a silent key pressed before the change stays silent. */
    keyboard_init(&k, &factory);
    keyboard_event(&k, 0, 50, p);   /* note 21 */
    k.set.octave = 4;
    CHECK_EQ_INT(keyboard_event(&k, 0, KEYBOARD_NOTE_OFF_TICKS, p), 1);
    CHECK_EQ_INT(p[2], 21);
    keyboard_event(&k, 1, 50, p);   /* silent at octave 4 */
    k.set.octave = 8;
    CHECK_EQ_INT(keyboard_event(&k, 1, KEYBOARD_NOTE_OFF_TICKS, p), 0);

    /* Velocity: curve 1 at the slowest/fastest strike, curves 6 and 7 fixed. */
    keyboard_init(&k, &factory);
    CHECK_EQ_INT(keyboard_velocity(&k, 0), stock_curve1[0]);
    CHECK_EQ_INT(keyboard_velocity(&k, 10), stock_curve1[7]); /* t - 3 */
    k.set.curve = 5;
    CHECK_EQ_INT(keyboard_velocity(&k, 100), 40);
    CHECK_EQ_INT(keyboard_velocity(&k, KEYBOARD_NOTE_OFF_TICKS), 0);
    k.set.curve = 6;
    CHECK_EQ_INT(keyboard_velocity(&k, 100), 127);

    /* Curve 7 (difference F3): the stored custom curve, indexed like curves 1-3. */
    static uint8_t custom[256];
    for (int i = 0; i < 256; i++) custom[i] = (uint8_t)(127 - i / 2);
    k.set.curve = 7;
    /* D-M6-3: no valid curve stored or uploaded: as curve 1, note-off too. */
    CHECK_EQ_INT(keyboard_velocity(&k, 100), stock_curve1[97]);
    CHECK_EQ_INT(keyboard_velocity(&k, KEYBOARD_NOTE_OFF_TICKS), stock_curve1[0xFF]);
    k.custom_curve = custom;
    CHECK_EQ_INT(keyboard_velocity(&k, 100), custom[97]);
    CHECK_EQ_INT(keyboard_velocity(&k, KEYBOARD_NOTE_OFF_TICKS), 0);
    CHECK_DONE();
}

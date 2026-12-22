#include "keyboard.h"

#include <string.h>

#include "stock_tables.h"

uint8_t keyboard_velocity(const keyboard_state *k, uint8_t ticks)
{
    unsigned t = ticks;
    if (t != KEYBOARD_NOTE_OFF_TICKS) {
        if (t > 2 && t < 0x8F) {
            t -= 3;
        }
        if (t < 3) {
            t = 0;
        }
    }
    const uint8_t t1 = stock_curve1[t], t2 = stock_curve2[t], t3 = stock_curve3[t];
    switch (k->set.curve) {
    case 0:
        return t1;
    case 1:
        return t2;
    case 2:
        return t3;
    case 3:
        return t2 != 0 ? (uint8_t)(t1 + 10 > 127 ? 127 : t1 + 10) : 0;
    case 4:
        return t2 > 10 ? (uint8_t)(t1 - 10) : (t2 >= 1 ? 1 : 0);
    case 5:
        return ticks == KEYBOARD_NOTE_OFF_TICKS ? 0 : 40;
    case 6:
        return ticks == KEYBOARD_NOTE_OFF_TICKS ? 0 : 127;
    default: /* 7 = custom curve (difference F3); out-of-range indices too */
        if (k->custom_curve == NULL) {
            return t1; /* D-M6-3: no valid stored or uploaded curve: as curve 1 */
        }
        if (ticks == KEYBOARD_NOTE_OFF_TICKS) {
            return 0;
        }
        return k->custom_curve[t] & 0x7F;
    }
}

void keyboard_init(keyboard_state *k, const keyboard_settings *s)
{
    memset(k, 0, sizeof *k); /* note[] = 0, as stock: an unpaired note-off sends note 0 */
    k->set = *s;
}

int keyboard_event(keyboard_state *k, uint8_t key, uint8_t ticks, uint8_t out[4])
{
    if (key >= KEYBOARD_KEYS) {
        key = KEYBOARD_KEYS - 1;
    }
    if (ticks < KEYBOARD_NOTE_OFF_TICKS) {
        /* Full-width arithmetic (stock: 8-bit, which wraps; difference F17). */
        const int note = key + k->set.octave * 12 + k->set.transpose - k->adj_sub - 0x3F + k->adj_add - 0x14;
        k->note[key] = (note < 0 || note > 0x7F) ? KEYBOARD_NOTE_SILENT : (uint8_t)note;
    }
    if (k->note[key] == KEYBOARD_NOTE_SILENT) {
        return 0; /* the key's last note-on was outside MIDI's range */
    }
    out[0] = (uint8_t)((k->set.port << 4) | 9);
    out[1] = k->set.status;
    out[2] = k->note[key];
    out[3] = keyboard_velocity(k, ticks);
    return 1;
}

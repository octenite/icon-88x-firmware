#ifndef CORE_ANALOG_H
#define CORE_ANALOG_H

#include <stdint.h>

#include "buttons.h"
#include "display.h"
#include "panel.h"

/* The analog controls and the sustain pedal, as stock 1.06 (M4). Read
 * 2026-12-21 from the decompile and the disassembly and compared with stock
 * in the emulator (tools/oracle/analog_diff.py, which runs stock's own
 * handlers on a register-level ADC model, tools/oracle/adc_model.py).
 *
 * Readings (stock FUN_08013D0C(index), here analog_read_fn): 10 conversions
 * of one input, the first and last dropped, the middle 8 averaged and the
 * 12-bit mean cut to 8 bits (analog_reduce). Index 0 = pitch wheel (PA2,
 * ADC3 channel 2), 1 = mod wheel (PA3, ADC3 ch 3), 2 = touch fader (PA0,
 * ADC1 ch 0), 3 = expression pedal (PA1, ADC3 ch 1).
 *
 * Each reading is scaled by a double division in stock (FUN_08015F46 int to
 * double, FUN_08015C3C divide, FUN_08015EEC to unsigned, truncating). For
 * the 256 possible readings these equal the integer forms used here, checked
 * on stock's own routines for every reading and divisor (analog_diff.py):
 *   pitch / 1.5 = r * 2 / 3 (0-170), mod / 1.9 = r * 10 / 19 (0-134),
 *   fader / 1.6 = r * 5 / 8 (0-159), expression / 1.896 = r * 125 / 237 (0-134).
 * The index then picks a value from stock's table (stock_*_table).
 *
 * The handlers, called by the main loop as stock's FUN_080127E4: the wheels
 * twice per pass, the sustain pedal, the expression pedal and the fader once.
 *
 * analog_wheels (FUN_08015938): pitch, then mod.
 *  - Pitch: the reading (0x200003C4); 0 is ignored. It sends when it is more
 *    than 3 above the reading sent before last (0x200003C5) and more than 1
 *    above the last sent (0x200003C6), or the same downwards; then the two
 *    move on. Packet: rec[0], rec[1], v, v (v = the pitch table at the
 *    reading / 1.5: the 14-bit bend has LSB = MSB, centre 64/64 = 8256).
 *    Stock also clears the fader index (0x200003C0) here.
 *  - Fix F22 (STOCK-DIFFERENCES): stock's history starts at its .data
 *    values (0x40, 0x80), not at a position of the wheel, so at power-on the
 *    first push of the pitch wheel upward is not sent until the reading falls
 *    below 61 (bend 90 of 127 at once), and the mod wheel's first move is
 *    held back the same way. Here each wheel's first valid reading after
 *    power-on (pitch not 0, mod above 1) sets both history bytes to it and
 *    sends that position once (the packet stock's own test sends at power-on
 *    whenever the rest reading is more than 3 from 0x40 / 0x80: in practice
 *    always for the pitch wheel, whose dead zone is at readings 99-161, and
 *    for a mod wheel resting at either end), so the DAW still learns both
 *    positions at power-on, and every move after it follows stock's rule.
 *  - Mod: the reading (0x200003C7); readings 0 and 1 are ignored. It sends
 *    on the same test (0x200003C8 before last, 0x200003C9 last): rec[5],
 *    rec[6], rec[7], the mod table at the reading / 1.9. A move of more than
 *    5 from the last that fails the test only moves the history on.
 * analog_expression (FUN_0800A780): the reading (0x200003DE); 0 and 1 are
 *    ignored. It sends when it is more than 1 above the last (0x200003E0)
 *    and the last more than 1 above the one before (0x200003DF), or more than
 *    1 below both; a move of more than 1 that fails the test only replaces
 *    the last. Packet: rec[0] | rec[5] << 4, rec[1], rec[2], the expression
 *    table at the reading / 1.896.
 * analog_sustain (FUN_080132F8): the pedal is button row 2 bit 0x20 (core/
 *    panel). Pressed: rec[0] | rec[5] << 4, rec[1], rec[2], rec[4];
 *    released: the same with rec[3].
 * analog_fader (FUN_080135E4): one reading for the threshold, a second for
 *    the value when the first is above 1 (above 5 in mode 6). The index
 *    (0x200003C0) is the second reading / 1.6, the value v the fader table
 *    at it. The pick-up value p is the last value sent for the channel
 *    (0x20001EA6[channel - 1], channel 0x20000240: 1-8, 9 in the master view).
 *  - Modes other than 6: sends when p + 1 < v < p + 20, or v + 1 < p <
 *    v + 20: table[0x64], table[0x65] + channel - 1, table[0x66] (0x7F when
 *    v is 127), v. Then p = v.
 *  - Mode 6 (HUI): a reading above 5 is a touch: if the release timer
 *    (0x200003CC) is 0, the touch records hui[0x78], [0x79], [0x7A], [0x7B]
 *    and hui[0x78], [0x79], [0x7C], [0x7D]; the timer is set to 500. Sends
 *    when p < v < p + 40 or v < p < v + 40: hui[0x7E], [0x7F], [0x80], v and
 *    hui[0x7E], [0x7F], [0x82], v; p = v. When the timer is 1 (it counts
 *    down in the 200 us tick, stock IRQ25_Handler, stopping at 1: so 100 ms
 *    after the last touch) it is set to 0 and the release is sent:
 *    hui[0x90], [0x91], [0x92], [0x93] and hui[0x90], [0x91], [0x94],
 *    hui[0x95] & 0x0F.
 *  - Before each value send, the fader bar (FUN_08013AA0): r7 and r8 by v
 *    (r8 bits 5-6 kept), copied to r7/r8_normal (0x20000243/44) or, in the
 *    master view (0x20000248 != 0), r7/r8_master (0x20000245/46).
 *  - Stock reads the fader when (r4 % 3) == 0, r4 being the main loop's
 *    register, which starts at 0 and is never incremented (the main loop
 *    only decrements it above 5; the fader's own update of r4 is lost when
 *    it returns): so the fader is read every pass (FINDINGS corrected).
 *
 * Every field is stock RAM, named after its address; the initial values are
 * stock's .data (.bss for the pick-up values), checked by analog_diff.py. */
typedef struct {
    uint8_t fader_index;    /* 0x200003C0  fader reading / 1.6 */
    uint8_t pitch;          /* 0x200003C4  pitch reading */
    uint8_t pitch_before;   /* 0x200003C5  reading sent before the last */
    uint8_t pitch_last;     /* 0x200003C6  last reading sent */
    uint8_t mod;            /* 0x200003C7 */
    uint8_t mod_before;     /* 0x200003C8 */
    uint8_t mod_last;       /* 0x200003C9 */
    uint16_t fader_release; /* 0x200003CC  mode 6 release timer, 200 us ticks */
    uint8_t expr;           /* 0x200003DE */
    uint8_t expr_before;    /* 0x200003DF */
    uint8_t expr_last;      /* 0x200003E0 */
    uint8_t pickup[16];     /* 0x20001EA6  last fader value sent, per channel */
    /* Fix F22 (not stock RAM): 0 until the wheel's first valid reading after
     * power-on (analog_init); see analog_wheels. */
    uint8_t pitch_seeded;
    uint8_t mod_seeded;
} analog_ctx;

/* Stock FUN_08013D0C(index), as the driver implements it. */
typedef uint8_t (*analog_read_fn)(uint8_t index);
typedef void (*analog_send_fn)(const uint8_t packet[4]);

#define ANALOG_PITCH 0u
#define ANALOG_MOD 1u
#define ANALOG_FADER 2u
#define ANALOG_EXPRESSION 3u
#define ANALOG_CONVERSIONS 10u

/* Stock's power-on values (.data): pitch history 0x40, mod history 0x80,
 * everything else 0; the wheels not yet seeded (F22). */
void analog_init(analog_ctx *a);

/* Stock FUN_08013D0C's arithmetic: s[1..8] averaged, (mean & 0xFFF) >> 4. */
uint8_t analog_reduce(const uint16_t s[ANALOG_CONVERSIONS]);

/* n timer ticks (200 us) passed: the release timer counts down to 1, as
 * stock's IRQ25_Handler does once per tick. */
void analog_ticks(analog_ctx *a, uint32_t n);

/* rec: the wheel records (stock 0x200003CE, 10 bytes). */
void analog_wheels(analog_ctx *a, const uint8_t rec[10], analog_read_fn read, analog_send_fn send);

/* rec: the expression record (stock 0x200003D8, 6 bytes). */
void analog_expression(analog_ctx *a, const uint8_t rec[6], analog_read_fn read, analog_send_fn send);

/* rec: the sustain record (stock 0x20000391, 6 bytes); p: this pass's scan. */
void analog_sustain(const uint8_t rec[6], const panel_buttons *p, analog_send_fn send);

/* b: mode, channel, master_view and the r7/r8 shadows; table: the active
 * table (0x20000253); hui: 0x200002DA (mode 6); d: r7, r8. */
void analog_fader(analog_ctx *a, buttons_ctx *b, const uint8_t *table, const uint8_t *hui, display_state *d,
                  analog_read_fn read, analog_send_fn send);

#endif

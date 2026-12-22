#ifndef CORE_ENCODER_H
#define CORE_ENCODER_H

#include <stdint.h>

#include "display.h"
#include "panel.h"

/* The encoder's step, as stock 1.06's FUN_08008E7C after its scan
 * (FUN_08009C58 = panel_encoder_update). Read 2026-12-21 from the
 * decompile and compared with stock in the emulator (encoder_diff.py).
 *
 * A step: "up" when A fell, B is latched and B did not fall in this scan
 * (fall_a && latch_b && !fall_b); "down" when B fell, A is latched and A
 * did not fall (fall_b && latch_a && !fall_a). With no edge and no latch,
 * the step timer restarts (last = now). Each step takes the 400 us count
 * since the last step, dt = (uint8)(now - last) capped at 30, the size
 * stock_encoder_accel[dt] (11 when fast down to 1 when slow), and restarts
 * the timer.
 *
 * What a step does, by mode (0x2000023D) and state:
 *  - PROGRAM mode on (program_mode): the program number (0-127) moves by
 *    the size (up clamps at 127; down below 0 gives 0), is shown, and the
 *    program change is sent: table[0x5A], table[0x5B], program, 0 (modes
 *    other than 6), or table[0x5A] | 0x0C, table[0x5B] & 0x0F | 0xC0,
 *    program, 0 (mode 6). Stock's fourth byte is an uninitialised stack
 *    byte there (a USB-MIDI program change ignores it): the rebuild sends 0
 *    (STOCK-DIFFERENCES I14).
 *  - JOG on (not mode 6): bottom bar (glyph 12) up or top bar (10) down in
 *    all digits, the JOG display timeout (0x2000024D) = 50, and
 *    table[0x5F], [0x60], [0x61], table[0x62 up / 0x63 down] + size.
 *  - Mode 6 (HUI), not PROGRAM: hui[0x66] | 0x0B, hui[0x67] & 0x0F | 0xB0,
 *    hui[0x68], hui[0x69 up / 0x6A down] + size.
 *  - Mode 7 (User Defined), table[0x57] outside 0x10-0x17: the ring value
 *    (0x2000023C) moves by the size (up clamps at 127, down below 0 gives
 *    0) and is sent as table[0x55], [0x56], [0x57], value; the ring LEDs
 *    show value / 11.7 (r5 bits 5-7, r6).
 *  - Otherwise: table[0x55], [0x56], table[0x57] + channel - 1, table[0x58
 *    up / 0x59 down] + size, where channel is 0x20000242 when 0x20000218
 *    is 2 and the mode is 1, 2, 4 or 5 (and not mode 7), else 0x20000240.
 */
typedef struct {
    uint8_t mode;         /* 0x2000023D, 1-11 */
    uint8_t program_mode; /* 0x2000024A */
    uint8_t program;      /* 0x2000024B */
    uint8_t jog;          /* 0x2000024C */
    uint8_t jog_timeout;  /* 0x2000024D */
    uint8_t ring;         /* 0x2000023C */
    uint8_t bank_state;   /* 0x20000218 */
    uint8_t channel;      /* 0x20000240 */
    uint8_t channel_alt;  /* 0x20000242 */
    uint16_t last;        /* 0x2000038E */
    uint8_t dt;           /* 0x20000390 */
} encoder_ctx;

typedef void (*encoder_send_fn)(const uint8_t packet[4]);

/* table: the active mode table (stock 0x20000253); hui: stock 0x200002DA
 * (read in mode 6 only). now: the 400 us count (stock 0x20000172). */
void encoder_step(encoder_ctx *c, const panel_encoder *e, uint16_t now, const uint8_t *table,
                  const uint8_t *hui, display_state *d, encoder_send_fn send);

#endif

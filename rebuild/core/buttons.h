#ifndef CORE_BUTTONS_H
#define CORE_BUTTONS_H

#include <stdint.h>

#include "display.h"
#include "panel.h"

/* The button handler, as stock 1.06's FUN_0800B64C (20 KB), and the TRANS +
 * key transpose FUN_08009DD8 that the main loop runs just before it. Read
 * 2026-12-21 from the decompile and the disassembly and compared with stock
 * in the emulator (tools/oracle/buttons_diff.py); notes in
 * research/BUTTONS-NOTES.md.
 *
 * Stock's main loop, per pass: FUN_080107B0 (core/panel: pressed 0x20000222,
 * released 0x20000226), FUN_08009DD8 (buttons_transpose), FUN_0800B64C
 * (buttons_step). The handler has three copies, chosen by the mode
 * (0x2000023D): mode 6 (HUI, records of 6 bytes at 0x200002DA, two packets
 * per edge), mode 7 (User Defined, 0x0800F4CA) and every other mode (the
 * common copy, 0x0800B662). Each copy looks at the pressed edges, then at the
 * released edges, button by button in a fixed order; later blocks see what
 * earlier blocks of the same pass changed. Several things run with no edge:
 * the JOG display timeout (0x2000024D), the FLIP timer (0x2000024F) and the
 * Bank timer (0x20000249) count down every pass (not in mode 6).
 *
 * Kept as stock, odd as they are (BUTTONS-NOTES "stock oddities"): the common
 * copy's PLAY release sends table[0x2C] (REC's release value), not [0x27];
 * its REWIND release in mode 11 clears r0 bit 0x10 though the press set
 * 0x80; mode 6's MASTER release (view on) sends hui[0x7E..0x81] then
 * hui[0x84,0x85,0x88,0x89 & 0x0F].
 *
 * Callees that block are not run here: they are reported, in order among
 * the packets, through the action callback:
 *   BUTTONS_ACTION_DELAY    stock FUN_080066B2(arg): a busy wait of arg
 *                           x 227 loop passes (arg 200 between the Bank
 *                           packets and SELECT of Channel < / > at the edge);
 *   BUTTONS_ACTION_CHANNEL_MENU  stock FUN_08012E5C: PROGRAM pressed a
 *                           second time; stock loops in it (scanning the
 *                           buttons itself) while 0x2000023B is 2, then this
 *                           pass continues with the other buttons.
 *
 * Every field is one byte of stock RAM, named after its address. Several
 * are shared with other cores (one copy each in the main loop): mode,
 * program_mode, program, jog, jog_timeout, bank_state, channel, channel_alt
 * (encoder_ctx); octave, transpose (keyboard_settings 0x200001AB/AC),
 * adj_sub, adj_add (keyboard_state). */
typedef struct {
    uint8_t octave;         /* 0x200001AB  keybed settings byte 1 */
    uint8_t transpose;      /* 0x200001AC  keybed settings byte 2 */
    uint8_t bank_state;     /* 0x20000218  PAN state 1/2 */
    uint8_t adj_add;        /* 0x20000219  added to every note (TRANS + key) */
    uint8_t program_press;  /* 0x2000023B  PROGRAM presses, 1 or 2 */
    uint8_t mode;           /* 0x2000023D  1-11 */
    uint8_t trans;          /* 0x2000023E  TRANS toggle */
    uint8_t track;          /* 0x2000023F  Channel < / > counter shown, 1-8 */
    uint8_t channel;        /* 0x20000240  1-8, 9 in the master view */
    uint8_t channel_saved;  /* 0x20000241  channel while in the master view */
    uint8_t channel_alt;    /* 0x20000242  PAN state 2 channel (modes 1, 2, 4, 5) */
    uint8_t r7_normal;      /* 0x20000243  r7 out of the master view */
    uint8_t r8_normal;      /* 0x20000244  r8 out of the master view */
    uint8_t r7_master;      /* 0x20000245  r7 in the master view */
    uint8_t r8_master;      /* 0x20000246  r8 in the master view */
    uint8_t bank;           /* 0x20000247  Bank < / > counter, 1-16 */
    uint8_t master_view;    /* 0x20000248  modes 6, 7: master view (toggled with ~) */
    uint8_t bank_timer;     /* 0x20000249  counts down; 20 after Bank < / > */
    uint8_t program_mode;   /* 0x2000024A */
    uint8_t program;        /* 0x2000024B */
    uint8_t jog;            /* 0x2000024C */
    uint8_t jog_timeout;    /* 0x2000024D */
    uint8_t flip;           /* 0x2000024E  FLIP toggle */
    uint8_t flip_timer;     /* 0x2000024F  200 after FLIP, counts down */
    uint8_t master_held;    /* 0x20000250  common copy: MASTER held */
    uint8_t master_used;    /* 0x20000251  common copy: Channel used while MASTER held */
    uint8_t master_pending; /* 0x20000252  common copy: master view 0/1 to apply on release */
    uint8_t adj_sub;        /* 0x2000037C  subtracted from every note (octave below 0) */
} buttons_ctx;

typedef enum {
    BUTTONS_ACTION_DELAY = 1,        /* stock FUN_080066B2(arg) */
    BUTTONS_ACTION_CHANNEL_MENU = 2, /* stock FUN_08012E5C() */
} buttons_action;

typedef void (*buttons_send_fn)(const uint8_t packet[4]);
typedef void (*buttons_action_fn)(buttons_action a, uint16_t arg);

/* Stock FUN_08009DD8: TRANS pressed this pass while a key's first contact
 * is armed (armed: 11 bytes, stock 0x20001171, core/keybed's armed[]) sets
 * adj_add from the first armed key found and clears TRANS's pressed bit
 * (row 1 bit 0x40), so the handler does not toggle TRANS. */
void buttons_transpose(buttons_ctx *c, panel_buttons *b, const uint8_t armed[11]);

/* Stock FUN_0800B64C. table: the active mode table (stock 0x20000253, 0x87
 * bytes); hui: stock 0x200002DA (0xA2 bytes, read in mode 6). */
void buttons_step(buttons_ctx *c, const panel_buttons *b, const uint8_t *table, const uint8_t *hui,
                  display_state *d, buttons_send_fn send, buttons_action_fn action);

#endif

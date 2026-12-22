/*
 * Keybed contact logic (FIRMWARE-PLAN 5.2 core/keybed; M2-LOG "Stock keybed
 * path"). Pure C: the scan itself (pins, timing) is drivers/keybed_hw.c.
 *
 * Mirrors stock 1.06 (STOCK-DIFFERENCES K20 and M2-LOG), with fix K19:
 *  - FUN_0801195C's tail: prev = cur before the scan; after it,
 *    closed = (prev ^ cur) & prev (1 -> 0), opened = (prev ^ cur) & cur.
 *  - FUN_080109F8, for each group g = 0..10 (byte 2g = first contact,
 *    2g+1 = second contact; bit n = return line PCn; key = 8g + n), bits
 *    visited from bit 7 down to bit 0:
 *      1. first-contact openings: note-off if sounding; disarm;
 *      2. first-contact closings: if not armed, latch the tick and arm;
 *      3. second-contact closings (NOT gated on armed, K20 as stock):
 *         the tick is read once; if armed and not sounding (the slot holds
 *         the latch) elapsed = tick - latch modulo 2^16 (fix K19, F19:
 *         stock took the absolute difference with two reads, so a wrap or
 *         an interrupt between the reads gave 254); otherwise stock's
 *         |tick - slot|. Clamped to 254, stored back into the slot;
 *         note-on if not sounding.
 *    Second-contact openings are ignored. Stock has no debounce (K21).
 *
 * Release debounce (K21 option, research/DEBOUNCE-DESIGN.md DB1-DB2; off by
 * default): with a time T > 0 set, a contact that reads closed counts as
 * closed at once, but one that reads open counts as open only after it has
 * read open, without closing again, for at least T. keybed_events filters
 * the last scan that way before acting, so note-off and disarm both wait and
 * a shorter bounce does nothing. With T = 0 (keybed_init's value) nothing of
 * this runs and the logic is stock's, byte for byte.
 */
#ifndef CORE_KEYBED_H
#define CORE_KEYBED_H

#include <stdint.h>

#define KEYBED_LINES 22
#define KEYBED_GROUPS 11
#define KEYBED_NOTE_OFF 0xFF

typedef struct {
    uint8_t cur[KEYBED_LINES];     /* last scan, bit = 0: contact closed (stock 0x2000017E) */
    uint8_t prev[KEYBED_LINES];    /* scan before (0x20000194) */
    uint8_t closed[KEYBED_LINES];  /* 1 -> 0 edges (0x20001145) */
    uint8_t opened[KEYBED_LINES];  /* 0 -> 1 edges (0x2000115B) */
    uint8_t armed[KEYBED_GROUPS];  /* first contact latched (0x20001171) */
    uint8_t sounding[KEYBED_GROUPS]; /* note-on sent (0x2000117C) */
    uint16_t slot[KEYBED_GROUPS * 8]; /* latched tick, then elapsed; index 8g + (7 - n) as stock (0x20001188) */
    /* Release debounce (not in stock; the fields above keep stock's order). */
    uint16_t debounce_ticks;             /* T in velocity ticks; 0 = off (stock) */
    uint8_t pending[KEYBED_LINES];       /* bit set: read open, not yet counted open */
    uint16_t open_since[KEYBED_LINES * 8]; /* tick of the first open read, per line and bit */
} keybed_state;

/* Release debounce limits (DB2): the setting is in ms, 0 = off. */
#define KEYBED_DEBOUNCE_MAX_MS 30u

/* Sets T from ms (0..KEYBED_DEBOUNCE_MAX_MS, larger values are clamped);
 * T is rounded up to whole 800 us ticks. Clears any pending opening. */
void keybed_set_debounce_ms(keybed_state *s, uint8_t ms);

/* Called for each key event: ticks = elapsed ticks 0..254 for note-on, or
 * KEYBED_NOTE_OFF. Same contract as stock's FUN_080130D8(key, ticks). */
typedef void (*keybed_emit_fn)(uint8_t key, uint8_t ticks);

/* All contacts open, nothing armed or sounding (stock .data/.bss). */
void keybed_init(keybed_state *s);

/* Before a scan: prev = cur (stock copies at the start of FUN_0801195C). */
void keybed_begin_scan(keybed_state *s);

/* After a scan has filled cur: compute the edges. */
void keybed_end_scan(keybed_state *s);

/* Process the edges of the last scan (stock FUN_080109F8). */
void keybed_events(keybed_state *s, const volatile uint16_t *tick, keybed_emit_fn emit);

#endif

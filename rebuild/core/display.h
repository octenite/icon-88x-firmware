#ifndef CORE_DISPLAY_H
#define CORE_DISPLAY_H

#include <stdint.h>

/* The LED and display registers r0-r8 (FINDINGS "LED and display map"):
 * stock keeps them at 0x200001AF[0..4] (r0-r4) and 0x200001B5[0..3]
 * (r5-r8) and refreshes the CH423S from them. r2, r3, r4 are the three
 * digits, left to right; r5 bits 5-7 and r6 the encoder ring.
 *
 * The digit writers, as stock (font stock_font_digits, 0x08016460: 0-9,
 * then 10 top bar, 11 '-', 12 bottom bar, 13 blank, 14 three bars, 15 off):
 *   display_number   FUN_08011F48: n (0-999) as three digits.
 *   display_number_logged FUN_08011EF0: the same, after moving the last
 *                    value logged to the previous slot (stock 0x200001BC ->
 *                    0x200001BB) and logging n.
 *   display_symbol   FUN_08011F8C: glyph g in all three digits.
 *   display_dashed   FUN_08011FAC: '-', glyph g, '-'.
 *   display_two      FUN_08011FCC: n (0-99) in the two left digits, then '-'.
 */
#define DISPLAY_REGS 9u

typedef struct {
    uint8_t r[DISPLAY_REGS];
    uint8_t logged, logged_prev;
} display_state;

void display_number(display_state *d, int n);
void display_number_logged(display_state *d, int n);
void display_symbol(display_state *d, uint8_t g);
void display_dashed(display_state *d, uint8_t g);
void display_two(display_state *d, int n);

#endif

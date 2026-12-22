#ifndef BOARD_CLOCK_H
#define BOARD_CLOCK_H

/* 8 MHz crystal, PLL = HEXT/2 x 48 = 192 MHz, AHB 192, APB1/APB2 96 MHz,
 * USB 48 MHz = PLL / 4 (FINDINGS "Clocks"). Call after SystemInit. */
void clock_init(void);

#endif

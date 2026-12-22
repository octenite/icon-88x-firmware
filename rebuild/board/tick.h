#ifndef BOARD_TICK_H
#define BOARD_TICK_H

#include <stdint.h>

/* Timer 1 update interrupt at 5 kHz (200 us), as stock (FIRMWARE-PLAN 3.6):
 * period 20 counts, prescaler (APB2 x 2) / 100000 - 1. */
void tick_init(void);

uint32_t tick_count(void); /* 200 us units */
/* The velocity tick: +1 every 4th update (800 us), u16, as stock 0x20000170. */
const volatile uint16_t *tick_velocity(void);
uint32_t tick_ms(void);
void tick_delay_ms(uint32_t ms);

#endif

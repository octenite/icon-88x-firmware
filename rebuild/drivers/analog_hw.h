#ifndef DRIVERS_ANALOG_HW_H
#define DRIVERS_ANALOG_HW_H

#include <stdint.h>

/* The analog inputs, as stock 1.06 (M4; FINDINGS "Analog controls"; set-up
 * FUN_08006410 = FUN_0800B3E4, FUN_08006320, FUN_08006398; one conversion
 * FUN_0800B254 / FUN_0800B288; a reading FUN_08013D0C).
 *
 * analog_hw_init: GPIOA clock, PA0-PA3 analog inputs (CFGLR nibbles 0; PA4-
 * PA7 kept); then ADC1 and ADC3 in turn: the clock (APB2EN bits 9, 15), the
 * ADC clock divider PCLK2 / 6 (CFG ADCDIV = 2: 16 MHz), ADC1's combine mode
 * independent, sequence mode off, single conversion, right-aligned, the
 * ordinary sequence length 1 (ADC1) or 3 (ADC3: stock's value; unused, as
 * sequence mode is off), the software trigger (OCTESEL 7, OCTEN), the ADC on,
 * then the calibration reset and the calibration, each waited for. The
 * register values equal stock's (tools/oracle/panel_hw_diff.py check 7).
 *
 * analog_hw_read(index, idle): stock FUN_08013D0C: ten single software-
 * triggered conversions of the input (index 0 = PA2 ADC3 channel 2, 1 = PA3
 * ADC3 ch 3, 2 = PA0 ADC1 ch 0, 3 = PA1 ADC3 ch 1), each with sample time 7
 * (239.5 ADC clocks: 252 clocks with the conversion, 15.75 us at 16 MHz),
 * then analog_reduce (core/analog). idle() runs while a conversion is in
 * progress (the USB service; stock serves USB from its interrupt). About
 * 160 us per reading.
 *
 * The wait overlaps the keybed scan (STOCK-DIFFERENCES I17): before a keybed
 * scan the main loop plans the readings the next handlers will ask for, in
 * stock's order (analog_hw_plan); analog_hw_poll, run in the scan's settle
 * waits, collects a finished conversion and starts the next one (never two
 * at once, the same channels, sample time and ten-conversion reduction);
 * analog_hw_read then returns the planned reading, finishing it first if
 * the scan did not. A reading the plan did not foresee is converted on the
 * spot as before; a planned one the handler does not ask for is dropped
 * (the next plan starts no conversion for it). cond_above[i] (0 = always)
 * plans entry i only if entry i - 1 reads at least that: the fader's value
 * reading, taken only when its threshold reading is above the handler's
 * threshold (1, or 5 in mode 6), as stock's handler asks. */
#define ANALOG_HW_PLAN_MAX 4u
void analog_hw_init(void);
uint8_t analog_hw_read(uint8_t index, void (*idle)(void));
void analog_hw_plan(const uint8_t *index, const uint8_t *cond_above, unsigned n);
void analog_hw_poll(void);
void analog_hw_finish(void);

#endif

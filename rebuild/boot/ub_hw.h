/*
 * The unified bootloader's hardware: clock, pins, the Channel < + Channel >
 * scan, the panel, and the hand-off (UNIFIED-BOOTLOADER-DESIGN.md sections
 * 3 and 4). Device only.
 */
#ifndef BOOT_UB_HW_H
#define BOOT_UB_HW_H

#include <stdbool.h>
#include <stdint.h>

/* Crystal, PLL 192 MHz, buses as stock; the crystal-ready wait is bounded
 * (about 50 ms). False if the crystal did not start: the internal 8 MHz
 * clock is kept. Leaves the USB divider and the USB/GPIOA clocks at their
 * reset values (the vendor's hand-off state). */
bool ub_clock_init(void);

/* IOMUX remap (SWD kept), GPIOB/C/D configured and driven as the vendor
 * left them at its hand-off (UB-L1 reference): keybed lines PB5-PB7 low,
 * the 74HC138 address lines, the return lines with pull-ups, the CH423S
 * bus. Done before the button scan (SAFETY 15e). */
void ub_pins_reference(void);

/* Channel < + Channel > held on 4 scans out of 4 (row 1: PB3 high, PB4 low,
 * PA15 low; bits 0x10 and 0x04 of PC0-PC7, low = pressed). Leaves the pins
 * as ub_pins_reference set them (GPIOA's clock goes off at the hand-off). */
bool ub_buttons_update(void);

/* CH423S: set-up and all outputs cleared (as the vendor before its jump). */
void ub_panel_init(void);
/* The three digits; segments in the board's wiring (FINDINGS: A bit 4,
 * B 6, C 1, D 2, E 3, F 5, G 0). */
void ub_panel_digits(uint8_t d0, uint8_t d1, uint8_t d2);
void ub_panel_update_mode(void);              /* "P U -" */
void ub_panel_number(uint32_t n);             /* 0..999 */
void ub_panel_error(uint8_t code);            /* "E r <code>" */

/* Leaves every peripheral the bootloader used as the vendor left it at its
 * hand-off, then jumps to the image at `base` (MSP and reset vector from
 * its vector table). */
void ub_handoff_jump(uint32_t base) __attribute__((noreturn));

#endif

#ifndef DRIVERS_PANEL_HW_H
#define DRIVERS_PANEL_HW_H

#include <stdint.h>

#include "panel.h"

/* The panel's button rows and encoder, as stock 1.06 (FINDINGS "Button
 * scan"; FUN_080107B0, FUN_08009C58). The '138 address is PB3 (A), PB4 (B),
 * PA15 (C), set up by keybed_hw_init (stock FUN_080066F4) and high between
 * reads, so no row is active during keybed scans (all high selects Y7,
 * which has nothing on it).
 *
 * panel_hw_scan_buttons: rows 0-3 (PB3/PB4 = 00, 10, 01, 11, PA15 low),
 * each: select, wait the settle time (as the keybed lines, stock's 6,000
 * counts), read PC7..PC0 (pressed = 0), all three lines high again. Then
 * the state update (core/panel).
 * panel_hw_scan_encoder: PB3 = PB4 = 0, PA15 = 1 (Y4), settle, read PC0
 * (A) and PC1 (B), all high again, then the encoder update.
 *
 * Every keybed drive line is high during these reads (keybed_hw releases
 * each line after its read, and F18 sets PB5-PB7 high at start-up), so a
 * held piano key cannot read as a button (tools/oracle/panel_diff.py).
 * idle() runs during the settle waits (the USB service). */
void panel_hw_scan_buttons(panel_buttons *s, void (*idle)(void));
void panel_hw_scan_encoder(panel_encoder *e, void (*idle)(void));

#endif

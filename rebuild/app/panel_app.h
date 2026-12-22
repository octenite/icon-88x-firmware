#ifndef APP_PANEL_APP_H
#define APP_PANEL_APP_H

#include <stdbool.h>
#include <stdint.h>

#include "keybed.h"
#include "keyboard.h"

/* The panel as stock 1.06 runs it (M3-PLAN): owns the button, encoder and
 * display state, the active mode tables (RAM copies, as stock's 0x20000253
 * and 0x200002DA: the channel menu changes record 18's status), and the
 * state of the panel's menus. The one copy of every shared value lives in
 * buttons_ctx; the encoder gets it before its step and gives back what it
 * changed, and the keyboard gets octave, transpose and the two note offsets
 * after the buttons.
 *
 * panel_app_init: stock's power-on panel state, the three start-up button
 * scans, then stock's start-up (FUN_080127E4) as states: the settings record
 * read from flash (read-only) and the factory check (FUN_0800A90C; the
 * factory settings in RAM only, T8), the JOG mode menu (FUN_08012D54; the
 * mode changes in RAM only), the greeting-speed menu (PROGRAM held,
 * FUN_0800A61C), the greeting scroll (FUN_08011DB8), the LED test
 * (FUN_08012A58, never ends), then the install (FUN_0801200C: mode, keybed
 * settings into *kb, pedal and wheel records, the mode's table) and '---'.
 * panel_app_step(phase): the work of one of the three keybed scans of a pass
 * (0 encoder, 1 buttons, 2 CH423S), as stock's main loop spreads it.
 * panel_app_menu: true while a start-up state or a panel menu runs as a
 * main-loop state (stock runs each as a loop of its own, with no keybed
 * scan: the keys are silent meanwhile, as in stock); the main loop then
 * calls panel_app_menu_step instead of the keybed scans, and keeps the USB
 * service, the update requests and the trial confirmation going. Stock's
 * loop-pass counts (the menu timeouts, the PROGRAM blink) are counted in
 * time (panel_app.c, STOCK-DIFFERENCES I16). */
void panel_app_init(keyboard_state *kb, void (*idle)(void));
void panel_app_step(unsigned phase, const keybed_state *kbed);
/* Before the keybed scan of `phase`: plans the analog readings its handlers
 * will ask for (drivers/analog_hw: converted during the scan's settle waits). */
void panel_app_plan(unsigned phase);
bool panel_app_menu(void);
void panel_app_menu_step(void);

#endif

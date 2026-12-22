#ifndef DRIVERS_KEYBED_HW_H
#define DRIVERS_KEYBED_HW_H

#include "keybed.h"

/* Keybed pins and scan, as stock 1.06 (M2-LOG "Stock keybed path"):
 *  - keybed_hw_init: stock FUN_080066F4's pin part (PB3, PB4, PA15: the
 *    button '138 select, output push-pull, set high, so no button row is
 *    active during keybed scans) and FUN_08006784 (PC0-PC7 inputs with
 *    pull-ups; the 22 drive lines push-pull outputs set high, except PB5,
 *    PB6 and PB7, which stock leaves untouched until the first scan:
 *    STOCK-DIFFERENCES K18). The IOMUX remap is NOT written: the bootloader
 *    already set stock's value (live 0x40010004 = 0x02000000, SWD kept),
 *    and the debug pins PA13/PA14 are never touched.
 *  - keybed_hw_scan: stock FUN_0801195C. prev = cur; then for each of the
 *    22 lines in stock's order: drive it low, wait the settle time, read
 *    PC0-PC7 into cur[byte], release it high; then the edges. During each
 *    settle wait, idle() (if not NULL) is called repeatedly: the main loop
 *    passes the USB service, so USB is serviced 22 times per scan instead of
 *    once per ~4 ms scan (USB 2.0 9.2.6.3: a new address within 2 ms; I11).
 *    idle() must not touch the keybed pins. */
void keybed_hw_init(void);
void keybed_hw_scan(keybed_state *s, void (*idle)(void));

/* One settle wait (KEYBED_SETTLE_US), running idle() meanwhile; also used by
 * the panel scan (drivers/panel_hw), whose rows stock waits the same 6,000
 * counts for. */
void keybed_hw_settle(void (*idle)(void));

/* Settle time per line, after driving it low and before reading PC0-PC7.
 * Stock counts 6,000 down in a 4-instruction loop: about 175 us at
 * 192 MHz, consistent with the measured 12.21 ms main-loop pass (M2-LOG).
 * Timed with the DWT cycle counter so the compiler cannot change it. */
#define KEYBED_SETTLE_US 175u

#endif

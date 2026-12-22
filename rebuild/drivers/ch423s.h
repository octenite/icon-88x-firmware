#ifndef DRIVERS_CH423S_H
#define DRIVERS_CH423S_H

#include <stdint.h>

/* The panel's LED and display driver, a CH423S on PB8 (SCL) / PB9 (SDA),
 * open drain, bit-banged (FINDINGS "LED and display driver"; stock
 * FUN_080065BC, FUN_08006424/6494/6460/6554/6578, FUN_08006510).
 *
 * A frame: start, command byte, data byte (each byte MSB first with a ninth
 * clock, SDA released; the chip's acknowledge is not read), stop. Register
 * n (0-15) is written with command 0x60 + 2n. Stock keeps a shadow of every
 * register written (0x20001034[16]).
 *
 * ch423s_init: stock's order: PB8/PB9 set high, then output open drain
 * (the CFGHR nibble stock and the live dump give them, 5); then registers
 * 0-15 cleared, the system command 48 17 (16 dynamic commons, open drain,
 * as stock), registers 0-15 cleared again. Stock waits 10 ms after this
 * (FUN_0800A558(10)) before its keybed pin set-up, and 10 ms after that;
 * the caller keeps that order (main.c).
 *
 * Bit timing: the bootloader's (boot/ub_hw.c), proven on the unit (UB-L6);
 * stock has no delay (FUN_08008C7C returns at once), so stock's frames are
 * shorter. */
void ch423s_init(void);
void ch423s_write(uint8_t reg, uint8_t value);

/* Brings registers 0..n-1 to regs[]: writes every register whose shadow
 * differs, then rewrites one more register in turn (so each is rewritten
 * at least every n calls even if unchanged, as stock's constant refresh
 * would repair a register the chip lost). Called once per main-loop pass:
 * stock rewrites all nine six times per pass with no bit delay; at the
 * bootloader's bit timing that would cost about 0.8 ms per pass
 * (STOCK-DIFFERENCES I13). */
void ch423s_sync(const uint8_t *regs, uint8_t n);

#endif

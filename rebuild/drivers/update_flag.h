/*
 * Enter the vendor bootloader's update mode (the stock contract,
 * FIRMWARE-PLAN 3.3; SAFETY 19b as relaxed by the user on 2026-12-16, and 20).
 *
 * update_flag_write_and_reset() is the ONLY code in the image that can
 * unlock the flash controller, except in ub_app (ub_firmware.bin, from
 * 1.0.7.2), which also holds the settings writer for sector 121
 * (drivers/settings_store.h; SAFETY 19b as changed on 2026-12-20). It:
 *   1. disables interrupts;
 *   2. unlocks bank 1 (never the user system data);
 *   3. erases the one 2 KB page at 0x0803E800 (the update flag page; nothing
 *      else lives there, the settings are at 0x0803F000);
 *   4. programs the halfword 0x0002 at 0x0803E800 if the erase left it blank;
 *   5. relocks the controller;
 *   6. waits about 2 ms, as stock does, and requests a system reset.
 * It takes no arguments: the page and the value are constants inside it.
 *
 * Why every outcome is safe: the bootloader starts the application only if
 * the flag reads exactly 0x0001; any other value is update mode. Power lost
 * at any point, or a failed erase or program, leaves either 0x0001 untouched
 * (nothing happened yet: the old application starts again, intact, because
 * nothing else is written) or some other value (update mode, from which a
 * new upload recovers). A half-done erase only sets bits of 0x0001, so it
 * cannot produce 0x0001 unless it changed nothing. Checked with power cuts
 * in tools/oracle/update_gate.py.
 *
 * It lives in its own section, .flag_writer, which the linker script places
 * at exactly 0x08006200 and pads to 256 bytes. flash_guard.py allows the
 * unlock keys, flash-controller addresses and the flag address only inside
 * that window, and the window's bytes must equal the reviewed ones pinned in
 * flash_guard.py (FLAG_WRITER_SHA256), so any change to this code fails the
 * build until it is reviewed again.
 */
#ifndef DRIVERS_UPDATE_FLAG_H
#define DRIVERS_UPDATE_FLAG_H

#define UPDATE_FLAG_ADDR 0x0803E800u
#define UPDATE_FLAG_ENTER 0x0002u

void update_flag_write_and_reset(void) __attribute__((noreturn));

#endif

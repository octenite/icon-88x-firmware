/*
 * The rebuild's own settings record (research/DEBOUNCE-DESIGN.md DB4-DB6,
 * accepted by the user on 2026-12-20; SAFETY 19b as changed that day).
 *
 * One 2 KB sector, 0x0803C800-0x0803CFFF (sector 121), that stock, the
 * vendor bootloader, the unified bootloader, the slots and the journal never
 * touch. It holds 512 records of two halfwords: the record r, then ~r.
 * Records are appended; when the sector is full it is erased once and the
 * next record goes first. Today one setting lives there: the release
 * debounce, r = 0xD000 | ms.
 *
 * settings_store_write() and settings_store_read() are the ONLY code in the
 * image that names the sector, and settings_store_write() is the only code
 * apart from the flag writer that can unlock flash. Both live in their own
 * section, .settings_writer, which the linker script places at exactly
 * 0x08006300 and pads to 512 bytes; flash_guard.py exempts the window only
 * if its bytes equal a reviewed version pinned there (SETTINGS_WRITER_SHA256),
 * so any change fails the build until it is reviewed again.
 *
 * settings_store_write(r):
 *   1. masks interrupts (PRIMASK saved and restored);
 *   2. unlocks bank 1 (never the user system data); returns -1 if it stays
 *      locked;
 *   3. takes the first record slot whose two halfwords are both blank; if
 *      there is none, erases the sector (SECERS on 0x0803C800 only) and takes
 *      slot 0;
 *   4. programs r, then ~r, and reads both back;
 *   5. if that failed and the sector was not erased in this call, erases it
 *      and tries once more in slot 0;
 *   6. relocks and returns 0 if the record reads back, else -1.
 * It takes the record value only; the sector is a constant inside it.
 *
 * Why every outcome is safe: nothing else is in the sector. A power cut
 * leaves either the previous last record valid (cut while programming: the
 * new record fails its complement check and is skipped) or no valid record
 * (cut during the erase), which reads as "no setting": debounce off, stock.
 *
 * settings_store_read(tag): the low byte of the last valid record whose high
 * byte is tag (r >> 8 == tag and the next halfword == ~r), or -1 if none.
 * Reading stops at the first blank slot.
 */
#ifndef DRIVERS_SETTINGS_STORE_H
#define DRIVERS_SETTINGS_STORE_H

#include <stdint.h>

#define SETTINGS_SECTOR_ADDR 0x0803C800u
#define SETTINGS_SECTOR_SIZE 0x800u
#define SETTINGS_RECORDS (SETTINGS_SECTOR_SIZE / 4u)
#define SETTINGS_TAG_DEBOUNCE 0xD0u

int settings_store_write(uint16_t record);
int settings_store_read(uint8_t tag);

#endif

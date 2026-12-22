/*
 * The stock-settings writer: stock 1.06's own settings pages, written in
 * stock's layout so that iMap and a downgrade to 1.06 read them (M6-PLAN
 * D-M6-1, D-M6-2; SAFETY 19b as changed by the user on 2026-12-21).
 *
 * The four pages, by number (the only way to name them):
 *   STOCK_PAGE_CURVE   0x0803D000  the custom velocity curve, 256 bytes
 *   STOCK_PAGE_A       0x0803D800  the tables of modes 1-6, 800 bytes
 *   STOCK_PAGE_B       0x0803E000  the tables of modes 7-11, 0x2A8 bytes
 *   STOCK_PAGE_RECORD  0x0803F000  the settings record, 0x23 bytes (+1 pad)
 * Each lies alone in its 2 KB sector (122, 123, 124, 126). Never the update
 * flag's sector 125 (0x0803E800), sector 127, sector 121 (the debounce
 * record), the slots, the journal or the bootloader: no other address is in
 * the code.
 *
 * stock_settings_write(page, image) is, with the flag writer and the
 * debounce writer, the only code in ub_app that can unlock flash. It:
 *   1. refuses any page number but the four (returns -2 at once, before the
 *      unlock: nothing is touched);
 *   2. masks interrupts (PRIMASK saved and restored);
 *   3. unlocks bank 1 (never the user system data); returns -1 if it stays
 *      locked;
 *   4. erases the page's sector (SECERS on the page's base only);
 *   5. programs the page's fixed length from image, a halfword at a time,
 *      ascending; for the record, the halfword holding the marker 0x55
 *      (bytes 0x20-0x21) last, so a record whose marker reads 0x55 was
 *      programmed whole;
 *   6. reads every programmed halfword back; on a mismatch it erases and
 *      programs once more;
 *   7. relocks on every path after the unlock; returns 0 if the page reads
 *      back equal to image, else -1.
 * image must hold the page's fixed length: 0x100, 0x320, 0x2A8, 0x24 bytes.
 *
 * stock_settings_page(page) returns the page's address for reading (NULL
 * for any other number). In ub_app it is the only code that names the
 * pages: flash_guard.py refuses those addresses anywhere else in an image
 * whose stock-settings window is pinned. Images without the writer read the
 * pages through app/stock_pages_ro.c (no unlock key there: they cannot
 * write).
 *
 * Both live in their own section, .stock_settings_writer, which the ub_app
 * linker script places at exactly 0x08006500 and pads to 0x300 bytes;
 * flash_guard.py exempts the window only if its bytes equal a reviewed
 * version pinned there (STOCK_WRITER_SHA256).
 *
 * Why the outcomes are acceptable (D-M6-2, stock's layout, no shadow copy):
 * a power cut leaves the page being written old, erased or partly
 * programmed; every other page is untouched. The reader checks what it
 * uses: the record's marker (stock's check: no marker -> factory reset), the
 * mode-7 table and the custom curve (core/settings: invalid -> the factory
 * table / curve 1). Pages A and the fixed modes of B are never used by the
 * rebuild (F2: ROM tables); they matter only after a downgrade, where stock
 * has the same exposure.
 */
#ifndef DRIVERS_STOCK_SETTINGS_STORE_H
#define DRIVERS_STOCK_SETTINGS_STORE_H

#include <stdint.h>

#define STOCK_PAGE_CURVE 0u
#define STOCK_PAGE_A 1u
#define STOCK_PAGE_B 2u
#define STOCK_PAGE_RECORD 3u
#define STOCK_PAGES 4u

/* Bytes written per page (each even; the bytes stock reads are within). */
#define STOCK_PAGE_CURVE_LEN 0x100u
#define STOCK_PAGE_A_LEN 0x320u
#define STOCK_PAGE_B_LEN 0x2A8u
#define STOCK_PAGE_RECORD_LEN 0x24u

int stock_settings_write(unsigned page, const uint8_t *image);
const uint8_t *stock_settings_page(unsigned page);

#endif

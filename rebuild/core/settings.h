#ifndef CORE_SETTINGS_H
#define CORE_SETTINGS_H

#include <stdbool.h>
#include <stdint.h>

/* The stored settings as stock 1.06 loads them at power-on (M3 stage 5), and
 * from M6 the page images its saves write and the checks before use (pure
 * logic: the writes are app/panel_app.c's, through
 * drivers/stock_settings_store.c in ub_app).
 *
 * Stock's layout (FINDINGS "This unit's stored maps", the backup):
 *   0x0803F000  the settings record, 0x23 bytes read (FUN_0800AF72 copies
 *               bytes): 0-4 keybed (status, octave, transpose, curve, port),
 *               5-10 sustain pedal record, 11-16 expression pedal record,
 *               17-26 wheel records (pitch, mod), 0x21 the marker 0x55,
 *               0x22 the mode. Bytes 27-32 are not read at start-up.
 *   0x0803D800  page A, 800 bytes: the tables of modes 1-6 back to back
 *               (125, 125, 125, 125, 135, 162 bytes; 797 used).
 *   0x0803E000  page B, 0x2A8 bytes: modes 7-11 (125, 135 x 4; 665 used).
 *
 * settings_factory_wanted: stock FUN_0800A90C's test: the marker is not
 * 0x55, or REWIND + FF + LOOP (held row 0 bits 0x10, 0x20, 0x40) are held.
 * Stock then writes the factory record and all eleven factory tables to
 * flash and reads them back; the rebuild (M6, T8 built) writes the same
 * (ub_app) and uses them from RAM for the session: settings_factory_record
 * builds the record stock writes, and a source with factory = true reads the
 * tables from ROM.
 *
 * settings_install: stock FUN_0801200C (and FUN_080123FC, the same without
 * setting the mode): the mode from record byte 0x22, the record's keybed, pedal and wheel bytes, and the mode's
 * table copied over the active table (modes 1-5, 7-11: 125 or 135 bytes of
 * 0x87, the rest kept) or over the HUI table (mode 6: 162 bytes; the active
 * table kept). Any other mode copies no table. */

#define SETTINGS_RECORD_SIZE 0x23u
#define SETTINGS_MARKER_AT 0x21u
#define SETTINGS_MODE_AT 0x22u
#define SETTINGS_MARKER 0x55u
#define SETTINGS_PAGE_A_SIZE 800u
#define SETTINGS_PAGE_B_SIZE 0x2A8u
#define SETTINGS_ACTIVE_SIZE 0x87u
#define SETTINGS_HUI_SIZE 0xA2u
/* M6 (the saves): the bytes of each page anyone reads (the rest of a page
 * image is 0xFF), the record image (0x23 bytes and one pad byte, 0xFF), the
 * mode-7 table and the custom curve. */
#define SETTINGS_PAGE_A_USED 797u
#define SETTINGS_PAGE_B_USED 665u
#define SETTINGS_RECORD_IMAGE 0x24u
#define SETTINGS_MODE7_SIZE 125u
#define SETTINGS_CURVE_SIZE 256u

typedef struct {
    const uint8_t *record; /* SETTINGS_RECORD_SIZE bytes */
    const uint8_t *page_a; /* SETTINGS_PAGE_A_SIZE bytes; unused when factory */
    const uint8_t *page_b; /* SETTINGS_PAGE_B_SIZE bytes; unused when factory */
    bool factory;          /* the tables are stock's factory tables (ROM) */
    const uint8_t *mode7;  /* with factory: a kept User Defined table (F26), or NULL */
} settings_source;

typedef struct {
    uint8_t keybed[5];
    uint8_t sustain[6];
    uint8_t expression[6];
    uint8_t wheels[10];
} settings_records;

bool settings_factory_wanted(const uint8_t *record, const uint8_t held[4]);
void settings_factory_record(uint8_t rec[SETTINGS_RECORD_SIZE]);

/* The factory reset and its cause (the user's decisions 2026-12-21, M6
 * follow-up):
 *  SETTINGS_RESET_BUTTONS  REWIND + FF + LOOP held at power-on: stock's
 *                          reset, every table to factory;
 *  SETTINGS_RESET_INVALID  the record is not valid (settings_record_valid):
 *                          the automatic reset, which keeps a usable stored
 *                          User Defined table (F26).
 * The buttons win when both hold.
 * settings_record_valid (F27): stock's marker 0x55, and also mode 0-11,
 * curve index 0-7, transpose 0-20 and octave 4-12 or 0. 4-12 and 0-20 are
 * what stock's panel can set (FUN_0800B64C, core/buttons: octave 4..12,
 * transpose 0..0x14); octave 0 (and transpose 0, curve 0) is what stock's
 * own JOG menu saves (F16: bytes 0-26 zero), so a record stock saved always
 * passes; iMap's stream sends octave 4-12, transpose 0-20, curve 0-7
 * (FINDINGS "The settings stream"). */
typedef enum {
    SETTINGS_KEEP = 0,
    SETTINGS_RESET_BUTTONS = 1,
    SETTINGS_RESET_INVALID = 2,
} settings_reset;
#define SETTINGS_OCTAVE_MIN 4u
#define SETTINGS_OCTAVE_MAX 12u
#define SETTINGS_TRANSPOSE_MAX 20u
#define SETTINGS_CURVE_MAX 7u
#define SETTINGS_MODE_MAX 11u
bool settings_record_valid(const uint8_t *record);
settings_reset settings_reset_wanted(const uint8_t *record, const uint8_t held[4]);

/* The table stock copies for `mode` (NULL for any other mode), its length,
 * and whether it goes to the HUI table (mode 6). */
const uint8_t *settings_table(const settings_source *s, uint8_t mode, uint8_t *len, bool *hui);

/* Returns the mode (record byte 0x22), which stock also sets from the record. */
uint8_t settings_install(const settings_source *s, settings_records *out, uint8_t active[SETTINGS_ACTIVE_SIZE],
                         uint8_t hui[SETTINGS_HUI_SIZE]);
/* The same with the mode given: stock FUN_080123FC (iMap's mode select:
 * the stored record's keybed, pedal and wheel bytes, and the selected mode's
 * table; the record's own mode byte is not used). */
void settings_install_mode(const settings_source *s, uint8_t mode, settings_records *out,
                           uint8_t active[SETTINGS_ACTIVE_SIZE], uint8_t hui[SETTINGS_HUI_SIZE]);

/* D-M6-2 (the user's decision 2026-12-21): the checks before use, which
 * stock does not make (STOCK-DIFFERENCES F25).
 * settings_mode7_valid: the 25 records of a stored User Defined table are
 *   usable: no header or status byte erased (0xFF), and the two data bytes
 *   and the flag of every record 0-127 (as every byte iMap and the factory
 *   table put there). An erased or partly erased page fails it, and so does
 *   a page whose programming stopped inside the table. settings_table()
 *   falls back to the factory table when it fails.
 * settings_curve_valid: D-M6-3: all 256 values 0-127 (else curve 7 sends
 *   as curve 1; core/keyboard). */
bool settings_mode7_valid(const uint8_t *table);
bool settings_curve_valid(const uint8_t *curve);

/* The page images the saves write (drivers/stock_settings_store.h lengths):
 * settings_record_image: the record's 0x23 bytes, then 0xFF;
 * settings_page_a_factory: the factory tables of modes 1-6 (797 bytes),
 *   then 0xFF (FUN_0800A90C's page A);
 * settings_page_b_image: the given mode-7 table, then the factory tables of
 *   modes 8-11 (F1: stock's mode-7 save writes RAM over Reaper's first 125
 *   bytes; FIRMWARE-PLAN 6 and 7 row 1), then 0xFF; with mode7 = the factory
 *   table it is FUN_0800A90C's page B. */
void settings_record_image(const uint8_t rec[SETTINGS_RECORD_SIZE], uint8_t out[SETTINGS_RECORD_IMAGE]);
void settings_page_a_factory(uint8_t out[SETTINGS_PAGE_A_SIZE]);
void settings_page_b_image(const uint8_t mode7[SETTINGS_MODE7_SIZE], uint8_t out[SETTINGS_PAGE_B_SIZE]);

#endif

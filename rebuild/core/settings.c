#include "settings.h"

#include <stddef.h>
#include <string.h>

#include "stock_tables.h"

bool settings_factory_wanted(const uint8_t *record, const uint8_t held[4])
{
    return settings_reset_wanted(record, held) != SETTINGS_KEEP;
}

bool settings_record_valid(const uint8_t *r)
{
    const uint8_t octave = r[1], transpose = r[2], curve = r[3];
    return r[SETTINGS_MARKER_AT] == SETTINGS_MARKER && r[SETTINGS_MODE_AT] <= SETTINGS_MODE_MAX
           && curve <= SETTINGS_CURVE_MAX && transpose <= SETTINGS_TRANSPOSE_MAX
           && (octave == 0u || (octave >= SETTINGS_OCTAVE_MIN && octave <= SETTINGS_OCTAVE_MAX));
}

settings_reset settings_reset_wanted(const uint8_t *record, const uint8_t held[4])
{
    if ((held[0] & 0x70u) == 0x70u) {
        return SETTINGS_RESET_BUTTONS;
    }
    return settings_record_valid(record) ? SETTINGS_KEEP : SETTINGS_RESET_INVALID;
}

void settings_factory_record(uint8_t rec[SETTINGS_RECORD_SIZE])
{
    /* Stock FUN_0800A90C fills its buffer 0x200012B3 in this order; bytes
     * 27-32 are never filled (zero RAM) and never read back at start-up. */
    memset(rec, 0, SETTINGS_RECORD_SIZE);
    memcpy(rec, stock_keybed_defaults, 5);
    memcpy(rec + 5, stock_sustain_record, 6);
    memcpy(rec + 11, stock_expression_record, 6);
    memcpy(rec + 17, stock_wheel_records, 10);
    rec[SETTINGS_MARKER_AT] = SETTINGS_MARKER;
    rec[SETTINGS_MODE_AT] = stock_default_mode[0];
}

typedef struct {
    uint8_t page; /* 0 = A (0x0803D800), 1 = B (0x0803E000) */
    uint16_t offset;
    uint8_t len;
} table_place;

/* FUN_0801200C's offsets and lengths, modes 1-11. */
static const table_place places[11] = {
    {0, 0x000, 125}, {0, 0x07D, 125}, {0, 0x0FA, 125}, {0, 0x177, 125}, {0, 0x1F4, 135}, {0, 0x27B, 162},
    {1, 0x000, 125}, {1, 0x07D, 135}, {1, 0x104, 135}, {1, 0x18B, 135}, {1, 0x212, 135},
};

static const uint8_t *const factory_tables[11] = {
    stock_mode1_table, stock_mode2_table, stock_mode3_table, stock_mode4_table, stock_mode5_table, stock_mode6_table,
    stock_mode7_table, stock_mode8_table, stock_mode9_table, stock_mode10_table, stock_mode11_table,
};

const uint8_t *settings_table(const settings_source *s, uint8_t mode, uint8_t *len, bool *hui)
{
    if (mode < 1u || mode > 11u) {
        return NULL;
    }
    const table_place *p = &places[mode - 1u];
    *len = p->len;
    *hui = mode == 6u;
    /* F2 (the user's decision, 2026-12-21): the fixed DAW modes (all but
     * mode 7, User Defined, which iMap edits) use the factory tables in the
     * image, not the copies in flash (stock loads them from flash, so a
     * damaged copy, such as this unit's mode 8, stays broken). */
    if (s->factory && mode == 7u && s->mode7 != NULL) {
        return s->mode7; /* F26: the User Defined table the automatic reset kept */
    }
    if (s->factory || mode != 7u) {
        return factory_tables[mode - 1u];
    }
    /* D-M6-2 (F25): a stored User Defined table that is not usable (erased,
     * or a save cut short) gives way to the factory table. */
    const uint8_t *t = s->page_b + p->offset;
    return settings_mode7_valid(t) ? t : factory_tables[6];
}

bool settings_mode7_valid(const uint8_t *table)
{
    for (unsigned r = 0; r < SETTINGS_MODE7_SIZE; r += 5u) {
        const uint8_t *x = table + r;
        if (x[0] == 0xFFu || x[1] == 0xFFu || (x[2] | x[3] | x[4]) & 0x80u) {
            return false;
        }
    }
    return true;
}

bool settings_curve_valid(const uint8_t *curve)
{
    uint8_t any = 0;
    for (unsigned i = 0; i < SETTINGS_CURVE_SIZE; i++) {
        any |= curve[i];
    }
    return !(any & 0x80u);
}

void settings_record_image(const uint8_t rec[SETTINGS_RECORD_SIZE], uint8_t out[SETTINGS_RECORD_IMAGE])
{
    memcpy(out, rec, SETTINGS_RECORD_SIZE);
    memset(out + SETTINGS_RECORD_SIZE, 0xFF, SETTINGS_RECORD_IMAGE - SETTINGS_RECORD_SIZE);
}

void settings_page_a_factory(uint8_t out[SETTINGS_PAGE_A_SIZE])
{
    memset(out, 0xFF, SETTINGS_PAGE_A_SIZE);
    for (unsigned m = 0; m < 6u; m++) {
        memcpy(out + places[m].offset, factory_tables[m], places[m].len);
    }
}

void settings_page_b_image(const uint8_t mode7[SETTINGS_MODE7_SIZE], uint8_t out[SETTINGS_PAGE_B_SIZE])
{
    memset(out, 0xFF, SETTINGS_PAGE_B_SIZE);
    memcpy(out, mode7, SETTINGS_MODE7_SIZE);
    for (unsigned m = 7; m < 11u; m++) {
        memcpy(out + places[m].offset, factory_tables[m], places[m].len);
    }
}

uint8_t settings_install(const settings_source *s, settings_records *out, uint8_t active[SETTINGS_ACTIVE_SIZE],
                         uint8_t hui[SETTINGS_HUI_SIZE])
{
    const uint8_t mode = s->record[SETTINGS_MODE_AT];
    settings_install_mode(s, mode, out, active, hui);
    return mode;
}

void settings_install_mode(const settings_source *s, uint8_t mode, settings_records *out,
                           uint8_t active[SETTINGS_ACTIVE_SIZE], uint8_t hui[SETTINGS_HUI_SIZE])
{
    memcpy(out->keybed, s->record, 5);
    memcpy(out->sustain, s->record + 5, 6);
    memcpy(out->expression, s->record + 11, 6);
    memcpy(out->wheels, s->record + 17, 10);
    uint8_t len;
    bool to_hui;
    const uint8_t *t = settings_table(s, mode, &len, &to_hui);
    if (t != NULL) {
        memcpy(to_hui ? hui : active, t, len);
    }
}

/* core/settings: stock's start-up settings load (FUN_0800A90C's check,
 * FUN_0801200C's install), read-only. The whole-loop comparison with stock
 * is tools/oracle/startup_diff.py; these are the properties a reader can
 * check by hand. */
#include <string.h>

#include "check.h"
#include "settings.h"
#include "stock_tables.h"

int main(void)
{
    static uint8_t page_a[SETTINGS_PAGE_A_SIZE], page_b[SETTINGS_PAGE_B_SIZE];
    for (unsigned i = 0; i < sizeof page_a; i++) {
        page_a[i] = (uint8_t)(i * 7u + 1u);
    }
    for (unsigned i = 0; i < sizeof page_b; i++) {
        page_b[i] = (uint8_t)(i * 13u + 5u);
    }
    uint8_t rec[SETTINGS_RECORD_SIZE];
    for (unsigned i = 0; i < sizeof rec; i++) {
        rec[i] = (uint8_t)(0xA0u + i);
    }
    rec[SETTINGS_MARKER_AT] = 0x55;
    rec[1] = 8; /* octave, transpose, curve, mode in range (F27) */
    rec[2] = 8;
    rec[3] = 0;
    rec[SETTINGS_MODE_AT] = 2;
    const uint8_t idle[4] = {0, 0, 0, 0};
    uint8_t held[4] = {0x70, 0, 0, 0};

    /* The factory check: marker missing, or REWIND + FF + LOOP all held. */
    CHECK(!settings_factory_wanted(rec, idle));
    CHECK(settings_factory_wanted(rec, held));
    held[0] = 0x30;
    CHECK(!settings_factory_wanted(rec, held));
    rec[SETTINGS_MARKER_AT] = 0xFF;
    CHECK(settings_factory_wanted(rec, idle));
    rec[SETTINGS_MARKER_AT] = 0x55;

    /* Install, mode 4: record bytes 0-26 (keybed bytes 0-4 included, which
     * stock copies too), and 125 bytes from page A + 0x177 over the active
     * table, whose last 10 bytes stay. */
    uint8_t active[SETTINGS_ACTIVE_SIZE], hui[SETTINGS_HUI_SIZE];
    memset(active, 0x11, sizeof active);
    memset(hui, 0x22, sizeof hui);
    settings_source src = {rec, page_a, page_b, false, NULL};
    settings_records out;
    rec[SETTINGS_MODE_AT] = 4;
    CHECK_EQ_INT(settings_install(&src, &out, active, hui), 4);
    CHECK(memcmp(out.keybed, rec, 5) == 0);
    CHECK(memcmp(out.sustain, rec + 5, 6) == 0);
    CHECK(memcmp(out.expression, rec + 11, 6) == 0);
    CHECK(memcmp(out.wheels, rec + 17, 10) == 0);
    /* F2: modes other than 7 take the factory table from the image. */
    CHECK(memcmp(active, stock_mode4_table, 125) == 0);
    CHECK_EQ_INT(active[125], 0x11);
    CHECK_EQ_INT(active[0x86], 0x11);
    CHECK_EQ_INT(hui[0], 0x22);

    /* Mode 6: page A + 0x27B over the HUI table (162), active untouched. */
    memset(active, 0x11, sizeof active);
    rec[SETTINGS_MODE_AT] = 6;
    CHECK_EQ_INT(settings_install(&src, &out, active, hui), 6);
    CHECK(memcmp(hui, stock_mode6_table, 162) == 0);
    CHECK_EQ_INT(active[0], 0x11);

    /* Mode 11: page B + 0x212, 135 bytes (the whole table). Mode 0 and 12:
     * no table. */
    rec[SETTINGS_MODE_AT] = 11;
    (void)settings_install(&src, &out, active, hui);
    CHECK(memcmp(active, stock_mode11_table, 135) == 0); /* all 0x87 bytes */
    /* Mode 7 (User Defined): from flash, page B + 0, 125 bytes, as stock,
     * when the table is usable (F25); here its data bytes are 0-127. */
    for (unsigned i = 0; i < 125; i++) {
        page_b[i] = (uint8_t)((i % 5u) < 2u ? 0x90u + i % 7u : (i * 3u) & 0x7Fu);
    }
    memset(active, 0x11, sizeof active);
    rec[SETTINGS_MODE_AT] = 7;
    CHECK(settings_mode7_valid(page_b));
    CHECK_EQ_INT(settings_install(&src, &out, active, hui), 7);
    CHECK(memcmp(active, page_b, 125) == 0);
    CHECK_EQ_INT(active[125], 0x11);
    /* F25 (D-M6-2): an unusable stored table gives the factory one: erased,
     * a header or status byte 0xFF, a data or flag byte above 127. */
    static const unsigned bad_at[] = {0, 1, 2, 3, 4, 120, 124};
    for (unsigned k = 0; k < sizeof bad_at / sizeof bad_at[0]; k++) {
        const uint8_t keep = page_b[bad_at[k]];
        page_b[bad_at[k]] = (bad_at[k] % 5u) < 2u ? 0xFFu : 0x80u;
        CHECK(!settings_mode7_valid(page_b));
        memset(active, 0x11, sizeof active);
        (void)settings_install(&src, &out, active, hui);
        CHECK(memcmp(active, stock_mode7_table, 125) == 0);
        page_b[bad_at[k]] = keep;
    }
    CHECK(settings_mode7_valid(stock_mode7_table));
    uint8_t erased[125];
    memset(erased, 0xFF, sizeof erased);
    CHECK(!settings_mode7_valid(erased));
    /* settings_install_mode (iMap's mode select): the record's bytes, the
     * given mode's table; the record's own mode byte is not used. */
    memset(active, 0x11, sizeof active);
    settings_install_mode(&src, 9, &out, active, hui);
    CHECK(memcmp(active, stock_mode9_table, 135) == 0);
    CHECK(memcmp(out.keybed, rec, 5) == 0);

    /* D-M6-3: the curve is valid with every value 0-127. */
    uint8_t curve[256];
    for (unsigned i = 0; i < 256; i++) {
        curve[i] = (uint8_t)(127u - i / 2u);
    }
    CHECK(settings_curve_valid(curve));
    curve[255] = 0x80;
    CHECK(!settings_curve_valid(curve));
    memset(curve, 0xFF, sizeof curve);
    CHECK(!settings_curve_valid(curve));

    /* The page images (F1: page B = mode 7 + factory 8-11; 0xFF after). */
    static uint8_t img[SETTINGS_PAGE_A_SIZE];
    settings_page_b_image(page_b, img);
    CHECK(memcmp(img, page_b, 125) == 0);
    CHECK(memcmp(img + 0x7D, stock_mode8_table, 135) == 0);
    CHECK(memcmp(img + 0x212, stock_mode11_table, 135) == 0);
    CHECK_EQ_INT(img[SETTINGS_PAGE_B_USED], 0xFF);
    CHECK_EQ_INT(img[SETTINGS_PAGE_B_SIZE - 1], 0xFF);
    settings_page_a_factory(img);
    CHECK(memcmp(img, stock_mode1_table, 125) == 0);
    CHECK(memcmp(img + 0x27B, stock_mode6_table, 162) == 0);
    CHECK_EQ_INT(img[SETTINGS_PAGE_A_USED], 0xFF);
    settings_record_image(rec, img);
    CHECK(memcmp(img, rec, SETTINGS_RECORD_SIZE) == 0);
    CHECK_EQ_INT(img[SETTINGS_RECORD_SIZE], 0xFF);

    /* F27: the record's plausibility, and the reset's cause. */
    uint8_t r2[SETTINGS_RECORD_SIZE];
    settings_factory_record(r2);
    CHECK(settings_record_valid(r2));
    memset(r2, 0, 27); /* stock's JOG save (F16): octave 0, transpose 0, curve 0 */
    CHECK(settings_record_valid(r2));
    static const struct { unsigned at; uint8_t v; bool ok; } cases[] = {
        {1, 3, false}, {1, 4, true}, {1, 12, true}, {1, 13, false}, {2, 20, true}, {2, 21, false},
        {3, 7, true}, {3, 8, false}, {SETTINGS_MODE_AT, 0, true}, {SETTINGS_MODE_AT, 11, true},
        {SETTINGS_MODE_AT, 12, false}, {SETTINGS_MODE_AT, 0xFF, false}, {SETTINGS_MARKER_AT, 0x54, false},
    };
    for (unsigned k = 0; k < sizeof cases / sizeof cases[0]; k++) {
        settings_factory_record(r2);
        r2[cases[k].at] = cases[k].v;
        CHECK_EQ_INT(settings_record_valid(r2), cases[k].ok);
        CHECK_EQ_INT(settings_reset_wanted(r2, idle), cases[k].ok ? SETTINGS_KEEP : SETTINGS_RESET_INVALID);
        uint8_t h[4] = {0x70, 0, 0, 0};
        CHECK_EQ_INT(settings_reset_wanted(r2, h), SETTINGS_RESET_BUTTONS);
    }
    /* F26: a factory source with a kept User Defined table installs it for
     * mode 7, the factory tables for the rest. */
    static uint8_t kept[125];
    for (unsigned i = 0; i < 125; i++) {
        kept[i] = (uint8_t)(i & 0x7F);
    }
    settings_source ks = {rec, page_a, page_b, true, kept};
    uint8_t klen;
    bool khui;
    CHECK(settings_table(&ks, 7, &klen, &khui) == kept);
    CHECK(settings_table(&ks, 8, &klen, &khui) == stock_mode8_table);
    ks.mode7 = NULL;
    CHECK(settings_table(&ks, 7, &klen, &khui) == stock_mode7_table);
    memset(active, 0x11, sizeof active);
    rec[SETTINGS_MODE_AT] = 12;
    CHECK_EQ_INT(settings_install(&src, &out, active, hui), 12);
    rec[SETTINGS_MODE_AT] = 0;
    (void)settings_install(&src, &out, active, hui);
    CHECK_EQ_INT(active[0], 0x11);

    /* The factory record and tables (from ROM). */
    settings_factory_record(rec);
    CHECK_EQ_INT(rec[SETTINGS_MARKER_AT], 0x55);
    CHECK_EQ_INT(rec[SETTINGS_MODE_AT], stock_default_mode[0]);
    CHECK(memcmp(rec, stock_keybed_defaults, 5) == 0);
    CHECK(memcmp(rec + 17, stock_wheel_records, 10) == 0);
    src.factory = true;
    rec[SETTINGS_MODE_AT] = 8;
    (void)settings_install(&src, &out, active, hui);
    CHECK(memcmp(active, stock_mode8_table, 135) == 0);
    CHECK_DONE();
}

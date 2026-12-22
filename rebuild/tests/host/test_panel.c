/* core/panel: stock's button and encoder state logic (FUN_080107B0,
 * FUN_08009C58). The full comparison with stock is tools/oracle/panel_diff.py;
 * these are the properties a reader can check by hand. */
#include "panel.h"
#include "check.h"

static void scan(panel_buttons *s, uint8_t r0)
{
    const uint8_t rows[4] = {r0, 0xFF, 0xFF, 0xFF};
    panel_buttons_update(s, rows);
}

int main(void)
{
    panel_buttons s;
    panel_buttons_init(&s);
    /* Start-up: stock's .data starts all released, so idle scans give no
     * edge at all and held stays clear. */
    CHECK_EQ_INT(s.raw[0], 0xFF);
    CHECK_EQ_INT(s.state[0], 0xFF);
    scan(&s, 0xFF);
    CHECK_EQ_INT(s.released[0], 0);
    scan(&s, 0xFF);
    scan(&s, 0xFF);
    scan(&s, 0xFF);
    CHECK_EQ_INT(s.held[0], 0);
    scan(&s, 0xFF);
    CHECK_EQ_INT(s.pressed[0], 0);
    CHECK_EQ_INT(s.released[0], 0);

    /* PROGRAM (row 0 bit 08) pressed: the edge shows one scan late. */
    scan(&s, 0xF7);
    CHECK_EQ_INT(s.pressed[0], 0);
    scan(&s, 0xF7);
    CHECK_EQ_INT(s.pressed[0], 0x08);
    CHECK_EQ_INT(s.held[0], 0x08);
    scan(&s, 0xF7);
    CHECK_EQ_INT(s.pressed[0], 0);
    CHECK_EQ_INT(s.held[0], 0x08);
    /* Released: again one scan late. */
    scan(&s, 0xFF);
    CHECK_EQ_INT(s.released[0], 0);
    scan(&s, 0xFF);
    CHECK_EQ_INT(s.released[0], 0x08);
    CHECK_EQ_INT(s.held[0], 0);
    /* No debounce: a one-scan bounce is a full press and release. */
    scan(&s, 0xF7);
    scan(&s, 0xFF);
    CHECK_EQ_INT(s.pressed[0], 0x08);
    scan(&s, 0xFF);
    CHECK_EQ_INT(s.released[0], 0x08);

    /* JOG (row 0 bit 04) held from power-on: pressed on the second of the
     * three start-up scans, held after them (the power-on combinations). */
    panel_buttons_init(&s);
    scan(&s, 0xFB);
    CHECK_EQ_INT(s.held[0], 0);
    scan(&s, 0xFB);
    CHECK_EQ_INT(s.pressed[0], 0x04);
    scan(&s, 0xFB);
    CHECK_EQ_INT(s.held[0], 0x04);

    /* Encoder: A falls -> fall_a one scan late, latch_a set until A rises. */
    panel_encoder e;
    panel_encoder_init(&e);
    for (int i = 0; i < 3; i++) {
        panel_encoder_update(&e, 1, 1);
    }
    panel_encoder_update(&e, 0, 1);
    CHECK_EQ_INT(e.fall_a, 0);
    panel_encoder_update(&e, 0, 1);
    CHECK_EQ_INT(e.fall_a, 1);
    CHECK_EQ_INT(e.latch_a, 1);
    panel_encoder_update(&e, 1, 1);
    CHECK_EQ_INT(e.latch_a, 1);
    panel_encoder_update(&e, 1, 1);
    CHECK_EQ_INT(e.rise_a, 1);
    CHECK_EQ_INT(e.latch_a, 0);
    CHECK_DONE();
}

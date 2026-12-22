/* core/encoder and core/display: properties a reader can check by hand
 * (the full comparison with stock is tools/oracle/encoder_diff.py). */
#include <string.h>

#include "check.h"
#include "display.h"
#include "encoder.h"
#include "stock_tables.h"

static uint8_t last_packet[4];
static int packets;

static void on_send(const uint8_t p[4])
{
    memcpy(last_packet, p, 4);
    packets++;
}

/* One step, from the edge flags directly: up = A fell with B latched; down
 * = B fell with A latched. */
static void turn(panel_encoder *e, encoder_ctx *c, const uint8_t *t, display_state *d, int up, uint16_t now)
{
    memset(e, 0, sizeof *e);
    if (up) {
        e->fall_a = 1;
        e->latch_b = 1;
    } else {
        e->fall_b = 1;
        e->latch_a = 1;
    }
    encoder_step(c, e, now, t, t, d, on_send);
}
int main(void)
{
    display_state d;
    memset(&d, 0, sizeof d);
    display_number(&d, 127);
    CHECK_EQ_INT(d.r[2], stock_font_digits[1]);
    CHECK_EQ_INT(d.r[3], stock_font_digits[2]);
    CHECK_EQ_INT(d.r[4], stock_font_digits[7]);
    display_symbol(&d, 11);
    CHECK_EQ_INT(d.r[2], 0x01); /* '-' */
    CHECK_EQ_INT(d.r[4], 0x01);
    display_dashed(&d, 5);
    CHECK_EQ_INT(d.r[3], stock_font_digits[5]);
    CHECK_EQ_INT(d.r[2], 0x01);

    /* PROGRAM mode: a slow turn up moves the program by 1 and sends the
     * program change record (table 0x5A, 0x5B), shown on the display. */
    uint8_t t[0x70];
    memcpy(t, stock_mode1_table, sizeof t);
    panel_encoder e;
    encoder_ctx c;
    memset(&c, 0, sizeof c);
    c.mode = 1;
    c.program_mode = 1;
    c.program = 10;
    packets = 0;
    turn(&e, &c, t, &d, 1, 1000);
    CHECK(packets >= 1);
    CHECK_EQ_INT(last_packet[0], t[0x5A]);
    CHECK_EQ_INT(last_packet[1], t[0x5B]);
    CHECK_EQ_INT(c.program, 11);   /* dt capped at 30: size 1 */
    CHECK_EQ_INT(d.r[4], stock_font_digits[1]);
    CHECK_EQ_INT(last_packet[3], 0); /* I14: stock sends a stack byte here */

    /* JOG: bottom bar for up, the JOG display timeout 50. */
    c.program_mode = 0;
    c.jog = 1;
    turn(&e, &c, t, &d, 1, 2000);
    CHECK_EQ_INT(d.r[3], stock_font_digits[12]);
    CHECK_EQ_INT(c.jog_timeout, 50);

    /* Mode 7, absolute: ring 0 shows LED 1 only; 127 shows all 11. */
    c.jog = 0;
    c.mode = 7;
    t[0x57] = 0x20;
    c.ring = 1;
    turn(&e, &c, t, &d, 0, 3000);
    CHECK_EQ_INT(c.ring, 0);
    CHECK_EQ_INT(d.r[5] & 0xE0, 0x20);
    CHECK_EQ_INT(d.r[6], 0);
    c.ring = 126;
    turn(&e, &c, t, &d, 1, 4000);
    CHECK_EQ_INT(c.ring, 127);
    CHECK_EQ_INT(d.r[5] & 0xE0, 0xE0);
    CHECK_EQ_INT(d.r[6], 0xFF);
    CHECK_DONE();
}

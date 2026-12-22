/* core/buttons: properties a reader can check by hand (the full comparison
 * with stock is tools/oracle/buttons_diff.py). */
#include <string.h>

#include "buttons.h"
#include "check.h"
#include "stock_tables.h"

static uint8_t packets[8][4];
static int npackets;
static int delays, menus;

static void on_send(const uint8_t p[4])
{
    if (npackets < 8) {
        memcpy(packets[npackets], p, 4);
    }
    npackets++;
}

static void on_action(buttons_action a, uint16_t arg)
{
    if (a == BUTTONS_ACTION_DELAY) {
        CHECK_EQ_INT(arg, 200);
        CHECK_EQ_INT(npackets, 2); /* between the two Bank packets and SELECT */
        delays++;
    } else {
        menus++;
    }
}

static void edge(buttons_ctx *c, const uint8_t *t, const uint8_t *h, display_state *d, int row, uint8_t bit,
                 int release)
{
    panel_buttons b;
    memset(&b, 0, sizeof b);
    if (release) {
        b.released[row] = bit;
    } else {
        b.pressed[row] = bit;
    }
    npackets = delays = menus = 0;
    buttons_step(c, &b, t, h, d, on_send, on_action);
}

static void check_packet(int i, uint8_t a, uint8_t b, uint8_t c, uint8_t d)
{
    CHECK_EQ_INT(packets[i][0], a);
    CHECK_EQ_INT(packets[i][1], b);
    CHECK_EQ_INT(packets[i][2], c);
    CHECK_EQ_INT(packets[i][3], d);
}

int main(void)
{
    uint8_t t[0x87], h[0xA2];
    memset(t, 0, sizeof t);
    memcpy(t, stock_mode2_table, sizeof stock_mode2_table);
    memcpy(h, stock_mode6_table, sizeof h);
    buttons_ctx c;
    display_state d;
    memset(&c, 0, sizeof c);
    memset(&d, 0, sizeof d);
    c.mode = 2;
    c.channel = 1;
    c.track = 1;
    c.bank_state = 1;

    /* PLAY (row 1 bit 0x02), record 7: press sends bytes 0-3; the release
     * sends bytes 0-2 and REC's release byte table[0x2C], as stock does. */
    edge(&c, t, h, &d, 1, 0x02, 0);
    CHECK_EQ_INT(npackets, 1);
    check_packet(0, t[0x23], t[0x24], t[0x25], t[0x26]);
    edge(&c, t, h, &d, 1, 0x02, 1);
    CHECK_EQ_INT(npackets, 1);
    check_packet(0, t[0x23], t[0x24], t[0x25], t[0x2C]);

    /* Channel < at channel 1: wraps to 8 with Bank < 7F / 00, the 200 delay,
     * then SELECT of channel 8. */
    edge(&c, t, h, &d, 1, 0x10, 0);
    CHECK_EQ_INT(c.channel, 8);
    CHECK_EQ_INT(npackets, 3);
    CHECK_EQ_INT(delays, 1);
    check_packet(0, t[0x2D], t[0x2E], 0x2E, 0x7F);
    check_packet(1, t[0x2D], t[0x2E], 0x2E, 0x00);
    check_packet(2, t[0x2D], t[0x2E], (uint8_t)(t[0x2F] + 8), t[0x30]);
    CHECK(d.r[1] & 0x10);

    /* JOG: on, LED r0 bit 2, '---', PROGRAM mode off. */
    c.program_mode = 1;
    edge(&c, t, h, &d, 0, 0x04, 0);
    CHECK_EQ_INT(c.jog, 1);
    CHECK(d.r[0] & 0x04);
    CHECK_EQ_INT(c.program_mode, 0);
    CHECK_EQ_INT(d.r[2], stock_font_digits[11]);
    /* PROGRAM once: program mode on (JOG off); twice: the channel menu. */
    c.program = 42;
    edge(&c, t, h, &d, 0, 0x08, 0);
    CHECK_EQ_INT(c.program_mode, 1);
    CHECK_EQ_INT(c.jog, 0);
    CHECK_EQ_INT(d.r[3], stock_font_digits[4]);
    edge(&c, t, h, &d, 0, 0x08, 0);
    CHECK_EQ_INT(menus, 1);
    CHECK_EQ_INT(c.program_press, 2);

    /* TRANS + key: group 2, key bit 3 armed: +4, and TRANS's press is
     * consumed (the handler does not toggle TRANS). */
    uint8_t armed[11] = {0};
    armed[2] = 0x08;
    panel_buttons b;
    memset(&b, 0, sizeof b);
    b.pressed[1] = 0x40;
    buttons_transpose(&c, &b, armed);
    CHECK_EQ_INT(c.adj_add, 4);
    CHECK_EQ_INT(b.pressed[1], 0);
    /* Without an armed key TRANS toggles in the handler. */
    edge(&c, t, h, &d, 1, 0x40, 0);
    CHECK_EQ_INT(c.trans, 1);

    /* Mode 6 (HUI): FLIP sends the two packets of record 0x00; a release
     * masks the second packet's last byte to its low nibble. */
    c.mode = 6;
    edge(&c, t, h, &d, 3, 0x01, 0);
    CHECK_EQ_INT(npackets, 2);
    check_packet(0, h[0], h[1], h[2], h[3]);
    check_packet(1, h[0], h[1], h[4], h[5]);
    edge(&c, t, h, &d, 0, 0x10, 1); /* REWIND released */
    CHECK_EQ_INT(npackets, 2);
    check_packet(1, h[0x12], h[0x13], h[0x16], h[0x17] & 0x0F);
    CHECK_DONE();
}

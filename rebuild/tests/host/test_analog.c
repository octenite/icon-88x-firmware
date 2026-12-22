/* core/analog: properties a reader can check by hand (the full comparison
 * with stock is tools/oracle/analog_diff.py). */
#include <string.h>

#include "analog.h"
#include "check.h"
#include "stock_tables.h"

static uint8_t sent[8][4];
static int nsent;
static uint8_t readings[4][4];
static int nread[4], pos[4];

static void on_send(const uint8_t p[4])
{
    if (nsent < 8) {
        memcpy(sent[nsent], p, 4);
    }
    nsent++;
}

static uint8_t on_read(uint8_t i)
{
    return pos[i] < nread[i] ? readings[i][pos[i]++] : 0;
}

static void feed(uint8_t i, uint8_t a, uint8_t b)
{
    readings[i][0] = a;
    readings[i][1] = b;
    nread[i] = 2;
    pos[i] = 0;
}

static void clear(void)
{
    nsent = 0;
    memset(nread, 0, sizeof nread);
    memset(pos, 0, sizeof pos);
}

int main(void)
{
    analog_ctx a;
    analog_init(&a);
    CHECK_EQ_INT(a.pitch_last, 0x40);
    CHECK_EQ_INT(a.mod_last, 0x80);
    CHECK_EQ_INT(a.expr_last, 0);
    CHECK_EQ_INT(a.fader_release, 0);

    /* The first and last conversions are dropped; mean & 0xFFF, >> 4. */
    const uint16_t s[10] = {4095, 1600, 1600, 1600, 1600, 1600, 1600, 1600, 1600, 0};
    CHECK_EQ_INT(analog_reduce(s), 100);

    /* Wheels at rest from power-on (pitch 119, mod 135): one pitch bend with
     * LSB = MSB (index 79 is in the centre dead zone: 64) and one mod CC. */
    const uint8_t rec[16] = {0x0E, 0xE0, 0, 0, 0, 0x0B, 0xB0, 0x01, 0, 0, 0x0B, 0xB0, 0x0B, 0, 0x7F, 0};
    clear();
    feed(ANALOG_PITCH, 119, 0);
    feed(ANALOG_MOD, 135, 0);
    analog_wheels(&a, rec, on_read, on_send);
    CHECK_EQ_INT(nsent, 2);
    CHECK_EQ_INT(sent[0][2], 64);
    CHECK_EQ_INT(sent[0][3], 64);
    CHECK_EQ_INT(sent[1][1], 0xB0);
    CHECK_EQ_INT(sent[1][3], stock_mod_table[135 * 10 / 19]);
    /* F22: the first valid reading seeded both histories at the rest position. */
    CHECK_EQ_INT(a.pitch_before, 119);
    CHECK_EQ_INT(a.pitch_last, 119);
    CHECK_EQ_INT(a.mod_before, 135);
    /* F22: so the first push up (reading 115, more than 3 below 119) is sent;
     * stock (history 0x40) would hold it until the reading fell below 61. */
    clear();
    feed(ANALOG_PITCH, 115, 0);
    feed(ANALOG_MOD, 135, 0);
    analog_wheels(&a, rec, on_read, on_send);
    CHECK_EQ_INT(nsent, 1);
    CHECK_EQ_INT(sent[0][2], stock_pitch_table[115 * 2 / 3]);
    clear();
    feed(ANALOG_PITCH, 119, 0);
    feed(ANALOG_MOD, 135, 0);
    analog_wheels(&a, rec, on_read, on_send); /* back: more than 1 from 115 but not 3 past 119 */
    CHECK_EQ_INT(nsent, 0);
    /* The same again: no packet. A pitch reading of 0 is ignored. */
    clear();
    feed(ANALOG_PITCH, 0, 0);
    feed(ANALOG_MOD, 136, 0);
    analog_wheels(&a, rec, on_read, on_send);
    CHECK_EQ_INT(nsent, 0);
    CHECK_EQ_INT(a.pitch, 0);
    /* Mod: a move of 6 below the last that is not more than 3 below the one
     * before only moves the history on. */
    a.mod_before = 120;
    a.mod_last = 135;
    clear();
    feed(ANALOG_PITCH, 119, 0);
    feed(ANALOG_MOD, 129, 0);
    analog_wheels(&a, rec, on_read, on_send);
    CHECK_EQ_INT(nsent, 0);
    CHECK_EQ_INT(a.mod_before, 135);
    CHECK_EQ_INT(a.mod_last, 129);

    /* The empty expression input (255) sends nothing from power-on. */
    for (int i = 0; i < 3; i++) {
        clear();
        feed(ANALOG_EXPRESSION, 255, 0);
        analog_expression(&a, rec + 10, on_read, on_send);
        CHECK_EQ_INT(nsent, 0);
    }
    CHECK_EQ_INT(a.expr_last, 255);

    /* Sustain: pressed sends rec[4], released rec[3]; header rec[0] | rec[5] << 4. */
    const uint8_t sus[6] = {0x0B, 0xB0, 0x40, 0x00, 0x7F, 0xF1};
    panel_buttons p;
    memset(&p, 0, sizeof p);
    p.pressed[2] = 0x20;
    clear();
    analog_sustain(sus, &p, on_send);
    CHECK_EQ_INT(nsent, 1);
    CHECK_EQ_INT(sent[0][0], 0x1B);
    CHECK_EQ_INT(sent[0][3], 0x7F);
    p.pressed[2] = 0;
    p.released[2] = 0x20;
    clear();
    analog_sustain(sus, &p, on_send);
    CHECK_EQ_INT(sent[0][3], 0x00);

    /* Fader, mode 2, channel 3: pick-up within 20 of the last value sent. */
    buttons_ctx b;
    display_state d;
    uint8_t table[0x87], hui[0xA2];
    memset(&b, 0, sizeof b);
    memset(&d, 0, sizeof d);
    for (unsigned i = 0; i < sizeof table; i++) {
        table[i] = (uint8_t)i;
    }
    for (unsigned i = 0; i < sizeof hui; i++) {
        hui[i] = (uint8_t)(0x80u + i);
    }
    b.mode = 2;
    b.channel = 3;
    clear();
    feed(ANALOG_FADER, 1, 200); /* the first reading is the threshold: not above 1 */
    analog_fader(&a, &b, table, hui, &d, on_read, on_send);
    CHECK_EQ_INT(nsent, 0);
    CHECK_EQ_INT(pos[ANALOG_FADER], 1);
    clear();
    feed(ANALOG_FADER, 200, 40); /* the value from the second: index 25, value 9 */
    analog_fader(&a, &b, table, hui, &d, on_read, on_send);
    CHECK_EQ_INT(nsent, 1);
    CHECK_EQ_INT(sent[0][1], 0x65 + 2);
    CHECK_EQ_INT(sent[0][2], 0x66);
    CHECK_EQ_INT(sent[0][3], 9);
    CHECK_EQ_INT(a.pickup[2], 9);
    clear();
    feed(ANALOG_FADER, 255, 255); /* 127 is more than 20 above 9: not sent */
    analog_fader(&a, &b, table, hui, &d, on_read, on_send);
    CHECK_EQ_INT(nsent, 0);
    CHECK_EQ_INT(a.fader_index, 159);
    a.pickup[2] = 110;
    clear();
    feed(ANALOG_FADER, 255, 255); /* within 20: sent, third byte 0x7F at 127, the bar full */
    analog_fader(&a, &b, table, hui, &d, on_read, on_send);
    CHECK_EQ_INT(nsent, 1);
    CHECK_EQ_INT(sent[0][2], 0x7F);
    CHECK_EQ_INT(d.r[7], 0xFF);
    CHECK_EQ_INT(b.r7_normal, 0xFF);

    /* Mode 6: a touch sends the touch records and starts the 500-tick
     * release timer; it counts down to 1, then the release is sent. */
    b.mode = 6;
    a.pickup[2] = 0;
    clear();
    feed(ANALOG_FADER, 6, 40);
    analog_fader(&a, &b, table, hui, &d, on_read, on_send);
    CHECK_EQ_INT(nsent, 4);
    CHECK_EQ_INT(sent[0][2], 0x80 + 0x7A);
    CHECK_EQ_INT(sent[2][3], 9);
    CHECK_EQ_INT(a.fader_release, 500);
    analog_ticks(&a, 498);
    clear();
    feed(ANALOG_FADER, 5, 0);
    analog_fader(&a, &b, table, hui, &d, on_read, on_send);
    CHECK_EQ_INT(nsent, 0);
    analog_ticks(&a, 5000);
    CHECK_EQ_INT(a.fader_release, 1);
    clear();
    feed(ANALOG_FADER, 5, 0);
    analog_fader(&a, &b, table, hui, &d, on_read, on_send);
    CHECK_EQ_INT(nsent, 2);
    CHECK_EQ_INT(sent[1][3], (0x80 + 0x95) & 0x0F);
    CHECK_EQ_INT(a.fader_release, 0);
    CHECK_DONE();
}

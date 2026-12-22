/* core/feedback: directed cases a reader can check by hand, one per fix
 * (F5, F6, F7, F9, F23) with stock's behaviour beside it, F8 kept as stock,
 * and a few of stock's rules (the full comparison with stock is
 * tools/oracle/feedback_diff.py). */
#include <string.h>

#include "check.h"
#include "feedback.h"
#include "stock_tables.h"

static feedback_ctx f;
static buttons_ctx b;
static display_state d;
static uint8_t pickup[16], table[0x87];
static uint8_t sent[8][4];
static int nsent;
static char evs[32];

static void on_send(const uint8_t p[4])
{
    if (nsent < 8) {
        memcpy(sent[nsent], p, 4);
    }
    nsent++;
}

static void on_event(feedback_event e, uint8_t arg)
{
    (void)arg;
    const size_t n = strlen(evs);
    if (n + 1 < sizeof evs) {
        evs[n] = "?DRUSVWE"[e];
        evs[n + 1] = 0;
    }
}

static void setup(uint32_t fixes, uint8_t mode, uint8_t channel)
{
    feedback_init(&f, fixes);
    memset(&b, 0, sizeof b);
    memset(&d, 0, sizeof d);
    memset(pickup, 0, sizeof pickup);
    memcpy(table, stock_mode2_table, sizeof stock_mode2_table);
    b.mode = mode;
    b.channel = channel;
    b.channel_alt = 1;
    b.bank_state = 1;
    b.flip = 1;
    nsent = 0;
    evs[0] = 0;
}

static void pk(uint8_t hdr, uint8_t b1, uint8_t b2, uint8_t b3)
{
    const uint8_t p[4] = {hdr, b1, b2, b3};
    feedback_packet(&f, &b, &d, pickup, table, p, on_send, on_event);
}

/* A SysEx on cable 1, three bytes per packet. */
static void sysex(const uint8_t *m, size_t n)
{
    for (size_t i = 0; i < n; i += 3) {
        uint8_t g[3] = {0, 0, 0};
        for (size_t k = 0; k < 3 && i + k < n; k++) {
            g[k] = m[i + k];
        }
        pk(0x14, g[0], g[1], g[2]);
    }
}

/* Mackie LCD text: F0 00 00 66 14 12 off text F7. */
static void lcd(uint8_t off, const char *text)
{
    uint8_t m[160] = {0xF0, 0x00, 0x00, 0x66, 0x14, 0x12, off};
    const size_t n = strlen(text);
    memcpy(&m[7], text, n);
    m[7 + n] = 0xF7;
    sysex(m, n + 8);
}

static uint8_t digit(char c)
{
    return c == ' ' ? stock_font_digits[13] : stock_font_digits[c - '0'];
}

static void test_stock_rules(void)
{
    setup(0, 2, 1);
    pk(0x09, 0x90, 0x4A, 0x7F); /* READ on cable 0: nothing */
    CHECK_EQ_INT(d.r[0], 0);
    pk(0x19, 0x90, 0x4A, 0x7F); /* on cable 1: r0 0x01 */
    CHECK_EQ_INT(d.r[0], 0x01);
    pk(0x19, 0x90, 0x1A, 0x7F); /* SELECT channel 3 */
    CHECK_EQ_INT(b.channel, 3);
    CHECK_EQ_INT(d.r[2], digit('0'));
    CHECK_EQ_INT(d.r[4], digit('3'));
    pk(0x19, 0xB0, 0x32, 11); /* V-Pot ring 11, channel 3 */
    CHECK_EQ_INT(d.r[5] & 0xE0, 0xE0);
    CHECK_EQ_INT(d.r[6], 0xFF);
    /* The handshake: three CIN-B packets on cable 0, 5-unit waits between. */
    const uint8_t q[] = {0xF0, 0x00, 0x00, 0x66, 0x14, 0x00, 0xF7};
    nsent = 0;
    evs[0] = 0;
    sysex(q, sizeof q);
    CHECK_EQ_INT(nsent, 3);
    const uint8_t r1[4] = {0x0B, 0xF0, 0x00, 0x00}, r2[4] = {0x0B, 0x66, 0x14, 0x01}, r3[4] = {0x0B, 0xF7, 0, 0};
    CHECK_MEM(sent[0], r1, 4);
    CHECK_MEM(sent[1], r2, 4);
    CHECK_MEM(sent[2], r3, 4);
    CHECK(strcmp(evs, "DD") == 0);
    /* Mode 6 has no SysEx path: no reply. */
    setup(0, 6, 1);
    sysex(q, sizeof q);
    CHECK_EQ_INT(nsent, 0);
    /* The iCON machine: version request (cable 2), LED clear, save, curve. */
    setup(0, 2, 1);
    pk(0x24, 0xF0, 0x1D, 0x03);
    pk(0x24, 0x20, 0x29, 0x00);
    pk(0x27, 0x01, 0x00, 0xF7);
    CHECK(strcmp(evs, "V") == 0);
    d.r[1] = 0xFF;
    d.r[5] = 0xFF;
    pk(0x24, 0xF0, 0x1D, 0x03);
    pk(0x24, 0x20, 0x29, 0x02);
    pk(0x27, 0x01, 0x00, 0xF7);
    CHECK_EQ_INT(d.r[1], 0x3F);
    CHECK_EQ_INT(d.r[5], 0xFE);
    pk(0x24, 0xF0, 0x1D, 0x03);
    pk(0x24, 0x20, 0x29, 0x02);
    pk(0x24, 0x02, 0x08, 0x00);
    for (int i = 0; i < 85; i++) {
        pk(0x24, (uint8_t)((3 * i) & 0x7F), (uint8_t)((3 * i + 1) & 0x7F), (uint8_t)((3 * i + 2) & 0x7F));
    }
    pk(0x27, 0x55, 0xF7, 0x00);
    CHECK_EQ_INT(f.curve_done, 1);
    CHECK_EQ_INT(f.curve[254], 254 & 0x7F);
    CHECK_EQ_INT(f.curve[255], 0x55);
    CHECK_EQ_INT(f.m[FB_ICON], 0);
}

/* F5: a ring value of 0 clears the ring; stock leaves LEDs 1-3 (r5 bits
 * 5-7) and r6 as they were. */
static void test_f5(void)
{
    for (int fix = 0; fix < 2; fix++) {
        setup(fix ? FEEDBACK_F5 : 0, 2, 1);
        pk(0x19, 0xB0, 0x30, 11);
        pk(0x19, 0xB0, 0x30, 0);
        CHECK_EQ_INT(d.r[5] & 0xE0, fix ? 0 : 0xE0);
        CHECK_EQ_INT(d.r[6], fix ? 0 : 0xFF);
        /* HUI B0 10 (mode 6) */
        setup(fix ? FEEDBACK_F5 : 0, 6, 1);
        pk(0x09, 0xB0, 0x10, 5);
        pk(0x09, 0xB0, 0x10, 0x20);
        CHECK_EQ_INT(d.r[5] & 0xE0, fix ? 0 : 0xE0);
        CHECK_EQ_INT(d.r[6], fix ? 0 : 0x03);
        /* SELECT redraws a channel whose ring is 0 (r6 = 0 in both). */
        setup(fix ? FEEDBACK_F5 : 0, 2, 1);
        pk(0x19, 0xB0, 0x30, 3);
        pk(0x19, 0x90, 0x19, 0x7F); /* SELECT 2: ring[1] = 0 */
        CHECK_EQ_INT(d.r[5] & 0xE0, fix ? 0 : 0xE0);
        CHECK_EQ_INT(d.r[6], 0);
    }
}

/* F6: Logic, channel 2, "345" at the strip's start, then "12" one cell in.
 * Stock tests (ch - 1) * 7 + (offset == 0x38), non-zero for channel 2, so it
 * shows "12 " from the left; F6 sets digits 2-3: "312". */
static void test_f6(void)
{
    for (int fix = 0; fix < 2; fix++) {
        setup(fix ? FEEDBACK_F6 : 0, 3, 2);
        lcd(0x38 + 7, "345");
        CHECK_EQ_INT(d.r[2], digit('3'));
        lcd(0x38 + 8, "12");
        CHECK_EQ_INT(d.r[2], digit(fix ? '3' : '1'));
        CHECK_EQ_INT(d.r[3], digit(fix ? '1' : '2'));
        CHECK_EQ_INT(d.r[4], digit(fix ? '2' : ' '));
    }
}

/* F7: Logic, channel 1, "123", then a 60-byte message elsewhere (not shown),
 * then "9" in the third cell. Stock keeps the shown text in buffer bytes
 * 0x32-0x34, which the long message overwrote ('x'); F7 shows "129". */
static void test_f7(void)
{
    char longmsg[61];
    memset(longmsg, 'x', 52);
    longmsg[52] = 0;
    for (int fix = 0; fix < 2; fix++) {
        setup(fix ? FEEDBACK_F7 : 0, 3, 1);
        lcd(0x38, "123");
        lcd(0x00, longmsg);
        /* Not shown (offset 0); every SysEx start shows the channel: 001. */
        CHECK_EQ_INT(d.r[2], digit('0'));
        CHECK_EQ_INT(d.r[4], digit('1'));
        lcd(0x3A, "9");
        CHECK_EQ_INT(d.r[2], fix ? digit('1') : stock_feedback_rom[0xF0 + 'x']);
        CHECK_EQ_INT(d.r[3], fix ? digit('2') : stock_feedback_rom[0xF0 + 'x']);
        CHECK_EQ_INT(d.r[4], digit('9'));
    }
}

/* F9: modes 4, 9, 10, 11 test the second character for lowercase when
 * drawing the third: "Xa5" draws '5' as a lowercase glyph in stock. */
static void test_f9(void)
{
    static const uint8_t modes[4] = {4, 9, 10, 11};
    for (int k = 0; k < 4; k++) {
        for (int fix = 0; fix < 2; fix++) {
            setup(fix ? FEEDBACK_F9 : 0, modes[k], 1);
            lcd(0x38, "Xa5");
            CHECK_EQ_INT(d.r[3], stock_feedback_rom[0xD0 + 'a']);
            CHECK_EQ_INT(d.r[4], fix ? digit('5') : stock_feedback_rom[0xD0 + '5']);
        }
    }
}

/* F23: a SysEx longer than 64 bytes; stock's buffer index stops at 0x40,
 * which is the fader pick-up value of channel 1: the rest of the message,
 * F7 last, lands there. */
static void test_f23(void)
{
    char longmsg[80];
    memset(longmsg, 'y', 70);
    longmsg[70] = 0;
    for (int fix = 0; fix < 2; fix++) {
        setup(fix ? FEEDBACK_F23 : 0, 2, 1);
        pk(0x1E, 0xE0, 0x00, 0x40); /* fader channel 1 at 0x40 */
        CHECK_EQ_INT(pickup[0], 0x40);
        lcd(0x00, longmsg);
        CHECK_EQ_INT(pickup[0], fix ? 0x40 : 0xF7);
    }
}

/* F8 (the user's decision 2026-12-21, option b): stock reads past the letter
 * table: a lowercase first character in modes 4, 9, 10, 11 is drawn from
 * 0x0801648F + c - 0x3F ('a' reads the expression pedal record's first byte),
 * a symbol in the second digit too. F8: the capital's glyph, '-' as the dash,
 * other symbols blank; characters inside the table unchanged. */
static void test_f8(void)
{
    for (int fix = 0; fix < 2; fix++) {
        setup(fix ? FEEDBACK_F8 : 0, 4, 1);
        lcd(0x38, "a#C");
        CHECK_EQ_INT(d.r[2], fix ? stock_feedback_rom[0xF0 + 'A'] : stock_expression_record[0]);
        CHECK_EQ_INT(d.r[3], fix ? 0 : stock_feedback_rom[0xF0 + '#']);
        CHECK_EQ_INT(d.r[4], stock_feedback_rom[0xF0 + 'C']);
        setup(fix ? FEEDBACK_F8 : 0, 4, 1);
        lcd(0x38, "z-z");
        CHECK_EQ_INT(d.r[2], fix ? stock_feedback_rom[0xF0 + 'Z'] : stock_feedback_rom[0xF0 + 'z']);
        CHECK_EQ_INT(d.r[3], fix ? stock_font_digits[11] : stock_feedback_rom[0xF0 + '-']);
        /* Third digit: stock tests the second character ('-') for lowercase,
         * so it reads 'z' past the table (F9 aside). */
        CHECK_EQ_INT(d.r[4], fix ? stock_feedback_rom[0xF0 + 'Z'] : stock_feedback_rom[0xF0 + 'z']);
    }
    CHECK_EQ_INT(stock_feedback_rom[0xD0 + 'z'], stock_feedback_rom[0xF0 + 'Z']);
}
/* Mode 7: stock draws the encoder CC as (int)(v / 11.7) in doubles. */
static void test_mode7_ring(void)
{
    for (unsigned v = 0; v < 256; v++) {
        setup(0, 7, 1);
        table[0x57] = 0x40;
        pk(0x1B, 0xB0, 0x40, (uint8_t)v);
        const unsigned q = (unsigned)((double)v / 11.7);
        if (q == 0) {
            CHECK_EQ_INT(d.r[5], 0x20);
        } else if (q <= 10) {
            CHECK_EQ_INT(d.r[6], q < 2 ? 0 : (1u << (q - 2)) - 1);
        } else {
            CHECK_EQ_INT(d.r[5], 0);
        }
    }
}

/* M6: the mode select arms the settings stream (stock FUN_08012C18): 27
 * bytes into the record buffer, the rest into the mode-7 buffer, 9E 7F
 * ends it from byte 27 on. F4: stock's 16-bit index runs on past 152 (its
 * bytes overrun RAM, not modelled here); F4 stops at 152. */
static void select_mode(uint8_t mode)
{
    pk(0x24, 0xF0, 0x1D, 0x03);
    pk(0x24, 0x20, 0x29, 0x00);
    pk(0x27, mode, 0x7F, 0xF7);
}

static void test_stream_f4(void)
{
    for (int fix = 0; fix < 2; fix++) {
        setup(fix ? FEEDBACK_F4 : 0, 2, 1);
        select_mode(7);
        CHECK(strcmp(evs, "S") == 0);
        CHECK_EQ_INT(b.mode, 7);
        CHECK_EQ_INT(f.record[0x22], 7);
        CHECK_EQ_INT(f.stream, 1);
        pk(0x09, 0x9E, 0x7F, 0x00); /* too early: nothing */
        CHECK_EQ_INT(f.stream, 1);
        pk(0x19, 0xB0, 0x30, 3);   /* not a stream byte: consumed, no ring */
        CHECK_EQ_INT(d.r[5], 0);
        for (unsigned i = 0; i < 300; i++) {
            pk(0x09, 0x9F, (uint8_t)((i >> 4) & 0x0F), (uint8_t)(i & 0x0F));
        }
        /* No wrap either way: the record buffer keeps bytes 0-26, the
         * table bytes 27-151. */
        CHECK_EQ_INT(f.record[0], 0);
        CHECK_EQ_INT(f.record[26], 26);
        CHECK_EQ_INT(f.mode7[0], 27);
        CHECK_EQ_INT(f.mode7[124], 151);
        CHECK_EQ_INT(f.stream_index, fix ? 152 : 300);
        evs[0] = 0;
        d.r[5] = 0xFF;
        pk(0x09, 0x9E, 0x7F, 0x00);
        CHECK_EQ_INT(f.stream, 0);
        CHECK_EQ_INT(f.record_pending, 1);
        CHECK_EQ_INT(f.record[0x21], 0x55);
        CHECK(strcmp(evs, "ER") == 0);
        CHECK_EQ_INT(d.r[5], 0xF1);
    }
    /* The curve's completion is counted (the app takes it at F7). */
    setup(0, 2, 1);
    pk(0x24, 0xF0, 0x1D, 0x03);
    pk(0x24, 0x20, 0x29, 0x02);
    pk(0x24, 0x02, 0x08, 0x00);
    pk(0x27, 0x10, 0xF7, 0x00);
    CHECK_EQ_INT(f.curve_uploads, 1);
}

int main(void)
{
    test_stream_f4();
    test_stock_rules();
    test_f5();
    test_f6();
    test_f7();
    test_f9();
    test_f23();
    test_f8();
    test_mode7_ring();
    CHECK_DONE();
}

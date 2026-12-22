#include "feedback.h"

#include <string.h>

#include "stock_tables.h"

/* stock_feedback_rom is the ROM 0x08016360-0x0801654F: the two fader-bar
 * tables, the digit font, the factory text, the letter font and what
 * follows. Stock indexes the bar tables with any byte (0x08016360 + v,
 * 0x080163E0 + v) and the letter font with any character
 * (0x0801648F + c - 0x3F, or - 0x5F for 'f' and lowercase), so the rebuild
 * reads the same bytes from the same window; F8 replaces the reads past the
 * letter table. */
#define BAR_LOW(v) stock_feedback_rom[(uint8_t)(v)]
#define BAR_HIGH(v) stock_feedback_rom[0x80u + (uint8_t)(v)]
#define GLYPH(c) stock_feedback_rom[0xF0u + (uint8_t)(c)]
#define GLYPH_LC(c) stock_feedback_rom[0xD0u + (uint8_t)(c)] /* c >= 0x20 */
#define FONT(n) stock_font_digits[(n)]

typedef struct {
    feedback_ctx *f;
    buttons_ctx *b;
    display_state *d;
    uint8_t *pickup;
    const uint8_t *t;
    feedback_send_fn send;
    feedback_event_fn ev;
    uint8_t oob; /* stands in for memory stock would reach only with a channel above 9 */
} call;

/* F8 (the user's decision 2026-12-21, option b): where stock reads a glyph
 * past the letter table (0x0801648F + c - 0x3F outside '?'..'Z', or - 0x5F
 * outside '_'..'z'), the character's own form: a capital's glyph for a
 * lowercase letter (as stock's second digit draws it), a digit's, '-' and
 * '_' as the dash and the bottom bar, every other symbol blank. Where stock
 * reads inside the table, stock's glyph. */
static uint8_t f8_glyph(uint8_t ch)
{
    if (ch >= 0x3Fu && ch <= 0x5Au) {
        return GLYPH(ch);
    }
    if (ch >= 0x61u && ch <= 0x7Au) {
        return GLYPH_LC(ch);
    }
    if (ch >= 0x30u && ch <= 0x39u) {
        return FONT(ch - 0x30u);
    }
    return ch == '-' ? FONT(11) : ch == '_' ? FONT(12) : FONT(13);
}

/* Stock's glyph read at 0x0801648F + ch - 0x3F. */
static uint8_t glyph(const call *c, uint8_t ch)
{
    if ((c->f->fixes & FEEDBACK_F8) && !(ch >= 0x3Fu && ch <= 0x5Au)) {
        return f8_glyph(ch);
    }
    return GLYPH(ch);
}

/* Stock's glyph read at 0x0801648F + ch - 0x5F. */
static uint8_t glyph_lc(const call *c, uint8_t ch)
{
    if ((c->f->fixes & FEEDBACK_F8) && !(ch >= 0x5Fu && ch <= 0x7Au)) {
        return f8_glyph(ch);
    }
    return GLYPH_LC(ch);
}

void feedback_init(feedback_ctx *f, uint32_t fixes)
{
    memset(f, 0, sizeof *f);
    f->fixes = fixes;
}

/* The SysEx buffer as stock addresses it: 0x20001E66 + i. Bytes 0x40-0x4F
 * are the fader pick-up values in stock (F23: the buffer's own), -6..-1 the
 * six bytes before it (read only, by the Logic "Audio" test). */
static uint8_t *buf(call *c, int i)
{
    if (i >= 0 && i < (int)FEEDBACK_SYSEX_SIZE) {
        return &c->f->sysex[i];
    }
    if (i >= (int)FEEDBACK_SYSEX_SIZE && i < (int)FEEDBACK_SYSEX_SIZE + 16) {
        return (c->f->fixes & FEEDBACK_F23) ? &c->f->sysex_ext[i - (int)FEEDBACK_SYSEX_SIZE]
                                             : &c->pickup[i - (int)FEEDBACK_SYSEX_SIZE];
    }
    if (i >= -6 && i < 0) {
        return &c->f->pre[i + 6];
    }
    c->oob = 0;
    return &c->oob;
}

/* 0x20001EA6 + i, the pick-up value of channel i + 1 (i = -1 is the last
 * SysEx byte). */
static uint8_t pick(call *c, int i)
{
    if (i >= 0 && i < 16) {
        return c->pickup[i];
    }
    return i == -1 ? c->f->sysex[FEEDBACK_SYSEX_SIZE - 1u] : 0u;
}

/* 0x2000039B + i, the ring value of channel i + 1 (i = 8 is the collecting
 * flag, i = -1 the MUTE bits). */
static uint8_t ring_at(call *c, int i)
{
    const int k = FB_RING + i;
    return (k >= 0 && k < FB_M_SIZE) ? c->f->m[k] : 0u;
}

/* 1 << s as a byte (an ARM shift by 8 or more gives 0). */
static uint8_t bit(unsigned s)
{
    return s < 8u ? (uint8_t)(1u << s) : 0u;
}

/* A V-Pot ring value drawn (CC 30-37, HUI B0 10). */
static void ring_draw(call *c, uint8_t v)
{
    uint8_t *r = c->d->r;
    const unsigned n = v & 0x0Fu;
    if (n < 4u) {
        if (n == 1u) {
            r[5] = (uint8_t)((r[5] & 0x3Fu) | 0x20u);
            r[6] = 0;
        } else if (n == 2u) {
            r[5] = (uint8_t)((r[5] & 0x7Fu) | 0x60u);
            r[6] = 0;
        } else if (n == 3u) {
            r[5] |= 0xE0u;
            r[6] = 0;
        } else if (c->f->fixes & FEEDBACK_F5) {
            r[5] &= 0x1Fu;
            r[6] = 0;
        }
    } else {
        r[6] = (uint8_t)~(0xFEu << (n - 4u));
        r[5] |= 0xE0u;
    }
}

static void set_bit(uint8_t *x, uint8_t m, bool on)
{
    *x = on ? (uint8_t)(*x | m) : (uint8_t)(*x & ~m);
}

/* ---- the LCD text (at the F7 of a collected SysEx) ---------------------- */

static bool is_digit(uint8_t ch)
{
    return ch >= 0x30u && ch <= 0x39u;
}

static bool is_lower(uint8_t ch)
{
    return ch >= 0x61u && ch <= 0x7Au;
}

static bool mackie_lcd_header(call *c)
{
    return *buf(c, 0) == 0xF0u && *buf(c, 1) == 0 && *buf(c, 2) == 0 && *buf(c, 3) == 0x66u && *buf(c, 4) == 0x14u
           && *buf(c, 5) == 0x12u;
}

/* Digit 1 (r2), the way modes 1, 2, 4, 9, 10, 11 draw it. */
static uint8_t draw_first(call *c, uint8_t ch)
{
    if (ch == ' ') {
        return FONT(13);
    }
    if (ch == '-') {
        return FONT(11);
    }
    return is_digit(ch) ? FONT(ch - 0x30u) : glyph(c, ch);
}

/* Digit 2 (r3), all modes but Logic. */
static uint8_t draw_second(call *c, uint8_t ch)
{
    if (ch == 'C') {
        return glyph(c, ch);
    }
    if (!is_lower(ch)) {
        if (!is_digit(ch)) {
            return ch == ' ' ? FONT(13) : glyph(c, ch);
        }
        return FONT(ch - 0x30u);
    }
    return glyph_lc(c, ch);
}

/* Modes 1 and 2: characters 4-6 of the selected strip's upper-row cell. */
static void lcd_modes12(call *c)
{
    display_state *d = c->d;
    const uint8_t idx = c->f->m[FB_INDEX];
    const int u = (uint8_t)((c->b->channel - 1) * 7 + 10);
    if (*buf(c, 6) == 0x38u || *buf(c, 6) == 0x3Du) {
        *buf(c, 5) = 'P';
    }
    if (!mackie_lcd_header(c)) {
        return;
    }
    const int off = *buf(c, 6);
    if (*buf(c, 7) == 'P' && off != u - 7 && off != u - 6 && off != u - 5) {
        return;
    }
    if (off == u - 7) {
        if (idx == 10u) {
            *buf(c, u) = *buf(c, 7);
            *buf(c, u + 1) = *buf(c, 8);
            *buf(c, u + 2) = *buf(c, 9);
        } else if (idx == 9u) {
            *buf(c, u) = *buf(c, 7);
            *buf(c, u + 1) = *buf(c, 8);
        }
    } else if (off == u - 6) {
        if (idx == 9u) {
            *buf(c, u + 1) = *buf(c, 7);
            *buf(c, u + 2) = *buf(c, 8);
        } else if (idx == 8u) {
            *buf(c, u + 1) = *buf(c, 7);
        }
    } else if (off == u - 5) {
        *buf(c, u + 2) = *buf(c, 7);
    }
    d->r[2] = draw_first(c, *buf(c, u));
    d->r[3] = draw_second(c, *buf(c, u + 1));
    const uint8_t ch = *buf(c, u + 2);
    if (ch == ' ') {
        d->r[4] = FONT(13);
    } else if (ch == 'f') {
        d->r[4] = glyph_lc(c, ch);
    } else {
        d->r[4] = is_digit(ch) ? FONT(ch - 0x30u) : glyph(c, ch);
    }
}

/* Modes 4, 9, 10, 11: the first three characters of a lower-row message at
 * the selected strip. */
static void lcd_lower_row(call *c)
{
    display_state *d = c->d;
    const buttons_ctx *b = c->b;
    const uint8_t mode = b->mode;
    const uint8_t idx = c->f->m[FB_INDEX];
    const int u = 7;
    if (mode == 4u || mode == 9u || mode == 11u) {
        if (*buf(c, 7) == 'M') {
            *buf(c, 7) = 'P';
        }
        if (*buf(c, 7) == 'P') {
            *buf(c, 6) = 0x10;
        }
    }
    if (!mackie_lcd_header(c)) {
        return;
    }
    const int off = *buf(c, 6);
    if (*buf(c, 7) == 'P' && mode != 10u && off != u - 7 && off != u - 6 && off != u - 5) {
        return;
    }
    if (!(off == (b->channel - 1) * 7 + 0x38
          || (off == (b->channel_alt - 1) * 7 + 0x38 && b->bank_state == 2u && mode == 4u)
          || (off == 'P' && mode == 10u))) {
        return;
    }
    if (mode == 4u || mode == 10u) {
        if (*buf(c, 7) == '-' && *buf(c, 8) == '1' && *buf(c, 9) == '0' && *buf(c, 10) == '0') {
            *buf(c, 7) = 'O';
            *buf(c, 8) = 'f';
            *buf(c, 9) = 'f';
        }
        if (*buf(c, 8) == '.') {
            *buf(c, 8) = ' ';
            *buf(c, 9) = ' ';
        } else if (*buf(c, 9) == '.') {
            *buf(c, 9) = ' ';
        }
    }
    if (mode == 9u || mode == 11u) {
        if (mode == 9u && b->flip != 1u) {
            if (*buf(c, 7) == 'L' && *buf(c, 8) == '1' && *buf(c, 9) == '0' && *buf(c, 10) == '0') {
                *buf(c, 7) = ' ';
                *buf(c, 8) = 'L';
                *buf(c, 9) = ' ';
            } else if (*buf(c, 7) == '<') {
                *buf(c, 7) = ' ';
            }
        }
        if (*buf(c, 8) == '.') {
            *buf(c, 8) = ' ';
            *buf(c, 9) = ' ';
        } else if (*buf(c, 9) == '.') {
            *buf(c, 9) = ' ';
        }
    }
    if (off == u - 7) {
        if (idx == 10u) {
            *buf(c, u) = *buf(c, 7);
            *buf(c, u + 1) = *buf(c, 8);
            *buf(c, u + 2) = *buf(c, 9);
        } else if (idx == 9u) {
            *buf(c, u) = *buf(c, 7);
            *buf(c, u + 1) = *buf(c, 8);
        }
    } else if (off == u - 6) {
        if (idx == 9u) {
            *buf(c, u + 1) = *buf(c, 7);
            *buf(c, u + 2) = *buf(c, 8);
        } else if (idx == 8u) {
            *buf(c, u + 1) = *buf(c, 7);
        }
    } else if (off == u - 5) {
        *buf(c, u + 2) = *buf(c, 7);
    }
    d->r[2] = draw_first(c, *buf(c, u));
    if (mode == 9u || mode == 11u) {
        if (*buf(c, 7) == '-' && *buf(c, 11) == '.') {
            d->r[2] = 0x43;
            *buf(c, 8) = *buf(c, 9);
            *buf(c, 9) = *buf(c, 10);
        } else if (*buf(c, 7) == '-' && *buf(c, 8) == '1' && *buf(c, 9) == '0' && *buf(c, 10) == '0') {
            d->r[2] = 0x43;
            *buf(c, 8) = *buf(c, 9);
            *buf(c, 9) = *buf(c, 10);
        } else if (*buf(c, 7) == '-' && *buf(c, 8) == 'I' && *buf(c, 9) == 'n' && *buf(c, 10) == 'f') {
            d->r[2] = 0x43;
            *buf(c, 8) = 'n';
            *buf(c, 9) = 'f';
        } else if (*buf(c, 7) == '+') {
            d->r[2] = FONT(13);
        }
    }
    d->r[3] = draw_second(c, *buf(c, u + 1));
    const uint8_t ch = *buf(c, u + 2);
    /* Stock tests the second character for lowercase (F9: the third). */
    const uint8_t lc = (c->f->fixes & FEEDBACK_F9) ? ch : *buf(c, u + 1);
    if (ch == ' ') {
        d->r[4] = FONT(13);
    } else if (!is_lower(lc)) {
        d->r[4] = is_digit(ch) ? FONT(ch - 0x30u) : glyph(c, ch);
    } else {
        d->r[4] = glyph_lc(c, ch);
    }
}

/* Logic's three shown characters (stock buffer 0x32-0x34; F7 its own). */
static uint8_t *logic_text(call *c, int k)
{
    return (c->f->fixes & FEEDBACK_F7) ? &c->f->text[k] : buf(c, 0x32 + k);
}

static void logic_draw(call *c)
{
    display_state *d = c->d;
    uint8_t ch = *logic_text(c, 0);
    if (ch == ' ' || ch == '+') {
        d->r[2] = FONT(13);
    } else if (ch == '-') {
        d->r[2] = FONT(11);
    } else {
        d->r[2] = is_digit(ch) ? FONT(ch - 0x30u) : glyph(c, ch);
    }
    ch = *logic_text(c, 1);
    if (ch == 'C') {
        d->r[3] = glyph(c, ch);
    } else if (ch == 'f') {
        d->r[3] = glyph_lc(c, ch);
    } else if (!is_digit(ch)) {
        d->r[3] = ch == ' ' ? FONT(13) : glyph(c, ch);
    } else {
        d->r[3] = FONT(ch - 0x30u);
    }
    ch = *logic_text(c, 2);
    if (ch == ' ') {
        d->r[4] = FONT(13);
    } else if (ch == 'f') {
        d->r[4] = glyph_lc(c, ch);
    } else {
        d->r[4] = is_digit(ch) ? FONT(ch - 0x30u) : glyph(c, ch);
    }
}

/* Logic's character filter: '+' to '9' first, no '.' in characters 2-5,
 * "-1" only with a space third or fourth. */
static bool logic_filter(call *c)
{
    const uint8_t c7 = *buf(c, 7);
    if (c7 > 0x39u || c7 < 0x2Bu) {
        return false;
    }
    if (*buf(c, 8) == '.' || *buf(c, 9) == '.' || *buf(c, 10) == '.' || *buf(c, 11) == '.') {
        return false;
    }
    return c7 != '-' || *buf(c, 8) != '1' || *buf(c, 9) == ' ' || *buf(c, 10) == ' ';
}

/* Mode 3 (Logic): the selected strip's lower-row cell, numbers only. */
static void lcd_logic(call *c)
{
    const int ch = c->b->channel;
    const uint8_t idx = c->f->m[FB_INDEX];
    const int off = *buf(c, 6);
    const int strip = (ch - 1) * 7;
    if (mackie_lcd_header(c)
        && (off == strip + 0x38 || off == strip + 0x39 || off == strip + 0x3A || (off == 'b' && ch == 8))
        && logic_filter(c)) {
        /* Stock compiles the test as (ch - 1) * 7 + (offset == 0x38) == 0;
         * F6 tests the offset against the strip's start. */
        const bool partial = (c->f->fixes & FEEDBACK_F6) ? off != strip + 0x38
                                                           : strip + (off == 0x38) == 0;
        if (partial) {
            if (off == 'b' && ch == 8) {
                *logic_text(c, 0) = *buf(c, 14);
                *logic_text(c, 1) = *buf(c, 15);
                *logic_text(c, 2) = *buf(c, 16);
            } else if (off == strip + 0x39) {
                if (idx == 9u) {
                    *logic_text(c, 1) = *buf(c, 7);
                    *logic_text(c, 2) = *buf(c, 8);
                } else if (idx == 8u) {
                    *logic_text(c, 1) = *buf(c, 7);
                    *logic_text(c, 2) = ' ';
                }
            } else if (off == strip + 0x3A) {
                *logic_text(c, 2) = *buf(c, 7);
            } else if (off == '-' || off == '+' || off == '0') {
                if (*buf(c, strip + 6) == '+') {
                    *buf(c, strip + 6) = ' ';
                }
                *logic_text(c, 0) = *buf(c, strip + 6);
                *logic_text(c, 1) = *buf(c, strip + 7);
                *logic_text(c, 2) = *buf(c, strip + 8);
            }
        } else if (idx == 10u || (idx > 14u && idx < 0x12u)) {
            *logic_text(c, 0) = *buf(c, 7);
            *logic_text(c, 1) = *buf(c, 8);
            *logic_text(c, 2) = *buf(c, 9);
        } else if (idx == 9u) {
            *logic_text(c, 0) = *buf(c, 7);
            *logic_text(c, 1) = *buf(c, 8);
            *logic_text(c, 2) = ' ';
        }
        logic_draw(c);
    }
    /* Stock's second path (0x0800796A), also after the first: offsets '-',
     * '+', '0' with the same filters show the bytes at the strip's start. */
    const int o6 = *buf(c, 6);
    if (mackie_lcd_header(c) && (o6 == '-' || o6 == '+' || o6 == '0') && *buf(c, 8) != '.' && *buf(c, 9) != '.'
        && *buf(c, 10) != '.' && *buf(c, 11) != '.'
        && (*buf(c, 7) != '-' || *buf(c, 8) != '1' || *buf(c, 9) == ' ' || *buf(c, 10) == ' ')) {
        if (*buf(c, strip + 6) == '+') {
            *buf(c, strip + 6) = ' ';
        }
        *logic_text(c, 0) = *buf(c, strip + 6);
        *logic_text(c, 1) = *buf(c, strip + 7);
        *logic_text(c, 2) = *buf(c, strip + 8);
        logic_draw(c);
    }
}

/* At the F7 of a collected SysEx (stock 0x08006C30-0x08007C2C). */
static void sysex_end(call *c)
{
    const uint8_t mode = c->b->mode;
    if (mode == 1u || mode == 2u) {
        if (c->b->bank_state != 2u) {
            lcd_modes12(c);
        }
    } else if (mode == 4u || mode == 9u || mode == 10u || mode == 11u) {
        lcd_lower_row(c);
    } else if (mode == 3u) {
        lcd_logic(c);
    }
    /* The Mackie handshake: F0 00 00 66 14 00 (or 1A), F7 sixth or seventh. */
    if (*buf(c, 0) == 0xF0u && *buf(c, 1) == 0 && *buf(c, 2) == 0 && *buf(c, 3) == 0x66u && *buf(c, 4) == 0x14u
        && (*buf(c, 5) == 0 || *buf(c, 5) == 0x1Au) && (*buf(c, 6) == 0xF7u || *buf(c, 7) == 0xF7u)) {
        const uint8_t p1[4] = {0x0B, 0xF0, 0x00, 0x00};
        const uint8_t p2[4] = {0x0B, 0x66, *buf(c, 4), (uint8_t)(*buf(c, 5) + 1u)};
        const uint8_t p3[4] = {0x0B, 0xF7, 0x00, 0x00};
        c->send(p1);
        c->ev(FEEDBACK_EV_DELAY, 5);
        c->send(p2);
        c->ev(FEEDBACK_EV_DELAY, 5);
        c->send(p3);
    }
    c->f->m[FB_CAPTURE] = 0;
    c->f->m[FB_INDEX] = 0;
}

/* ---- the branches ------------------------------------------------------- */

static void icon_sysex(call *c, uint8_t state, const uint8_t *p, uint8_t hdr)
{
    feedback_ctx *f = c->f;
    const uint8_t *h = stock_icon_header;
    const bool cable2 = (hdr & 0xF0u) == 0x20u;
    switch (state) {
    case 1:
        f->m[FB_ICON] = 0;
        if (p[0] == h[3] && p[1] == h[4] && p[2] == h[5]) {
            f->m[FB_ICON] = 2;
        } else if (p[0] == h[3] && p[1] == h[4] && p[2] == 2u) {
            f->m[FB_ICON] = 3;
        } else if (p[0] == h[3] && p[1] == h[4] && p[2] == 1u) {
            f->m[FB_ICON] = 5;
        }
        break;
    case 2:
        f->m[FB_ICON] = 0;
        if (p[0] == 0x7Fu && p[1] == 0x7Fu) {
            c->ev(FEEDBACK_EV_UPDATE, 0);
        }
        if (p[0] < 0x0Cu && p[1] == 0x7Fu) {
            /* Stock: the mode into the record buffer and the panel, then
             * FUN_080123FC (the app's install), then the stream armed. */
            f->record[0x22] = p[0];
            c->b->mode = p[0];
            c->ev(FEEDBACK_EV_MODE_SELECT, p[0]);
            f->stream = 1;
            f->stream_index = 0;
        } else if (p[0] == 1u && p[1] == 0 && p[2] == 0xF7u && cable2) {
            c->ev(FEEDBACK_EV_VERSION, 0);
        }
        break;
    case 3:
        f->m[FB_ICON] = 0;
        if (p[0] == 2u && p[1] == 8u && p[2] == 0 && cable2) {
            f->m[FB_ICON] = 4;
            f->curve_index = 0;
        } else if (p[0] == 1u && p[1] == 0 && p[2] == 0xF7u && cable2) {
            c->d->r[1] &= (uint8_t)~0x40u;
            c->d->r[5] &= (uint8_t)~0x01u;
            c->d->r[1] &= (uint8_t)~0x80u;
            c->ev(FEEDBACK_EV_REFRESH, 0);
        }
        break;
    case 4:
        for (unsigned i = 0; i < 3u; i++) {
            f->curve[f->curve_index] = p[i];
            if (f->curve[f->curve_index] == 0xF7u) {
                f->m[FB_ICON] = 0;
                f->curve_index = 0;
                f->curve_done = 1;
                f->curve_uploads++;
                return;
            }
            if (f->curve_index < 0x100u) {
                f->curve_index++;
            }
        }
        break;
    default: /* 5 */
        f->m[FB_ICON] = 0;
        if (p[0] == 0x35u && p[1] == 1u && p[2] == 0xF7u) {
            c->ev(FEEDBACK_EV_SAVE, 0);
        }
        break;
    }
}

/* The settings stream, stock FUN_08012C18 (feedback.h). */
static void settings_stream(call *c, const uint8_t *p)
{
    feedback_ctx *f = c->f;
    const uint16_t idx = f->stream_index;
    const uint8_t byte = (uint8_t)((p[2] & 0x0Fu) | (uint8_t)(p[1] << 4));
    if (idx < 27u) {
        if (p[0] == 0x9Fu) {
            f->record[idx] = byte;
            f->stream_index = (uint16_t)(idx + 1u);
        }
    } else if (p[0] == 0x9Fu) {
        if (idx < FEEDBACK_STREAM_MAX) {
            f->mode7[idx - 27u] = byte;
        }
        /* F4 stops at 152; stock's 16-bit index runs on (its bytes overrun
         * RAM: not modelled, feedback.h). */
        if (!(f->fixes & FEEDBACK_F4) || idx < FEEDBACK_STREAM_MAX) {
            f->stream_index = (uint16_t)(idx + 1u);
        }
    } else if (p[0] == 0x9Eu && p[1] == 0x7Fu) {
        f->record[0x21] = 0x55;
        f->stream = 0;
        f->record_pending = 1;
        c->ev(FEEDBACK_EV_STREAM_END, 0);
        c->d->r[5] &= 0xF1u;
        c->ev(FEEDBACK_EV_REFRESH, 0);
    }
}

/* Mode 6 (Pro Tools): HUI. */
static void hui(call *c, const uint8_t *p)
{
    uint8_t *r = c->d->r;
    uint8_t *zone = &c->f->m[FB_ZONE];
    const uint8_t v = p[2], lo = v & 0x0Fu;
    if (p[0] == 0xB0u && (p[1] == 0x0Cu || p[1] == 0x2Cu)) {
        if (p[1] == 0x0Cu) {
            *zone = v;
            return;
        }
        if (*zone == 0x0Cu) {
            if (v == 0x43u) {
                r[8] |= 0x40u;
            } else if (v == 0x03u) {
                r[8] &= (uint8_t)~0x40u;
            }
        } else if (*zone == 0x0Bu) {
            if (lo == 2u) {
                if (v == 0x42u) {
                    r[8] |= 0x20u;
                } else if (v == 0x02u) {
                    r[8] &= (uint8_t)~0x20u;
                }
            }
        } else if (*zone == 0x00u) {
            if (v == 0x24u) {
                r[0] |= 0x01u;
                r[0] &= (uint8_t)~0x04u;
                r[0] &= (uint8_t)~0x02u;
            } else if (v == 0x44u) {
                r[0] |= 0x02u;
                r[0] &= (uint8_t)~0x04u;
                r[0] &= (uint8_t)~0x01u;
            } else if (v == 0x04u) {
                r[0] &= (uint8_t)~0x02u;
                r[0] &= (uint8_t)~0x01u;
            } else if (lo == 7u) {
                if (v == 0x47u) {
                    r[5] |= 0x02u;
                } else if (v == 0x07u) {
                    r[5] &= (uint8_t)~0x02u;
                }
            } else if (lo == 2u) {
                if (v == 0x42u) {
                    r[5] |= 0x08u;
                } else if (v == 0x02u) {
                    r[5] &= (uint8_t)~0x08u;
                }
            } else if (lo == 3u) {
                if (v == 0x43u) {
                    r[5] |= 0x04u;
                } else if (v == 0x03u) {
                    r[5] &= (uint8_t)~0x04u;
                }
            }
        } else if (*zone == 0x0Fu) {
            if (lo == 3u) {
                if (v == 0x43u) {
                    r[0] |= 0x40u;
                } else if (v == 0x03u) {
                    r[0] &= (uint8_t)~0x40u;
                }
            }
        } else if (*zone == 0x0Eu) {
            static const struct {
                uint8_t port, reg, mask;
            } transport[5] = {{3, 0, 0x10}, {4, 1, 0x02}, {5, 1, 0x01}, {1, 0, 0x80}, {2, 0, 0x20}};
            for (unsigned k = 0; k < 5u; k++) {
                if (lo == transport[k].port) {
                    if (v == (0x40u | transport[k].port)) {
                        r[transport[k].reg] |= transport[k].mask;
                    } else if (v == transport[k].port) {
                        r[transport[k].reg] &= (uint8_t)~transport[k].mask;
                    }
                    break;
                }
            }
        } else if (*zone == 0x09u && lo == 0u) {
            if (v == 0x40u) {
                r[5] |= 0x10u;
            } else if (v == 0x00u) {
                r[5] &= (uint8_t)~0x10u;
            }
        }
        /* Stock then tests the controller for 00 (zone) and 20 (fader low
         * byte: the fader bar); here it is 0C or 2C, so neither runs. */
    } else if (p[0] == 0xB0u && p[1] == 0x10u) {
        ring_draw(c, v);
    }
}

/* Mackie, USB cable 1: notes, CCs, faders. */
static void mackie(call *c, const uint8_t *p)
{
    buttons_ctx *b = c->b;
    uint8_t *r = c->d->r;
    feedback_ctx *f = c->f;
    const uint8_t *t = c->t;
    const uint8_t b0 = p[0], n = p[1], v = p[2];
    const bool on = v != 0;
    if ((b0 & 0xF0u) == 0x90u) {
        static const struct {
            uint8_t at, reg, mask;
        } lit[8] = {{7, 0, 0x01}, {0x0C, 0, 0x02}, {0x11, 0, 0x80}, {0x16, 0, 0x20},
                    {0x1B, 0, 0x40}, {0x20, 0, 0x10}, {0x25, 1, 0x02}, {0x2A, 1, 0x01}};
        if (n == t[2]) {
            set_bit(&r[8], 0x40, on);
        }
        if (n == t[b->mode < 3u ? 0x84 : 0x7F]) {
            set_bit(&r[8], 0x20, on);
        }
        for (unsigned k = 0; k < 8u; k++) {
            if (n == t[lit[k].at]) {
                set_bit(&r[lit[k].reg], lit[k].mask, on);
            }
        }
        if (n < 0x20u && n > 0x17u) {
            if (on) {
                b->channel = (uint8_t)(n - 0x17u);
            }
            display_number(c->d, b->channel);
        }
        const int ch1 = b->channel - 1;
        if (n < 8u) {
            if ((int)n == ch1) {
                set_bit(&r[5], 0x02, on);
            }
            set_bit(&f->m[FB_REC], bit(n), on);
        }
        if (n > 7u && n < 0x10u) {
            if ((int)n == b->channel + 7) {
                set_bit(&r[5], 0x04, on);
            }
            set_bit(&f->m[FB_SOLO], bit(n - 8u), on);
        }
        if (n > 0x0Fu && n < 0x18u) {
            if ((int)n == b->channel + 0x0F) {
                set_bit(&r[5], 0x08, on);
            }
            set_bit(&f->m[FB_MUTE], bit(n - 0x10u), on);
        }
        if (n >= 0x18u && n < 0x18u + 9u) {
            /* The selected channel redrawn: REC/SOLO/MUTE, ring, fader bar. */
            const int ch = b->channel - 1;
            const uint8_t sel = bit((uint8_t)ch);
            set_bit(&r[5], 0x02, (sel & f->m[FB_REC]) != 0);
            set_bit(&r[5], 0x04, (sel & f->m[FB_SOLO]) != 0);
            set_bit(&r[5], 0x08, (sel & f->m[FB_MUTE]) != 0);
            const uint8_t rv = ring_at(c, ch);
            if ((rv & 0x0Fu) < 4u) {
                if (rv == 0x11u || rv == 0x21u) {
                    r[5] = (uint8_t)((r[5] & 0x3Fu) | 0x60u);
                }
                if (rv == 0x12u || rv == 0x22u) {
                    r[5] = (uint8_t)((r[5] & 0x7Fu) | 0x60u);
                }
                if (rv == 0x13u || rv == 0x23u) {
                    r[5] |= 0xE0u;
                }
                if ((f->fixes & FEEDBACK_F5) && (rv & 0x0Fu) == 0u) {
                    r[5] &= 0x1Fu;
                }
                r[6] = 0;
            } else {
                r[6] = (uint8_t)~(0xFEu << ((rv & 0x0Fu) - 4u));
                r[5] |= 0xE0u;
            }
            const uint8_t pv = pick(c, ch);
            r[7] = BAR_HIGH(pv);
            r[8] = (uint8_t)((r[8] & 0x60u) | BAR_LOW(pv));
            b->r7_normal = r[7];
            b->r8_normal = r[8];
        }
    }
    if (b0 == 0xB0u) {
        const uint8_t enc = t[0x57];
        if (b->mode == 7u && (enc < 0x10u || enc > 0x17u)) {
            if (n == enc) {
                /* Stock: (int)(v / 11.7) in doubles; equal to v * 10 / 117
                 * for every byte (feedback_diff.py, all 256). */
                const unsigned q = (unsigned)v * 10u / 117u;
                if (q == 0u) {
                    r[5] = (uint8_t)((r[5] & 0x3Fu) | 0x20u);
                    r[6] = 0;
                } else if (q == 1u) {
                    r[5] = (uint8_t)((r[5] & 0x7Fu) | 0x60u);
                    r[6] = 0;
                } else if (q <= 10u) {
                    r[5] |= 0xE0u;
                    r[6] = (uint8_t)((1u << (q - 2u)) - 1u);
                }
            }
        } else if (n > 0x2Fu && n < 0x38u) {
            f->m[FB_RING + (n & 0x0Fu)] = v;
            if (b->flip_timer == 0u || b->channel - 1 == (int)(n & 0x0Fu)) {
                ring_draw(c, v);
            }
        }
    }
    if (b0 > 0xDFu && b0 < 0xE9u) {
        const unsigned k = b0 & 0x0Fu;
        c->pickup[k] = v;
        if (b->flip_timer == 0u || b->channel - 1 == (int)k) {
            if (b0 == 0xE8u) {
                b->r7_master = BAR_HIGH(v);
                b->r8_master = (uint8_t)((b->r8_master & 0x60u) | BAR_LOW(v));
                if (b->master_view != 0u) {
                    r[7] = b->r7_master;
                    r[8] = b->r8_master;
                }
            } else if (b->master_view == 0u) {
                r[7] = BAR_HIGH(v);
                r[8] = (uint8_t)((r[8] & 0x60u) | BAR_LOW(v));
                b->r7_normal = r[7];
                b->r8_normal = r[8];
            }
        }
    }
}

void feedback_packet(feedback_ctx *f, buttons_ctx *b, display_state *d, uint8_t pickup[16],
                     const uint8_t *table, const uint8_t packet[4], feedback_send_fn send,
                     feedback_event_fn ev)
{
    call c = {f, b, d, pickup, table, send, ev, 0};
    const uint8_t hdr = packet[0];
    const uint8_t *p = &packet[1];
    const uint8_t *h = stock_icon_header;
    if (p[0] == h[0] && p[1] == h[1] && p[2] == h[2]) {
        f->m[FB_ICON] = 1;
        return;
    }
    const uint8_t state = f->m[FB_ICON];
    if (state >= 1u && state <= 5u) {
        icon_sysex(&c, state, p, hdr);
        return;
    }
    if (f->stream == 1u) {
        settings_stream(&c, p);
        return;
    }
    if (b->mode == 6u) {
        hui(&c, p);
        return;
    }
    if (p[0] == 0xF0u || p[1] == 0xF0u || p[2] == 0xF0u) {
        f->m[FB_CAPTURE] = 1;
        f->m[FB_INDEX] = 0;
        display_number_logged(d, b->channel);
    }
    if (f->m[FB_CAPTURE] != 0u) {
        for (unsigned i = 0; i < 3u; i++) {
            *buf(&c, f->m[FB_INDEX]) = p[i];
            if (*buf(&c, f->m[FB_INDEX]) == 0xF7u) {
                sysex_end(&c);
            }
            const int k = f->m[FB_INDEX];
            if (k < 0x40 && b->mode == 3u) {
                if (*buf(&c, k - 2) == 'o' && *buf(&c, k - 3) == 'i' && *buf(&c, k - 4) == 'd'
                    && *buf(&c, k - 5) == 'u' && *buf(&c, k - 6) == 'A') {
                    f->m[FB_INDEX] = (uint8_t)(k - 7);
                } else {
                    f->m[FB_INDEX] = (uint8_t)(k + 1);
                }
            } else if (k < 0x40) {
                f->m[FB_INDEX] = (uint8_t)(k + 1);
            }
        }
        return;
    }
    if ((hdr & 0xF0u) == 0x10u) {
        mackie(&c, p);
    }
}

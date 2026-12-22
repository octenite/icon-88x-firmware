#include "analog.h"

#include <string.h>

#include "stock_tables.h"

/* Stock's power-on .data at 0x200003C0-0x200003E0 (emulated, M4). */
void analog_init(analog_ctx *a)
{
    memset(a, 0, sizeof *a);
    a->pitch = a->pitch_before = a->pitch_last = 0x40;
    a->mod = a->mod_before = a->mod_last = 0x80;
}

uint8_t analog_reduce(const uint16_t s[ANALOG_CONVERSIONS])
{
    uint32_t sum = 0;
    for (unsigned i = 1; i < ANALOG_CONVERSIONS - 1u; i++) {
        sum += s[i];
    }
    return (uint8_t)((sum / 8u & 0xFFFu) >> 4);
}

void analog_ticks(analog_ctx *a, uint32_t n)
{
    if (a->fader_release > 1u) {
        a->fader_release = n >= a->fader_release - 1u ? 1u : (uint16_t)(a->fader_release - n);
    }
}

static void send4(analog_send_fn send, uint8_t p0, uint8_t p1, uint8_t p2, uint8_t p3)
{
    const uint8_t p[4] = {p0, p1, p2, p3};
    send(p);
}

/* The integer forms of stock's double divisions (analog.h). */
static uint8_t pitch_index(uint8_t r)
{
    return (uint8_t)((unsigned)r * 2u / 3u);
}

static uint8_t mod_index(uint8_t r)
{
    return (uint8_t)((unsigned)r * 10u / 19u);
}

static uint8_t fader_index(uint8_t r)
{
    return (uint8_t)((unsigned)r * 5u / 8u);
}

static uint8_t expression_index(uint8_t r)
{
    return (uint8_t)((unsigned)r * 125u / 237u);
}

void analog_wheels(analog_ctx *a, const uint8_t rec[10], analog_read_fn read, analog_send_fn send)
{
    a->pitch = read(ANALOG_PITCH);
    a->fader_index = 0;
    if (a->pitch != 0u && !a->pitch_seeded) { /* F22: the first valid reading */
        a->pitch_seeded = 1;
        a->pitch_before = a->pitch_last = a->pitch;
        const uint8_t v = stock_pitch_table[pitch_index(a->pitch)];
        send4(send, rec[0], rec[1], v, v);
    } else if (a->pitch != 0u) {
        const unsigned r = a->pitch;
        if ((a->pitch_before + 3u < r && a->pitch_last + 1u < r) ||
            (r + 3u < a->pitch_before && r + 1u < a->pitch_last)) {
            a->pitch_before = a->pitch_last;
            a->pitch_last = a->pitch;
            const uint8_t v = stock_pitch_table[pitch_index(a->pitch_last)];
            send4(send, rec[0], rec[1], v, v);
        }
    }

    a->mod = read(ANALOG_MOD);
    if (a->mod > 1u && !a->mod_seeded) { /* F22 */
        a->mod_seeded = 1;
        a->mod_before = a->mod_last = a->mod;
        send4(send, rec[5], rec[6], rec[7], stock_mod_table[mod_index(a->mod)]);
    } else if (a->mod > 1u) {
        const unsigned r = a->mod;
        if ((a->mod_before + 3u < r && a->mod_last + 1u < r) || (r + 3u < a->mod_before && r + 1u < a->mod_last)) {
            a->mod_before = a->mod_last;
            a->mod_last = a->mod;
            send4(send, rec[5], rec[6], rec[7], stock_mod_table[mod_index(a->mod_last)]);
        } else if (r + 5u < a->mod_last || a->mod_last + 5u < r) {
            a->mod_before = a->mod_last;
            a->mod_last = a->mod;
        }
    }
}

void analog_expression(analog_ctx *a, const uint8_t rec[6], analog_read_fn read, analog_send_fn send)
{
    a->expr = read(ANALOG_EXPRESSION);
    if (a->expr <= 1u) {
        return;
    }
    const unsigned r = a->expr;
    if ((a->expr_last + 1u < r && a->expr_before + 1u < a->expr_last) ||
        (r + 1u < a->expr_last && r + 1u < a->expr_before)) {
        a->expr_before = a->expr_last;
        a->expr_last = a->expr;
        send4(send, (uint8_t)(rec[0] | rec[5] << 4), rec[1], rec[2],
              stock_expression_table[expression_index(a->expr)]);
    } else if (a->expr_last + 1u < r || r + 1u < a->expr_last) {
        a->expr_last = a->expr;
    }
}

void analog_sustain(const uint8_t rec[6], const panel_buttons *p, analog_send_fn send)
{
    const uint8_t head = (uint8_t)(rec[0] | rec[5] << 4);
    if (p->pressed[2] & 0x20u) {
        send4(send, head, rec[1], rec[2], rec[4]);
    }
    if (p->released[2] & 0x20u) {
        send4(send, head, rec[1], rec[2], rec[3]);
    }
}

/* Stock FUN_08013AA0: the fader bar in r7 (and r8 bits 0-4) for value v,
 * then the copy for the current view. */
static void fader_bar(buttons_ctx *b, display_state *d, uint8_t v)
{
    /* Thresholds from the top: r7, r8's low bits. */
    static const struct {
        uint8_t at, r7, r8;
    } steps[] = {
        {0x77, 0xFE, 0x1F}, {0x6F, 0xFC, 0x1F}, {0x65, 0xF8, 0x1F}, {0x5B, 0xF0, 0x1F}, {0x51, 0xE0, 0x1F},
        {0x47, 0xC0, 0x1F}, {0x3D, 0x80, 0x1F}, {0x33, 0x00, 0x1F}, {0x29, 0x00, 0x1E}, {0x1F, 0x00, 0x1C},
        {0x15, 0x00, 0x18}, {0x0B, 0x00, 0x10}, {0x04, 0x00, 0x00},
    };
    if (v >= 0x7Du) {
        d->r[7] = 0xFF;
        d->r[8] |= 0x1Fu;
    } else {
        for (unsigned i = 0; i < sizeof steps / sizeof steps[0]; i++) {
            if (v >= steps[i].at) {
                d->r[7] = steps[i].r7;
                d->r[8] = (uint8_t)((d->r[8] & 0x60u) | steps[i].r8);
                break;
            }
        }
    }
    if (b->master_view == 0u) {
        b->r7_normal = d->r[7];
        b->r8_normal = d->r[8];
    } else {
        b->r7_master = d->r[7];
        b->r8_master = d->r[8];
    }
}

void analog_fader(analog_ctx *a, buttons_ctx *b, const uint8_t *table, const uint8_t *hui, display_state *d,
                  analog_read_fn read, analog_send_fn send)
{
    /* Channels 1-9 occur (Channel < / > keep 1-8, the master view sets 9);
     * stock indexes its array with channel - 1 unchecked. */
    uint8_t *p = &a->pickup[(uint8_t)(b->channel - 1u) & 0x0Fu];
    if (b->mode == 6u) {
        if (read(ANALOG_FADER) > 5u) {
            a->fader_index = fader_index(read(ANALOG_FADER));
            const uint8_t v = stock_fader_table[a->fader_index];
            if (a->fader_release == 0u) {
                send4(send, hui[0x78], hui[0x79], hui[0x7A], hui[0x7B]);
                send4(send, hui[0x78], hui[0x79], hui[0x7C], hui[0x7D]);
            }
            a->fader_release = 500;
            if ((*p < v && v < *p + 0x28u) || (v < *p && *p < v + 0x28u)) {
                fader_bar(b, d, v);
                send4(send, hui[0x7E], hui[0x7F], hui[0x80], v);
                send4(send, hui[0x7E], hui[0x7F], hui[0x82], v);
                *p = v;
            }
        }
        if (a->fader_release == 1u) {
            a->fader_release = 0;
            send4(send, hui[0x90], hui[0x91], hui[0x92], hui[0x93]);
            send4(send, hui[0x90], hui[0x91], hui[0x94], (uint8_t)(hui[0x95] & 0x0Fu));
        }
        return;
    }
    if (read(ANALOG_FADER) > 1u) {
        a->fader_index = fader_index(read(ANALOG_FADER));
        const uint8_t v = stock_fader_table[a->fader_index];
        if ((*p + 1u < v && v < *p + 0x14u) || (v + 1u < *p && *p < v + 0x14u)) {
            fader_bar(b, d, v);
            send4(send, table[0x64], (uint8_t)(table[0x65] + b->channel - 1u), v == 0x7Fu ? 0x7Fu : table[0x66], v);
            *p = v;
        }
    }
}

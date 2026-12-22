#include "encoder.h"

#include "stock_tables.h"

static uint8_t step_size(encoder_ctx *c, uint16_t now)
{
    uint8_t dt = (uint8_t)(now - c->last);
    if (dt > 30u) {
        dt = 30u;
    }
    c->dt = dt;
    c->last = now;
    return stock_encoder_accel[dt];
}

static void send4(encoder_send_fn send, uint8_t a, uint8_t b, uint8_t c, uint8_t d)
{
    const uint8_t p[4] = {a, b, c, d};
    send(p);
}

/* Ring LEDs for value v (stock: (int)(v / 11.7), then a switch). */
static void ring_leds(display_state *d, uint8_t v)
{
    const unsigned idx = (unsigned)v * 10u / 117u;
    switch (idx) {
    case 0:
        d->r[5] = (uint8_t)((d->r[5] & 0x3Fu) | 0x20u);
        d->r[6] = 0;
        break;
    case 1:
        d->r[5] = (uint8_t)((d->r[5] & 0x7Fu) | 0x60u);
        d->r[6] = 0;
        break;
    default:
        d->r[5] |= 0xE0u;
        d->r[6] = (uint8_t)((1u << (idx - 2u)) - 1u);
        break;
    }
}

static void program_step(encoder_ctx *c, int up, uint8_t size, const uint8_t *table, display_state *d,
                         encoder_send_fn send, int hui)
{
    if (up) {
        c->program = (uint8_t)(c->program + size);
        if (c->program > 0x7Fu) {
            c->program = 0x7F;
        }
    } else {
        c->program = (uint8_t)(c->program - size);
        if (c->program > 0x9Du) {
            c->program = 0;
        }
    }
    display_number(d, c->program);
    if (hui) {
        send4(send, (uint8_t)(table[0x5A] | 0x0Cu), (uint8_t)((table[0x5B] & 0x0Fu) | 0xC0u), c->program, 0);
    } else {
        send4(send, table[0x5A], table[0x5B], c->program, 0);
    }
}

static void jog_step(encoder_ctx *c, int up, uint8_t size, const uint8_t *table, display_state *d,
                     encoder_send_fn send)
{
    display_symbol(d, up ? 12u : 10u);
    c->jog_timeout = 0x32;
    send4(send, table[0x5F], table[0x60], table[0x61], (uint8_t)(table[up ? 0x62 : 0x63] + size));
}

static uint8_t rel_channel(const encoder_ctx *c)
{
    if (c->bank_state == 2u && (c->mode == 1u || c->mode == 2u || c->mode == 4u || c->mode == 5u)) {
        return c->channel_alt;
    }
    return c->channel;
}

void encoder_step(encoder_ctx *c, const panel_encoder *e, uint16_t now, const uint8_t *table,
                  const uint8_t *hui, display_state *d, encoder_send_fn send)
{
    if (!e->latch_a && !e->fall_a && !e->fall_b && !e->latch_b) {
        c->last = now;
        return;
    }
    const int up = e->fall_a && e->latch_b && !e->fall_b;
    const int down = e->fall_b && e->latch_a && !e->fall_a;
    if (!up && !down) {
        return;
    }
    const uint8_t size = step_size(c, now);

    if (c->mode == 6u) {
        if (c->program_mode) {
            program_step(c, up, size, table, d, send, 1);
        } else {
            send4(send, (uint8_t)(hui[0x66] | 0x0Bu), (uint8_t)((hui[0x67] & 0x0Fu) | 0xB0u), hui[0x68],
                  (uint8_t)(hui[up ? 0x69 : 0x6A] + size));
        }
        return;
    }
    if (c->jog) {
        jog_step(c, up, size, table, d, send);
        return;
    }
    if (c->program_mode) {
        program_step(c, up, size, table, d, send, 0);
        return;
    }
    if (c->mode == 7u && (table[0x57] < 0x10u || table[0x57] > 0x17u)) {
        if (up) {
            c->ring = (uint8_t)(c->ring + size);
            if (c->ring > 0x7Fu) {
                c->ring = 0x7F;
            }
        } else {
            c->ring = (uint8_t)(c->ring - size);
            if (c->ring > 0x9Du) {
                c->ring = 0;
            }
        }
        send4(send, table[0x55], table[0x56], table[0x57], c->ring);
        ring_leds(d, c->ring);
        return;
    }
    const uint8_t ch = c->mode == 7u ? c->channel : rel_channel(c);
    send4(send, table[0x55], table[0x56], (uint8_t)(table[0x57] + ch - 1u),
          (uint8_t)(table[up ? 0x58 : 0x59] + size));
}

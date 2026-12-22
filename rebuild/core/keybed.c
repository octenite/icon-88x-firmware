#include "keybed.h"

#include <string.h>

void keybed_init(keybed_state *s)
{
    memset(s, 0, sizeof *s);
    memset(s->cur, 0xFF, sizeof s->cur);
    memset(s->prev, 0xFF, sizeof s->prev);
}

void keybed_begin_scan(keybed_state *s)
{
    memcpy(s->prev, s->cur, sizeof s->prev);
}

void keybed_end_scan(keybed_state *s)
{
    for (unsigned i = 0; i < KEYBED_LINES; i++) {
        const uint8_t change = (uint8_t)(s->prev[i] ^ s->cur[i]);
        s->closed[i] = (uint8_t)(change & s->prev[i]);
        s->opened[i] = (uint8_t)(change & s->cur[i]);
    }
}

void keybed_set_debounce_ms(keybed_state *s, uint8_t ms)
{
    if (ms > KEYBED_DEBOUNCE_MAX_MS) {
        ms = KEYBED_DEBOUNCE_MAX_MS;
    }
    /* 800 us per tick: ms * 5 / 4, rounded up. */
    s->debounce_ticks = (uint16_t)((ms * 5u + 3u) / 4u);
    memset(s->pending, 0, sizeof s->pending);
}

/* The release filter (DB1): turns the raw scan in cur into the debounced
 * one, and recomputes the edges from it. prev already holds the previous
 * debounced scan (keybed_begin_scan copied cur, which this rewrote). */
static void debounce(keybed_state *s, uint16_t now)
{
    for (unsigned i = 0; i < KEYBED_LINES; i++) {
        const uint8_t raw = s->cur[i];
        uint8_t out = raw;
        /* Bits that read open now but were closed (debounced) before. */
        uint8_t opening = (uint8_t)(raw & ~s->prev[i]);
        /* Read closed again: that bit's pending opening is cancelled. */
        s->pending[i] = (uint8_t)(s->pending[i] & raw);
        for (unsigned n = 0; opening != 0 && n < 8; n++) {
            const uint8_t m = (uint8_t)(1u << n);
            if (!(opening & m)) {
                continue;
            }
            opening = (uint8_t)(opening & ~m);
            uint16_t *since = &s->open_since[8 * i + n];
            if (!(s->pending[i] & m)) {
                *since = now;
                s->pending[i] = (uint8_t)(s->pending[i] | m);
            }
            if ((uint16_t)(now - *since) >= s->debounce_ticks) {
                s->pending[i] = (uint8_t)(s->pending[i] & ~m); /* counts as open now */
            } else {
                out = (uint8_t)(out & ~m);                     /* still counts as closed */
            }
        }
        s->cur[i] = out;
        const uint8_t change = (uint8_t)(s->prev[i] ^ out);
        s->closed[i] = (uint8_t)(change & s->prev[i]);
        s->opened[i] = (uint8_t)(change & out);
    }
}

void keybed_events(keybed_state *s, const volatile uint16_t *tick, keybed_emit_fn emit)
{
    if (s->debounce_ticks != 0) {
        debounce(s, *tick);
    }
    for (unsigned g = 0; g < KEYBED_GROUPS; g++) {
        const uint8_t first_open = s->opened[2 * g];
        const uint8_t first_close = s->closed[2 * g];
        const uint8_t second_close = s->closed[2 * g + 1];
        const unsigned base = 8u * g;

        if (first_open != 0) {
            for (unsigned i = 0; i < 8; i++) {
                const uint8_t m = (uint8_t)(0x80u >> i);
                if (first_open & m) {
                    if (s->sounding[g] & m) {
                        emit((uint8_t)(base + 7 - i), KEYBED_NOTE_OFF);
                        s->sounding[g] = (uint8_t)(s->sounding[g] & ~m);
                    }
                    s->armed[g] = (uint8_t)(s->armed[g] & ~m);
                }
            }
        }
        if (first_close != 0) {
            for (unsigned i = 0; i < 8; i++) {
                const uint8_t m = (uint8_t)(0x80u >> i);
                if ((first_close & m) && !(s->armed[g] & m)) {
                    s->slot[base + i] = *tick;
                    s->armed[g] = (uint8_t)(s->armed[g] | m);
                }
            }
        }
        if (second_close != 0) {
            for (unsigned i = 0; i < 8; i++) {
                const uint8_t m = (uint8_t)(0x80u >> i);
                if (second_close & m) {
                    /* The tick is read once (stock read it twice: an
                     * interrupt between the reads gave 254). */
                    const uint16_t now = *tick;
                    uint16_t e;
                    if ((s->armed[g] & m) && !(s->sounding[g] & m)) {
                        /* Fix K19 (STOCK-DIFFERENCES F19): the slot holds
                         * the first contact's latch, so the elapsed time is
                         * the modular difference, right across a wrap of the
                         * 16-bit tick (stock: absolute difference, 254). */
                        e = (uint16_t)(now - s->slot[base + i]);
                    } else if (s->slot[base + i] < now) {
                        /* No fresh latch (K20, kept as stock): the slot holds
                         * an old value; stock's absolute difference. */
                        e = (uint16_t)(now - s->slot[base + i]);
                    } else {
                        e = (uint16_t)(s->slot[base + i] - now);
                    }
                    if (e > 0xFE) {
                        e = 0xFE;
                    }
                    s->slot[base + i] = e;
                    if (!(s->sounding[g] & m)) {
                        emit((uint8_t)(base + 7 - i), (uint8_t)e);
                        s->sounding[g] = (uint8_t)(s->sounding[g] | m);
                    }
                }
            }
        }
    }
}

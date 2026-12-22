#include "panel.h"

#include <string.h>

void panel_buttons_init(panel_buttons *s)
{
    memset(s, 0, sizeof *s);
    memset(s->raw, 0xFF, sizeof s->raw);
    memset(s->prev_raw, 0xFF, sizeof s->prev_raw);
    memset(s->state, 0xFF, sizeof s->state);
    memset(s->prev_state, 0xFF, sizeof s->prev_state);
}

void panel_buttons_update(panel_buttons *s, const uint8_t rows[PANEL_ROWS])
{
    for (unsigned r = 0; r < PANEL_ROWS; r++) {
        s->prev_raw[r] = s->raw[r];
        s->raw[r] = rows[r];
    }
    for (unsigned r = 0; r < PANEL_ROWS; r++) {
        s->prev_state[r] = s->state[r];
        s->state[r] = s->prev_raw[r];
    }
    for (unsigned r = 0; r < PANEL_ROWS; r++) {
        s->changed[r] = (uint8_t)(s->prev_state[r] ^ s->state[r]);
        s->pressed[r] = (uint8_t)(s->changed[r] & s->prev_state[r]);
        s->released[r] = (uint8_t)(s->changed[r] & s->state[r]);
        s->held[r] = (uint8_t)((s->held[r] | s->pressed[r]) & ~s->released[r]);
    }
}

void panel_encoder_init(panel_encoder *e)
{
    memset(e, 0, sizeof *e);
    e->a = e->b = 1;
    e->prev_a = e->prev_b = 1;
    e->old_a = e->old_b = 1;
    e->sa = e->sb = 1;
}

void panel_encoder_update(panel_encoder *e, uint8_t a, uint8_t b)
{
    e->prev_a = e->a;
    e->prev_b = e->b;
    e->a = a;
    e->b = b;
    e->old_a = e->sa;
    e->old_b = e->sb;
    e->sa = e->prev_a;
    e->sb = e->prev_b;
    e->fall_a = (uint8_t)((e->old_a ^ e->sa) & e->old_a);
    e->fall_b = (uint8_t)((e->old_b ^ e->sb) & e->old_b);
    e->rise_a = (uint8_t)((e->old_a ^ e->sa) & e->sa);
    e->rise_b = (uint8_t)((e->old_b ^ e->sb) & e->sb);
    e->latch_a = (uint8_t)((e->latch_a | e->fall_a) & ~e->rise_a);
    e->latch_b = (uint8_t)((e->latch_b | e->fall_b) & ~e->rise_b);
}

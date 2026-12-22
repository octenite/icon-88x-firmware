#include "buttons.h"

/* Stock FUN_0800B64C, statement by statement (decompile lines 4573-6257:
 * the common copy 5598-6256, mode 7 4592-5015, mode 6 5017-5594). r[] is
 * the LED/display register shadow: r0-r4 = 0x200001AF.., r5-r8 =
 * 0x200001B5... */

typedef struct {
    buttons_ctx *c;
    const uint8_t *p; /* pressed, 4 rows */
    const uint8_t *r; /* released, 4 rows */
    const uint8_t *t; /* active table, 0x20000253 */
    const uint8_t *h; /* HUI records, 0x200002DA */
    display_state *d;
    buttons_send_fn send;
    buttons_action_fn action;
} env;

static void send4(const env *e, uint8_t a, uint8_t b, uint8_t c, uint8_t d)
{
    const uint8_t p[4] = {a, b, c, d};
    e->send(p);
}

/* table[i0], table[i1], table[i2], table[i3] */
static void rec(const env *e, unsigned i0, unsigned i1, unsigned i2, unsigned i3)
{
    send4(e, e->t[i0], e->t[i1], e->t[i2], e->t[i3]);
}

/* table[i0], table[i1], table[i2] + channel + adj, table[i3] */
static void rec_ch(const env *e, unsigned i0, unsigned i1, unsigned i2, unsigned i3, int adj)
{
    send4(e, e->t[i0], e->t[i1], (uint8_t)(e->t[i2] + e->c->channel + adj), e->t[i3]);
}

/* Mode 6: the 6-byte record at hui[k]: (k, k+1, k+2, k+3) then (k, k+1,
 * k+4, k+5), the second's last byte & 0x0F on a release. */
static void hui2(const env *e, unsigned k, int release)
{
    const uint8_t *h = e->h;
    send4(e, h[k], h[k + 1], h[k + 2], h[k + 3]);
    send4(e, h[k], h[k + 1], h[k + 4], release ? (uint8_t)(h[k + 5] & 0x0Fu) : h[k + 5]);
}

static uint8_t *R(const env *e, unsigned i)
{
    return &e->d->r[i];
}

/* --- blocks shared by the copies (identical in each) ------------------- */

/* JOG press, common copy and mode 7. */
static void jog_press(const env *e)
{
    buttons_ctx *c = e->c;
    c->jog = c->jog == 0;
    if (c->jog == 0) {
        *R(e, 0) &= 0xFBu;
        display_number(e->d, e->d->logged_prev);
    } else {
        *R(e, 0) |= 4u;
        display_symbol(e->d, 11);
        c->program_mode = 0;
        *R(e, 0) &= 0xF7u;
    }
}

static void jog_timeout(const env *e)
{
    buttons_ctx *c = e->c;
    if (c->jog_timeout != 0) {
        c->jog_timeout--;
    }
    if (c->jog_timeout == 1 && c->jog != 0) {
        display_symbol(e->d, 11);
    }
}

/* PROGRAM press; hui: mode 6's variant (shows '---' when leaving, does
 * not touch JOG). */
static void program_press(const env *e, int hui)
{
    buttons_ctx *c = e->c;
    c->program_press++;
    if (c->program_press > 2u) {
        c->program_press = 1;
    }
    if (c->program_press == 1u) {
        c->program_mode = c->program_mode == 0;
        if (c->program_mode == 0) {
            *R(e, 0) &= 0xF7u;
            if (hui) {
                display_symbol(e->d, 11);
            } else {
                display_number(e->d, e->d->logged_prev);
            }
        } else {
            *R(e, 0) |= 8u;
            display_number(e->d, c->program);
            if (!hui) {
                c->jog = 0;
                *R(e, 0) &= 0xFBu;
            }
        }
    } else if (c->program_press == 2u) {
        e->action(BUTTONS_ACTION_CHANNEL_MENU, 0);
    }
}

/* r1 bit 0x80 on when v < 9 is false (lit for 9 and up), r5 bit 0 for v < 8. */
static void led_r1_hi9(const env *e, uint8_t v)
{
    if (v < 9u) {
        *R(e, 1) &= 0x7Fu;
    } else {
        *R(e, 1) |= 0x80u;
    }
}

static void led_r5_lo8(const env *e, uint8_t v)
{
    if (v < 8u) {
        *R(e, 5) |= 1u;
    } else {
        *R(e, 5) &= 0xFEu;
    }
}

static void trans_press(const env *e)
{
    buttons_ctx *c = e->c;
    c->trans = c->trans == 0;
    if (c->trans == 0) {
        *R(e, 1) |= 0x40u;
        led_r1_hi9(e, c->transpose);
        led_r5_lo8(e, c->transpose);
    } else {
        *R(e, 1) &= 0xBFu;
        led_r1_hi9(e, c->octave);
        led_r5_lo8(e, c->octave);
    }
}

static void octave_down_press(const env *e)
{
    buttons_ctx *c = e->c;
    uint8_t v;
    if (c->trans == 0) {
        if (c->transpose == 0) {
            if (c->adj_sub < 4u) {
                c->adj_sub++;
            }
        } else {
            c->transpose--;
            c->adj_sub = 0;
        }
        v = c->transpose;
    } else {
        if (c->octave != 4u) {
            c->octave--;
        }
        v = c->octave;
    }
    if (v < 7u) {
        *R(e, 5) &= 0xFEu;
    } else {
        *R(e, 5) |= 1u;
    }
}

static void octave_up_press(const env *e)
{
    buttons_ctx *c = e->c;
    uint8_t v;
    if (c->trans == 0) {
        if (c->adj_sub == 0) {
            if (c->transpose != 0x14u) {
                c->transpose++;
            }
        } else {
            c->adj_sub--;
            c->transpose = 0;
        }
        v = c->transpose;
    } else {
        if (c->octave != 12u) {
            c->octave++;
        }
        v = c->octave;
    }
    if (v < 10u) {
        *R(e, 1) |= 0x80u;
    } else {
        *R(e, 1) &= 0x7Fu;
    }
}

static void octave_down_release(const env *e)
{
    const uint8_t v = e->c->trans == 0 ? e->c->transpose : e->c->octave;
    led_r5_lo8(e, v);
    led_r1_hi9(e, v);
}

static void octave_up_release(const env *e)
{
    const uint8_t v = e->c->trans == 0 ? e->c->transpose : e->c->octave;
    led_r1_hi9(e, v);
    led_r5_lo8(e, v);
}

/* Master view on / off (r5 bit 4, channel 9, r7/r8 swapped). */
static void master_view_on(const env *e)
{
    buttons_ctx *c = e->c;
    *R(e, 5) |= 0x10u;
    c->channel_saved = c->channel;
    c->channel = 9;
    *R(e, 7) = c->r7_master;
    *R(e, 8) = c->r8_master;
}

static void master_view_off(const env *e)
{
    buttons_ctx *c = e->c;
    *R(e, 5) &= 0xEFu;
    c->channel = c->channel_saved;
    *R(e, 7) = c->r7_normal;
    *R(e, 8) = c->r8_normal;
}

static void bank_timer(const env *e)
{
    buttons_ctx *c = e->c;
    if (c->bank_timer != 0) {
        c->bank_timer--;
    }
    if (e->t[0x43] == '.' && e->t[0x4D] == '/' && (c->bank_timer == 0x0Fu || c->bank_timer == 5u)) {
        c->bank_timer = 0;
        rec_ch(e, 0x37, 0x38, 0x39, 0x3A, 0);
    }
}

/* Leaving PROGRAM and JOG (common copy, on Channel / Bank releases). */
static void program_jog_off(const env *e)
{
    e->c->program_mode = 0;
    *R(e, 0) &= 0xF7u;
    e->c->jog = 0;
    *R(e, 0) &= 0xFBu;
}

/* --- the common copy (modes other than 6 and 7), stock 0x0800B662 ------- */

static int pan_alt(const buttons_ctx *c)
{
    return c->mode == 0 || c->mode > 4u;
}

static int channel_alt_mode(const buttons_ctx *c)
{
    return c->bank_state == 2u && (c->mode == 4u || c->mode == 5u || c->mode == 1u || c->mode == 2u);
}

static void common(const env *e)
{
    buttons_ctx *c = e->c;
    const uint8_t *p = e->p, *r = e->r;

    if (p[0] & 0x04u) {
        jog_press(e);
    }
    jog_timeout(e);
    if (p[0] & 0x08u) {
        program_press(e, 0);
    }
    if (p[2] & 0x40u) { /* PAN */
        c->bank_state++;
        if (c->bank_state == 3u) {
            c->bank_state = 1;
        }
        if (c->bank_state == 1u) {
            if (c->mode == 3u) {
                *R(e, 8) &= 0xDFu;
            }
            if (pan_alt(c)) {
                rec(e, 0x7D, 0x7E, 0x7F, 0x80);
            } else {
                rec(e, 0x73, 0x74, 0x75, 0x76);
            }
        } else if (c->bank_state == 2u) {
            if (c->mode == 3u) {
                *R(e, 8) |= 0x20u;
            }
            if (pan_alt(c)) {
                rec(e, 0x82, 0x83, 0x84, 0x85);
            } else {
                rec(e, 0x78, 0x79, 0x7A, 0x7B);
            }
        }
    }
    if (p[3] & 0x01u) { /* FLIP */
        c->flip = c->flip == 0;
        c->flip_timer = 200;
        if (c->mode == 10u && c->flip != 0) {
            send4(e, e->t[0], e->t[1], (uint8_t)(e->t[2] + 1u), e->t[3]);
        } else {
            rec(e, 0, 1, 2, 3);
        }
    }
    if (c->flip_timer != 0) {
        c->flip_timer--;
    }
    if (p[0] & 0x01u) {
        rec(e, 5, 6, 7, 8);
    }
    if (p[0] & 0x02u) {
        rec(e, 10, 11, 12, 13);
    }
    if (p[0] & 0x10u) { /* REWIND */
        if (c->mode == 11u) {
            *R(e, 0) |= 0x80u;
        }
        rec(e, 0x0F, 0x10, 0x11, 0x12);
    }
    if (p[0] & 0x20u) { /* FF */
        if (c->mode == 11u) {
            *R(e, 0) |= 0x20u;
        }
        rec(e, 0x14, 0x15, 0x16, 0x17);
    }
    if (p[0] & 0x40u) {
        rec(e, 0x19, 0x1A, 0x1B, 0x1C);
    }
    if (p[0] & 0x80u) {
        rec(e, 0x1E, 0x1F, 0x20, 0x21);
    }
    if (p[1] & 0x02u) {
        rec(e, 0x23, 0x24, 0x25, 0x26);
    }
    if (p[1] & 0x01u) {
        rec(e, 0x28, 0x29, 0x2A, 0x2B);
    }
    if (p[1] & 0x40u) {
        trans_press(e);
    }
    if (p[2] & 0x01u) {
        octave_down_press(e);
    }
    if (p[1] & 0x80u) {
        octave_up_press(e);
    }
    /* Channel < */
    if (c->master_held == 0) {
        if ((p[1] & 0x10u) && c->master_view == 0) {
            *R(e, 1) |= 0x10u;
            if (c->track > 1u) {
                c->track--;
            }
            display_number_logged(e->d, c->track);
            if (channel_alt_mode(c)) {
                if (c->channel_alt > 1u) {
                    c->channel_alt--;
                }
            } else if (c->channel < 2u) {
                if (c->channel == 1u) {
                    c->channel = 8;
                    send4(e, e->t[0x2D], e->t[0x2E], 0x2E, 0x7F);
                    send4(e, e->t[0x2D], e->t[0x2E], 0x2E, 0);
                    e->action(BUTTONS_ACTION_DELAY, 200);
                    rec_ch(e, 0x2D, 0x2E, 0x2F, 0x30, 0);
                }
            } else {
                c->channel--;
                rec_ch(e, 0x2D, 0x2E, 0x2F, 0x30, 0);
            }
        }
    } else if (p[1] & 0x10u) {
        *R(e, 1) |= 0x10u;
        send4(e, 0x19, 0x90, 0x30, 0x7F);
    }
    if ((p[2] & 0x02u) && c->master_view == 0) {
        rec_ch(e, 0x32, 0x33, 0x34, 0x35, -1);
    }
    /* Channel > */
    if (c->master_held == 0) {
        if ((p[1] & 0x04u) && c->master_view == 0) {
            *R(e, 1) |= 4u;
            if (c->track < 8u) {
                c->track++;
            }
            display_number_logged(e->d, c->track);
            if (channel_alt_mode(c)) {
                if (c->channel_alt < 8u) {
                    c->channel_alt++;
                }
            } else if (c->channel < 8u) {
                c->channel++;
                rec_ch(e, 0x37, 0x38, 0x39, 0x3A, 0);
            } else if (c->channel == 8u) {
                c->channel = 1;
                send4(e, e->t[0x37], e->t[0x38], 0x2F, 0x7F);
                send4(e, e->t[0x37], e->t[0x38], 0x2F, 0);
                e->action(BUTTONS_ACTION_DELAY, 200);
                rec_ch(e, 0x37, 0x38, 0x39, 0x3A, 0);
            }
        }
    } else if (p[1] & 0x04u) {
        *R(e, 1) |= 4u;
        send4(e, 0x19, 0x90, 0x31, 0x7F);
    }
    if ((p[2] & 0x04u) && c->master_view == 0) {
        rec_ch(e, 0x3C, 0x3D, 0x3E, 0x3F, -1);
    }
    if ((p[1] & 0x20u) && c->master_view == 0) { /* Bank < */
        *R(e, 1) |= 0x20u;
        if (c->bank > 1u) {
            c->bank--;
        }
        rec(e, 0x41, 0x42, 0x43, 0x44);
        if (c->bank_timer < 10u) {
            c->bank_timer = 0x14;
        }
    }
    bank_timer(e);
    if ((p[2] & 0x08u) && c->master_view == 0) {
        rec_ch(e, 0x46, 0x47, 0x48, 0x49, -1);
    }
    if ((p[1] & 0x08u) && c->master_view == 0) { /* Bank > */
        *R(e, 1) |= 8u;
        if (c->bank < 0x10u) {
            c->bank++;
        }
        rec(e, 0x4B, 0x4C, 0x4D, 0x4E);
        if (c->bank_timer < 10u) {
            c->bank_timer = 0x14;
        }
    }
    if (p[2] & 0x10u) { /* MASTER */
        c->master_held = 1;
        *R(e, 5) |= 0x10u;
        c->master_pending++;
        if (c->master_pending == 2u) {
            c->master_pending = 0;
        }
    }
    if (p[2] & 0x80u) { /* encoder push */
        if (c->jog == 0) {
            rec_ch(e, 0x50, 0x51, 0x52, 0x53, -1);
        } else {
            send4(e, 0x19, 0x90, 0x65, 0x7F);
        }
    }

    /* releases */
    if (r[2] & 0x40u) {
        if (c->bank_state == 1u) {
            if (pan_alt(c)) {
                rec(e, 0x7D, 0x7E, 0x7F, 0x81);
            } else {
                rec(e, 0x73, 0x74, 0x75, 0x77);
            }
        } else if (c->bank_state == 2u) {
            if (pan_alt(c)) {
                rec(e, 0x82, 0x83, 0x84, 0x86);
            } else {
                rec(e, 0x78, 0x79, 0x7A, 0x7C);
            }
        }
    }
    if (r[3] & 0x01u) {
        if (c->mode == 10u && c->flip != 0) {
            send4(e, e->t[0], e->t[1], (uint8_t)(e->t[2] + 1u), e->t[4]);
        } else {
            rec(e, 0, 1, 2, 4);
        }
    }
    if (r[0] & 0x01u) {
        rec(e, 5, 6, 7, 9);
    }
    if (r[0] & 0x02u) {
        rec(e, 10, 11, 12, 14);
    }
    if (r[0] & 0x10u) {
        if (c->mode == 11u) {
            *R(e, 0) &= 0xEFu; /* stock: the press set 0x80 */
        }
        rec(e, 0x0F, 0x10, 0x11, 0x13);
    }
    if (r[0] & 0x20u) {
        if (c->mode == 11u) {
            *R(e, 0) &= 0xDFu;
        }
        rec(e, 0x14, 0x15, 0x16, 0x18);
    }
    if (r[0] & 0x40u) {
        rec(e, 0x19, 0x1A, 0x1B, 0x1D);
    }
    if (r[0] & 0x80u) {
        rec(e, 0x1E, 0x1F, 0x20, 0x22);
    }
    if (r[1] & 0x02u) {
        rec(e, 0x23, 0x24, 0x25, 0x2C); /* stock: [0x2C], not [0x27] */
    }
    if (r[1] & 0x01u) {
        rec(e, 0x28, 0x29, 0x2A, 0x2C);
    }
    if (r[2] & 0x01u) {
        octave_down_release(e);
    }
    if (r[1] & 0x80u) {
        octave_up_release(e);
    }
    if (c->master_held == 0) {
        if ((r[1] & 0x10u) && c->master_view == 0) {
            *R(e, 1) &= 0xEFu;
            program_jog_off(e);
            rec_ch(e, 0x2D, 0x2E, 0x2F, 0x31, 0);
        }
    } else if (r[1] & 0x10u) {
        c->master_used = 1;
        *R(e, 1) &= 0xEFu;
        send4(e, 0x19, 0x90, 0x30, 0);
    }
    if ((r[2] & 0x02u) && c->master_view == 0) {
        rec_ch(e, 0x32, 0x33, 0x34, 0x36, -1);
    }
    if (c->master_held == 0) {
        if ((r[1] & 0x04u) && c->master_view == 0) {
            *R(e, 1) &= 0xFBu;
            program_jog_off(e);
            rec_ch(e, 0x37, 0x38, 0x39, 0x3B, 0);
        }
    } else if (r[1] & 0x04u) {
        c->master_used = 1;
        *R(e, 1) &= 0xFBu;
        send4(e, 0x19, 0x90, 0x31, 0);
    }
    if ((r[2] & 0x04u) && c->master_view == 0) {
        rec_ch(e, 0x3C, 0x3D, 0x3E, 0x40, -1);
    }
    if ((r[1] & 0x20u) && c->master_view == 0) {
        *R(e, 1) &= 0xDFu;
        program_jog_off(e);
        rec(e, 0x41, 0x42, 0x43, 0x45);
    }
    if ((r[2] & 0x08u) && c->master_view == 0) {
        rec_ch(e, 0x46, 0x47, 0x48, 0x4A, -1);
    }
    if ((r[1] & 0x08u) && c->master_view == 0) {
        *R(e, 1) &= 0xF7u;
        program_jog_off(e);
        rec(e, 0x4B, 0x4C, 0x4D, 0x4F);
    }
    if (r[2] & 0x10u) { /* MASTER released */
        if (c->master_pending == 1u) {
            master_view_on(e);
        } else {
            master_view_off(e);
        }
        c->master_held = 0;
        if (c->master_used == 1u) {
            c->master_pending++;
            if (c->master_pending == 2u) {
                c->master_pending = 0;
            }
            if (c->master_pending == 1u) {
                master_view_on(e);
            } else {
                master_view_off(e);
            }
            c->master_used = 0;
        }
        display_number(e->d, c->channel);
    }
    if (r[2] & 0x80u) {
        if (c->jog == 0) {
            rec_ch(e, 0x50, 0x51, 0x52, 0x54, -1);
        } else {
            send4(e, 0x19, 0x90, 0x65, 0);
        }
    }
}

/* --- mode 7, User Defined, stock 0x0800F4CA ----------------------------- */

static void user_defined(const env *e)
{
    buttons_ctx *c = e->c;
    const uint8_t *p = e->p, *r = e->r;

    if (p[0] & 0x04u) {
        jog_press(e);
    }
    jog_timeout(e);
    if (p[0] & 0x08u) {
        program_press(e, 0);
    }
    if (p[2] & 0x40u) {
        c->bank_state++;
        if (c->bank_state == 3u) {
            c->bank_state = 1;
        }
        if (c->bank_state == 1u) {
            rec(e, 0x73, 0x74, 0x75, 0x76);
        } else if (c->bank_state == 2u) {
            rec(e, 0x78, 0x79, 0x7A, 0x7B);
        }
    }
    if (p[3] & 0x01u) {
        c->flip = (uint8_t)~c->flip;
        c->flip_timer = 200;
        rec(e, 0, 1, 2, 3);
    }
    if (c->flip_timer != 0) {
        c->flip_timer--;
    }
    if (p[0] & 0x01u) {
        rec(e, 5, 6, 7, 8);
    }
    if (p[0] & 0x02u) {
        rec(e, 10, 11, 12, 13);
    }
    if (p[0] & 0x10u) {
        rec(e, 0x0F, 0x10, 0x11, 0x12);
    }
    if (p[0] & 0x20u) {
        rec(e, 0x14, 0x15, 0x16, 0x17);
    }
    if (p[0] & 0x40u) {
        rec(e, 0x19, 0x1A, 0x1B, 0x1C);
    }
    if (p[0] & 0x80u) {
        rec(e, 0x1E, 0x1F, 0x20, 0x21);
    }
    if (p[1] & 0x02u) {
        rec(e, 0x23, 0x24, 0x25, 0x26);
    }
    if (p[1] & 0x01u) {
        rec(e, 0x28, 0x29, 0x2A, 0x2B);
    }
    if (p[1] & 0x40u) {
        trans_press(e);
    }
    if (p[2] & 0x01u) {
        octave_down_press(e);
    }
    if (p[1] & 0x80u) {
        octave_up_press(e);
    }
    if (p[1] & 0x10u) {
        rec(e, 0x2D, 0x2E, 0x2F, 0x30);
    }
    if ((p[2] & 0x02u) && c->master_view == 0) {
        rec_ch(e, 0x32, 0x33, 0x34, 0x35, -1);
    }
    if (p[1] & 0x04u) {
        rec(e, 0x37, 0x38, 0x39, 0x3A);
    }
    if ((p[2] & 0x04u) && c->master_view == 0) {
        rec_ch(e, 0x3C, 0x3D, 0x3E, 0x3F, -1);
    }
    if (p[1] & 0x20u) {
        rec(e, 0x41, 0x42, 0x43, 0x44);
    }
    bank_timer(e);
    if ((p[2] & 0x08u) && c->master_view == 0) {
        rec_ch(e, 0x46, 0x47, 0x48, 0x49, -1);
    }
    if (p[1] & 0x08u) {
        rec(e, 0x4B, 0x4C, 0x4D, 0x4E);
    }
    if (p[2] & 0x10u) {
        c->master_view = (uint8_t)~c->master_view;
        if (c->master_view == 0) {
            master_view_off(e);
        } else {
            master_view_on(e);
        }
        display_number(e->d, c->channel);
    }
    if (p[2] & 0x80u) {
        if (c->jog == 0) {
            rec_ch(e, 0x50, 0x51, 0x52, 0x53, -1);
        } else {
            send4(e, 0x19, 0x90, 0x65, 0x7F);
        }
    }

    if (r[2] & 0x40u) {
        if (c->bank_state == 1u) {
            rec(e, 0x73, 0x74, 0x75, 0x77);
        } else if (c->bank_state == 2u) {
            rec(e, 0x78, 0x79, 0x7A, 0x7C);
        }
    }
    if (r[3] & 0x01u) {
        rec(e, 0, 1, 2, 4);
    }
    if (r[0] & 0x01u) {
        rec(e, 5, 6, 7, 9);
    }
    if (r[0] & 0x02u) {
        rec(e, 10, 11, 12, 14);
    }
    if (r[0] & 0x10u) {
        rec(e, 0x0F, 0x10, 0x11, 0x13);
    }
    if (r[0] & 0x20u) {
        rec(e, 0x14, 0x15, 0x16, 0x18);
    }
    if (r[0] & 0x40u) {
        rec(e, 0x19, 0x1A, 0x1B, 0x1D);
    }
    if (r[0] & 0x80u) {
        rec(e, 0x1E, 0x1F, 0x20, 0x22);
    }
    if (r[1] & 0x02u) {
        rec(e, 0x23, 0x24, 0x25, 0x27);
    }
    if (r[1] & 0x01u) {
        rec(e, 0x28, 0x29, 0x2A, 0x2C);
    }
    if (r[2] & 0x01u) {
        octave_down_release(e);
    }
    if (r[1] & 0x80u) {
        octave_up_release(e);
    }
    if (r[1] & 0x10u) {
        rec(e, 0x2D, 0x2E, 0x2F, 0x31);
    }
    if ((r[2] & 0x02u) && c->master_view == 0) {
        rec_ch(e, 0x32, 0x33, 0x34, 0x36, -1);
    }
    if (r[1] & 0x04u) {
        rec(e, 0x37, 0x38, 0x39, 0x3B);
    }
    if ((r[2] & 0x04u) && c->master_view == 0) {
        rec_ch(e, 0x3C, 0x3D, 0x3E, 0x40, -1);
    }
    if (r[1] & 0x20u) {
        rec(e, 0x41, 0x42, 0x43, 0x45);
    }
    if ((r[2] & 0x08u) && c->master_view == 0) {
        rec_ch(e, 0x46, 0x47, 0x48, 0x4A, -1);
    }
    if (r[1] & 0x08u) {
        rec(e, 0x4B, 0x4C, 0x4D, 0x4F);
    }
    if (r[2] & 0x80u) {
        if (c->jog != 0) {
            send4(e, 0x19, 0x90, 0x65, 0);
        } else {
            rec_ch(e, 0x50, 0x51, 0x52, 0x54, -1);
        }
    }
}

/* --- mode 6, HUI, stock 0x0800D1EA --------------------------------------- */

static void hui(const env *e)
{
    buttons_ctx *c = e->c;
    const uint8_t *p = e->p, *r = e->r;

    if (p[0] & 0x04u) { /* JOG */
        *R(e, 0) |= 4u;
        hui2(e, 0x72, 0);
        hui2(e, 0x60, 0);
    }
    if (p[0] & 0x08u) {
        program_press(e, 1);
    }
    if (p[2] & 0x40u) {
        c->bank_state++;
        if (c->bank_state == 3u) {
            c->bank_state = 1;
        }
        if (c->bank_state == 1u) {
            hui2(e, 0x96, 0);
        } else if (c->bank_state == 2u) {
            hui2(e, 0x9C, 0);
        }
    }
    if (p[3] & 0x01u) {
        hui2(e, 0x00, 0);
    }
    if (p[0] & 0x01u) {
        hui2(e, 0x06, 0);
        hui2(e, 0x60, 0);
    }
    if (p[0] & 0x02u) {
        hui2(e, 0x0C, 0);
        hui2(e, 0x60, 0);
    }
    if (p[0] & 0x10u) {
        hui2(e, 0x12, 0);
    }
    if (p[0] & 0x20u) {
        hui2(e, 0x18, 0);
    }
    if (p[0] & 0x40u) {
        hui2(e, 0x1E, 0);
    }
    if (p[0] & 0x80u) {
        hui2(e, 0x24, 0);
    }
    if (p[1] & 0x02u) {
        hui2(e, 0x2A, 0);
    }
    if (p[1] & 0x01u) {
        hui2(e, 0x30, 0);
    }
    if (p[1] & 0x40u) {
        trans_press(e);
    }
    if (p[2] & 0x01u) {
        octave_down_press(e);
    }
    if (p[1] & 0x80u) {
        octave_up_press(e);
    }
    if (p[1] & 0x10u) {
        *R(e, 1) |= 0x10u;
        if (c->channel > 1u) {
            c->channel--;
        }
        hui2(e, 0x36, 0);
    }
    if (p[2] & 0x02u) {
        hui2(e, 0x3C, 0);
    }
    if (p[1] & 0x04u) {
        *R(e, 1) |= 4u;
        if (c->channel < 8u) {
            c->channel++;
        }
        hui2(e, 0x42, 0);
    }
    if (p[2] & 0x04u) {
        hui2(e, 0x48, 0);
    }
    if (p[1] & 0x20u) {
        *R(e, 1) |= 0x20u;
        hui2(e, 0x4E, 0);
    }
    if (p[2] & 0x08u) {
        hui2(e, 0x54, 0);
    }
    if (p[1] & 0x08u) {
        *R(e, 1) |= 8u;
        hui2(e, 0x5A, 0);
    }
    if (p[2] & 0x10u) {
        c->master_view = (uint8_t)~c->master_view;
        if (c->master_view == 0) {
            hui2(e, 0x8A, 0);
        } else {
            hui2(e, 0x84, 0);
        }
    }
    if (p[2] & 0x80u) {
        hui2(e, 0x60, 0);
    }

    if (r[0] & 0x04u) {
        *R(e, 0) &= 0xFBu;
        hui2(e, 0x72, 1);
        hui2(e, 0x60, 1);
    }
    if (r[2] & 0x40u) {
        if (c->bank_state == 1u) {
            *R(e, 8) &= 0xDFu;
            hui2(e, 0x96, 1);
        } else if (c->bank_state == 2u) {
            *R(e, 8) |= 0x20u;
            hui2(e, 0x9C, 1);
        }
    }
    if (r[0] & 0x01u) {
        hui2(e, 0x06, 1);
        hui2(e, 0x60, 1);
    }
    if (r[0] & 0x02u) {
        hui2(e, 0x0C, 1);
        hui2(e, 0x60, 1);
    }
    if (r[0] & 0x10u) {
        hui2(e, 0x12, 1);
    }
    if (r[0] & 0x20u) {
        hui2(e, 0x18, 1);
    }
    if (r[0] & 0x40u) {
        hui2(e, 0x1E, 1);
    }
    if (r[0] & 0x80u) {
        hui2(e, 0x24, 1);
    }
    if (r[1] & 0x02u) {
        hui2(e, 0x2A, 1);
    }
    if (r[1] & 0x01u) {
        hui2(e, 0x30, 1);
    }
    if (r[2] & 0x01u) {
        octave_down_release(e);
    }
    if (r[1] & 0x80u) {
        octave_up_release(e);
    }
    if (r[1] & 0x10u) {
        *R(e, 1) &= 0xEFu;
        hui2(e, 0x36, 1);
    }
    if (r[2] & 0x02u) {
        hui2(e, 0x3C, 1);
    }
    if (r[1] & 0x04u) {
        *R(e, 1) &= 0xFBu;
        hui2(e, 0x42, 1);
    }
    if (r[2] & 0x04u) {
        hui2(e, 0x48, 1);
    }
    if (r[1] & 0x20u) {
        *R(e, 1) &= 0xDFu;
        hui2(e, 0x4E, 1);
    }
    if (r[2] & 0x08u) {
        hui2(e, 0x54, 1);
    }
    if (r[1] & 0x08u) {
        *R(e, 1) &= 0xF7u;
        hui2(e, 0x5A, 1);
    }
    if (r[2] & 0x10u) {
        if (c->master_view == 0) {
            hui2(e, 0x8A, 1);
        } else {
            /* stock: the first packet from the 0x7E record, the second
             * from 0x84 */
            const uint8_t *h = e->h;
            send4(e, h[0x7E], h[0x7F], h[0x80], h[0x81]);
            send4(e, h[0x84], h[0x85], h[0x88], (uint8_t)(h[0x89] & 0x0Fu));
        }
    }
    if (r[2] & 0x80u) {
        hui2(e, 0x60, 1);
    }
}

void buttons_transpose(buttons_ctx *c, panel_buttons *b, const uint8_t armed[11])
{
    for (unsigned k = 0; k < 11u; k++) {
        for (unsigned n = 0; n < 8u; n++) {
            if (!(armed[k] & (1u << n)) || (b->pressed[1] & 0x40u) != 0x40u) {
                continue;
            }
            b->pressed[1] &= 0xBFu;
            if (k == 2u || k == 5u || k == 8u) {
                c->adj_add = (uint8_t)(1u + n);
            } else if (k == 1u || k == 4u || k == 7u || k == 10u) {
                c->adj_add = n == 7u ? 0 : (uint8_t)(5u + n);
            } else if (n < 3u) {
                c->adj_add = (uint8_t)(9u + n);
            } else if (n == 3u) {
                c->adj_add = 0;
            } else {
                c->adj_add = (uint8_t)(n - 3u);
            }
        }
    }
}

void buttons_step(buttons_ctx *c, const panel_buttons *b, const uint8_t *table, const uint8_t *hui_table,
                  display_state *d, buttons_send_fn send, buttons_action_fn action)
{
    const env e = {c, b->pressed, b->released, table, hui_table, d, send, action};
    if (c->mode == 6u) {
        hui(&e);
    } else if (c->mode == 7u) {
        user_defined(&e);
    } else {
        common(&e);
    }
}

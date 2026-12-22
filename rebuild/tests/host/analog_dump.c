/* Runs core/analog on a script from stdin (private differential check:
 * tools/oracle/analog_diff.py, against stock FUN_08015938, FUN_080135E4,
 * FUN_0800A780, FUN_080132F8 and FUN_08013D0C).
 *   reset                    analog_init; ctx, display, records, tables 0
 *   st HEX                   the analog state, in the order printed below;
 *                            both wheels count as seeded (F22)
 *   seed I R                 ignored here (analog_diff.py: stock's history
 *                            set as F22 seeds it)
 *   ctx MODE CH MV R7N R8N R7M R8M   (decimal) buttons_ctx fields
 *   dsp HEX                  r7 r8
 *   rec HEX                  wheel (10) and expression (6) records
 *   sus HEX                  sustain record (6)
 *   tab HEX / hui HEX        the active table (0x20000253) / 0x200002DA
 *   q IDX V...               readings queued for input IDX (0-3)
 *   t N                      N timer ticks
 *   W | X | F | S P R        wheels | expression | fader | sustain with
 *                            pressed / released row 2 (hex)
 *   red S0..S9               analog_reduce of ten samples (decimal)
 *   layout                   sizes and offsets (for device_core_diff.py)
 * After t, W, X, F, S: sends (8 hex digits each, or '-'), the readings left
 * per input (a reading the handler asked for with none queued prints '!'),
 * then the state: fader_index pitch pitch_before pitch_last mod mod_before
 * mod_last release(lo hi) expr expr_before expr_last pickup[16] r7 r8
 * r7_normal r8_normal r7_master r8_master (hex). The queues are cleared
 * after each step. */
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "analog.h"

static uint8_t table[0x90], hui[0xA8], records[16], sustain[6];
static char sends[512];
static uint8_t queue[4][16];
static unsigned qn[4], qpos[4];
static int underrun;

static void on_send(const uint8_t p[4])
{
    char b[16];
    snprintf(b, sizeof b, "%s%02x%02x%02x%02x", sends[0] ? "," : "", p[0], p[1], p[2], p[3]);
    strncat(sends, b, sizeof sends - strlen(sends) - 1);
}

static uint8_t on_read(uint8_t index)
{
    if (index > 3u || qpos[index] >= qn[index]) {
        underrun = 1;
        return 0;
    }
    return queue[index][qpos[index]++];
}

static void hexload(const char *s, uint8_t *dst, size_t n)
{
    for (size_t i = 0; i < n && s[0] && s[1] && s[0] != '\n'; i++, s += 2) {
        unsigned v;
        sscanf(s, "%2x", &v);
        dst[i] = (uint8_t)v;
    }
}

static void state_bytes(const analog_ctx *a, uint8_t out[28])
{
    const uint8_t s[] = {a->fader_index, a->pitch, a->pitch_before, a->pitch_last, a->mod, a->mod_before,
                         a->mod_last, (uint8_t)a->fader_release, (uint8_t)(a->fader_release >> 8), a->expr,
                         a->expr_before, a->expr_last};
    memcpy(out, s, sizeof s);
    memcpy(out + sizeof s, a->pickup, sizeof a->pickup);
}

static void print(const analog_ctx *a, const buttons_ctx *b, const display_state *d)
{
    uint8_t s[28];
    state_bytes(a, s);
    printf("%s ", sends[0] ? sends : "-");
    for (unsigned i = 0; i < 4; i++) {
        printf("%u", qn[i] - qpos[i]);
    }
    printf("%s ", underrun ? "!" : "");
    for (unsigned i = 0; i < sizeof s; i++) {
        printf("%02x", s[i]);
    }
    printf(" %02x%02x %02x%02x%02x%02x\n", d->r[7], d->r[8], b->r7_normal, b->r8_normal, b->r7_master,
           b->r8_master);
    sends[0] = 0;
    memset(qn, 0, sizeof qn);
    memset(qpos, 0, sizeof qpos);
    underrun = 0;
}

int main(void)
{
    analog_ctx a;
    buttons_ctx b;
    display_state d;
    analog_init(&a);
    memset(&b, 0, sizeof b);
    memset(&d, 0, sizeof d);
    char line[2048];
    while (fgets(line, sizeof line, stdin)) {
        unsigned v[10];
        if (strncmp(line, "layout", 6) == 0) {
            /* For device_core_diff.py, which writes the device build's
             * structures directly (natural alignment on both). */
            printf("%u %u %u %u %u %u %u %u %u %u %u %u %u %u %u\n", (unsigned)sizeof a,
                   (unsigned)offsetof(analog_ctx, fader_index), (unsigned)offsetof(analog_ctx, pitch),
                   (unsigned)offsetof(analog_ctx, mod), (unsigned)offsetof(analog_ctx, fader_release),
                   (unsigned)offsetof(analog_ctx, expr), (unsigned)offsetof(analog_ctx, pickup), (unsigned)sizeof b,
                   (unsigned)offsetof(buttons_ctx, mode), (unsigned)offsetof(buttons_ctx, channel),
                   (unsigned)offsetof(buttons_ctx, r7_normal), (unsigned)offsetof(buttons_ctx, master_view),
                   (unsigned)offsetof(panel_buttons, pressed), (unsigned)offsetof(panel_buttons, released),
                   (unsigned)offsetof(analog_ctx, pitch_seeded));
        } else if (strncmp(line, "reset", 5) == 0) {
            analog_init(&a);
            memset(&b, 0, sizeof b);
            memset(&d, 0, sizeof d);
            memset(records, 0, sizeof records);
            memset(sustain, 0, sizeof sustain);
            memset(table, 0, sizeof table);
            memset(hui, 0, sizeof hui);
        } else if (strncmp(line, "st ", 3) == 0) {
            uint8_t s[28];
            hexload(line + 3, s, sizeof s);
            a.fader_index = s[0];
            a.pitch = s[1];
            a.pitch_before = s[2];
            a.pitch_last = s[3];
            a.mod = s[4];
            a.mod_before = s[5];
            a.mod_last = s[6];
            a.fader_release = (uint16_t)(s[7] | s[8] << 8);
            a.expr = s[9];
            a.expr_before = s[10];
            a.expr_last = s[11];
            memcpy(a.pickup, s + 12, sizeof a.pickup);
            a.pitch_seeded = a.mod_seeded = 1;
        } else if (sscanf(line, "ctx %u %u %u %u %u %u %u", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6]) ==
                   7) {
            b.mode = (uint8_t)v[0];
            b.channel = (uint8_t)v[1];
            b.master_view = (uint8_t)v[2];
            b.r7_normal = (uint8_t)v[3];
            b.r8_normal = (uint8_t)v[4];
            b.r7_master = (uint8_t)v[5];
            b.r8_master = (uint8_t)v[6];
        } else if (strncmp(line, "dsp ", 4) == 0) {
            hexload(line + 4, &d.r[7], 2);
        } else if (strncmp(line, "rec ", 4) == 0) {
            hexload(line + 4, records, sizeof records);
        } else if (strncmp(line, "sus ", 4) == 0) {
            hexload(line + 4, sustain, sizeof sustain);
        } else if (strncmp(line, "tab ", 4) == 0) {
            hexload(line + 4, table, sizeof table);
        } else if (strncmp(line, "hui ", 4) == 0) {
            hexload(line + 4, hui, sizeof hui);
        } else if (strncmp(line, "q ", 2) == 0) {
            char *s = line + 2;
            int n;
            unsigned idx, x;
            if (sscanf(s, "%u%n", &idx, &n) == 1 && idx < 4u) {
                s += n;
                while (qn[idx] < sizeof queue[0] && sscanf(s, "%u%n", &x, &n) == 1) {
                    queue[idx][qn[idx]++] = (uint8_t)x;
                    s += n;
                }
            }
        } else if (sscanf(line, "t %u", &v[0]) == 1) {
            analog_ticks(&a, v[0]);
            print(&a, &b, &d);
        } else if (line[0] == 'W') {
            analog_wheels(&a, records, on_read, on_send);
            print(&a, &b, &d);
        } else if (line[0] == 'X') {
            analog_expression(&a, records + 10, on_read, on_send);
            print(&a, &b, &d);
        } else if (line[0] == 'F') {
            analog_fader(&a, &b, table, hui, &d, on_read, on_send);
            print(&a, &b, &d);
        } else if (sscanf(line, "S %x %x", &v[0], &v[1]) == 2) {
            panel_buttons p;
            memset(&p, 0, sizeof p);
            p.pressed[2] = (uint8_t)v[0];
            p.released[2] = (uint8_t)v[1];
            analog_sustain(sustain, &p, on_send);
            print(&a, &b, &d);
        } else if (sscanf(line, "red %u %u %u %u %u %u %u %u %u %u", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5],
                          &v[6], &v[7], &v[8], &v[9]) == 10) {
            uint16_t s[ANALOG_CONVERSIONS];
            for (unsigned i = 0; i < ANALOG_CONVERSIONS; i++) {
                s[i] = (uint16_t)v[i];
            }
            printf("%u\n", analog_reduce(s));
        }
    }
    return 0;
}

/* Runs core/buttons (with core/panel's button update and core/display) on a
 * script from stdin (private differential check: tools/oracle/buttons_diff.py,
 * against stock FUN_08009DD8 + FUN_0800B64C).
 *   reset          panel state, ctx, display, armed bytes to 0
 *   layout         prints sizeof(buttons_ctx) (the oracle checks its field list)
 *   ctx HEX        buttons_ctx, byte by byte (field order = buttons.h)
 *   tab HEX        the active table (0x20000253)
 *   hui HEX        the HUI records (0x200002DA)
 *   dsp HEX        r0..r8, logged_prev (0x200001BB), logged (0x200001BC)
 *   arm HEX        the 11 armed bytes (0x20001171)
 *   b R0 R1 R2 R3  one scan (row reads, hex), buttons_transpose, buttons_step
 * After each "b": the events (packets as 8 hex digits, "D<arg>" for a delay,
 * "M" for the channel menu; comma-separated, or '-'), then the ctx (hex),
 * the display as for "dsp" (hex), and pressed row 1 after the transpose. */
#include <stdio.h>
#include <string.h>

#include "buttons.h"

static uint8_t table[0x87], hui[0xA2], armed[11];
static char events[1024];

static void add(const char *s)
{
    if (events[0]) {
        strncat(events, ",", sizeof events - strlen(events) - 1);
    }
    strncat(events, s, sizeof events - strlen(events) - 1);
}

static void on_send(const uint8_t p[4])
{
    char b[16];
    snprintf(b, sizeof b, "%02x%02x%02x%02x", p[0], p[1], p[2], p[3]);
    add(b);
}

static void on_action(buttons_action a, uint16_t arg)
{
    char b[16];
    if (a == BUTTONS_ACTION_DELAY) {
        snprintf(b, sizeof b, "D%u", arg);
    } else {
        snprintf(b, sizeof b, "M");
    }
    add(b);
}

static void hexload(const char *s, uint8_t *dst, size_t n)
{
    for (size_t i = 0; i < n && s[0] && s[1] && s[0] != '\n'; i++, s += 2) {
        unsigned v;
        sscanf(s, "%2x", &v);
        dst[i] = (uint8_t)v;
    }
}

static void dsp_load(display_state *d, const uint8_t v[11])
{
    memcpy(d->r, v, 9);
    d->logged_prev = v[9];
    d->logged = v[10];
}

static void print_hex(const uint8_t *v, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        printf("%02x", v[i]);
    }
}

int main(void)
{
    panel_buttons pb;
    buttons_ctx c;
    display_state d;
    memset(&c, 0, sizeof c);
    memset(&d, 0, sizeof d);
    panel_buttons_init(&pb);
    char line[1024];
    while (fgets(line, sizeof line, stdin)) {
        unsigned v[4];
        uint8_t buf[16];
        if (strncmp(line, "reset", 5) == 0) {
            panel_buttons_init(&pb);
            memset(&c, 0, sizeof c);
            memset(&d, 0, sizeof d);
            memset(armed, 0, sizeof armed);
        } else if (strncmp(line, "layout", 6) == 0) {
            printf("%u\n", (unsigned)sizeof(buttons_ctx));
        } else if (strncmp(line, "ctx ", 4) == 0) {
            hexload(line + 4, (uint8_t *)&c, sizeof c);
        } else if (strncmp(line, "tab ", 4) == 0) {
            hexload(line + 4, table, sizeof table);
        } else if (strncmp(line, "hui ", 4) == 0) {
            hexload(line + 4, hui, sizeof hui);
        } else if (strncmp(line, "dsp ", 4) == 0) {
            hexload(line + 4, buf, 11);
            dsp_load(&d, buf);
        } else if (strncmp(line, "arm ", 4) == 0) {
            hexload(line + 4, armed, sizeof armed);
        } else if (sscanf(line, "b %x %x %x %x", &v[0], &v[1], &v[2], &v[3]) == 4) {
            const uint8_t rows[PANEL_ROWS] = {(uint8_t)v[0], (uint8_t)v[1], (uint8_t)v[2], (uint8_t)v[3]};
            events[0] = 0;
            panel_buttons_update(&pb, rows);
            buttons_transpose(&c, &pb, armed);
            buttons_step(&c, &pb, table, hui, &d, on_send, on_action);
            printf("%s ", events[0] ? events : "-");
            print_hex((const uint8_t *)&c, sizeof c);
            printf(" ");
            print_hex(d.r, 9);
            printf("%02x%02x %02x\n", d.logged_prev, d.logged, pb.pressed[1]);
        }
    }
    return 0;
}

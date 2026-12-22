/* Runs core/encoder (with core/panel's encoder update and core/display) on a
 * script from stdin (private differential check: tools/oracle/encoder_diff.py,
 * against stock FUN_08008E7C).
 *   reset                                    encoder state, display, ctx to 0
 *   ctx MODE PM PROG JOG RING BANK CH CHALT LAST   (decimal)
 *   tab HEX                                  the active table (0x20000253), hex bytes
 *   hui HEX                                  the 0x200002DA table, hex bytes
 *   dsp HEX                                  r0..r8
 *   e A B NOW                                one scan + step
 * After each "e": sends (8 hex digits each, or '-'), then program ring
 * jog_timeout last dt, then r2..r6 (hex). */
#include <stdio.h>
#include <string.h>

#include "encoder.h"

static uint8_t table[0x90], hui[0x90];
static char sends[256];

static void on_send(const uint8_t p[4])
{
    char b[16];
    snprintf(b, sizeof b, "%s%02x%02x%02x%02x", sends[0] ? "," : "", p[0], p[1], p[2], p[3]);
    strncat(sends, b, sizeof sends - strlen(sends) - 1);
}

static void hexload(const char *s, uint8_t *dst, size_t n)
{
    for (size_t i = 0; i < n && s[0] && s[1] && s[0] != '\n'; i++, s += 2) {
        unsigned v;
        sscanf(s, "%2x", &v);
        dst[i] = (uint8_t)v;
    }
}

int main(void)
{
    panel_encoder e;
    encoder_ctx c;
    display_state d;
    memset(&c, 0, sizeof c);
    memset(&d, 0, sizeof d);
    panel_encoder_init(&e);
    char line[1024];
    while (fgets(line, sizeof line, stdin)) {
        unsigned v[9];
        if (strncmp(line, "reset", 5) == 0) {
            panel_encoder_init(&e);
            memset(&c, 0, sizeof c);
            memset(&d, 0, sizeof d);
        } else if (sscanf(line, "ctx %u %u %u %u %u %u %u %u %u", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5],
                          &v[6], &v[7], &v[8]) == 9) {
            c.mode = (uint8_t)v[0];
            c.program_mode = (uint8_t)v[1];
            c.program = (uint8_t)v[2];
            c.jog = (uint8_t)v[3];
            c.ring = (uint8_t)v[4];
            c.bank_state = (uint8_t)v[5];
            c.channel = (uint8_t)v[6];
            c.channel_alt = (uint8_t)v[7];
            c.last = (uint16_t)v[8];
        } else if (strncmp(line, "tab ", 4) == 0) {
            hexload(line + 4, table, sizeof table);
        } else if (strncmp(line, "hui ", 4) == 0) {
            hexload(line + 4, hui, sizeof hui);
        } else if (strncmp(line, "dsp ", 4) == 0) {
            hexload(line + 4, d.r, DISPLAY_REGS);
        } else if (sscanf(line, "e %u %u %u", &v[0], &v[1], &v[2]) == 3) {
            sends[0] = 0;
            panel_encoder_update(&e, (uint8_t)v[0], (uint8_t)v[1]);
            encoder_step(&c, &e, (uint16_t)v[2], table, hui, &d, on_send);
            printf("%s %u %u %u %u %u %02x%02x%02x%02x%02x\n", sends[0] ? sends : "-", c.program, c.ring,
                   c.jog_timeout, c.last, c.dt, d.r[2], d.r[3], d.r[4], d.r[5], d.r[6]);
        }
    }
    return 0;
}

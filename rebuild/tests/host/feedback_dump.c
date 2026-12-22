/* Runs core/feedback on a script from stdin (private differential check:
 * tools/oracle/feedback_diff.py, against stock FUN_08006960).
 *   reset          feedback_init with the current fixes; ctx, display, table,
 *                  pick-up values to 0
 *   fix HEX        the fixes bitmask (feedback.h), from the next reset on
 *   layout         prints sizeof(buttons_ctx) and FB_M_SIZE
 *   ctx HEX        buttons_ctx, byte by byte (field order = buttons.h)
 *   dsp HEX        r0..r8, logged_prev (0x200001BB), logged (0x200001BC)
 *   tab HEX        the active table (0x20000253, 0x87 bytes)
 *   pick HEX       the 16 pick-up values (0x20001EA6); F23's own buffer bytes
 *                  0x40-0x4F start equal to them (stock: the same memory)
 *   fbm HEX        m[] (0x20000398-0x200003A6)
 *   sx HEX         the SysEx buffer (0x20001E66, 0x40 bytes); F7's text model\n *                  starts equal to its bytes 0x32-0x34 (stock: the same memory)
 *   p HH B1 B2 B3  one packet (header, three bytes; hex)
 *   curve          prints the curve buffer, its index and the done flag
 * After each "p": the events (packets as 8 hex digits, "D<arg>" delay, "R"
 * refresh, "U" enter update, "S<mode>" mode select, "V" version request, "W"
 * save; comma-separated, or '-'), then ctx, display, m[], SysEx buffer,
 * pick-up values (hex), and F7's text model (hex, or '-' without F7). */
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "feedback.h"

static uint8_t table[0x87], pickup[16];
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

static void on_event(feedback_event e, uint8_t arg)
{
    char b[16];
    switch (e) {
    case FEEDBACK_EV_DELAY:
        snprintf(b, sizeof b, "D%u", arg);
        break;
    case FEEDBACK_EV_REFRESH:
        snprintf(b, sizeof b, "R");
        break;
    case FEEDBACK_EV_UPDATE:
        snprintf(b, sizeof b, "U");
        break;
    case FEEDBACK_EV_MODE_SELECT:
        snprintf(b, sizeof b, "S%u", arg);
        break;
    case FEEDBACK_EV_VERSION:
        snprintf(b, sizeof b, "V");
        break;
    case FEEDBACK_EV_STREAM_END:
        snprintf(b, sizeof b, "E");
        break;
    default:
        snprintf(b, sizeof b, "W");
        break;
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

static void print_hex(const uint8_t *v, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        printf("%02x", v[i]);
    }
}

int main(void)
{
    static feedback_ctx f;
    buttons_ctx c;
    display_state d;
    uint32_t fixes = 0;
    feedback_init(&f, fixes);
    memset(&c, 0, sizeof c);
    memset(&d, 0, sizeof d);
    char line[1024];
    while (fgets(line, sizeof line, stdin)) {
        unsigned v[4];
        uint8_t buf[16];
        if (strncmp(line, "reset", 5) == 0) {
            feedback_init(&f, fixes);
            memset(&c, 0, sizeof c);
            memset(&d, 0, sizeof d);
            memset(table, 0, sizeof table);
            memset(pickup, 0, sizeof pickup);
        } else if (sscanf(line, "fix %x", &v[0]) == 1) {
            fixes = v[0];
        } else if (strncmp(line, "layout", 6) == 0) {
            printf("%u %u\n", (unsigned)sizeof(buttons_ctx), (unsigned)FB_M_SIZE);
        } else if (strncmp(line, "offsets", 7) == 0) { /* for device_core_diff.py */
            printf("%u %u %u %u %u %u %u %u %u\n", (unsigned)offsetof(feedback_ctx, sysex),
                   (unsigned)offsetof(feedback_ctx, sysex_ext), (unsigned)offsetof(feedback_ctx, pre),
                   (unsigned)offsetof(feedback_ctx, text), (unsigned)offsetof(feedback_ctx, curve),
                   (unsigned)offsetof(feedback_ctx, curve_index), (unsigned)offsetof(feedback_ctx, curve_done),
                   (unsigned)offsetof(feedback_ctx, fixes), (unsigned)sizeof(feedback_ctx));
        } else if (strncmp(line, "ctx ", 4) == 0) {
            hexload(line + 4, (uint8_t *)&c, sizeof c);
        } else if (strncmp(line, "dsp ", 4) == 0) {
            hexload(line + 4, buf, 11);
            memcpy(d.r, buf, 9);
            d.logged_prev = buf[9];
            d.logged = buf[10];
        } else if (strncmp(line, "tab ", 4) == 0) {
            hexload(line + 4, table, sizeof table);
        } else if (strncmp(line, "pick ", 5) == 0) {
            hexload(line + 5, pickup, sizeof pickup);
            memcpy(f.sysex_ext, pickup, sizeof pickup);
        } else if (strncmp(line, "fbm ", 4) == 0) {
            hexload(line + 4, f.m, sizeof f.m);
        } else if (strncmp(line, "sx ", 3) == 0) {
            hexload(line + 3, f.sysex, sizeof f.sysex);
            memcpy(f.text, &f.sysex[0x32], sizeof f.text); /* F7's text starts as stock's */
        } else if (strncmp(line, "curve", 5) == 0) {
            print_hex(f.curve, sizeof f.curve);
            printf(" %04x %02x\n", f.curve_index, f.curve_done);
        } else if (sscanf(line, "p %x %x %x %x", &v[0], &v[1], &v[2], &v[3]) == 4) {
            const uint8_t pk[4] = {(uint8_t)v[0], (uint8_t)v[1], (uint8_t)v[2], (uint8_t)v[3]};
            events[0] = 0;
            feedback_packet(&f, &c, &d, pickup, table, pk, on_send, on_event);
            printf("%s ", events[0] ? events : "-");
            print_hex((const uint8_t *)&c, sizeof c);
            printf(" ");
            print_hex(d.r, 9);
            printf("%02x%02x ", d.logged_prev, d.logged);
            print_hex(f.m, sizeof f.m);
            printf(" ");
            print_hex(f.sysex, sizeof f.sysex);
            printf(" ");
            print_hex(pickup, sizeof pickup);
            printf(" ");
            if (f.fixes & FEEDBACK_F7) {
                print_hex(f.text, sizeof f.text);
            } else {
                printf("-");
            }
            printf("\n");
        }
    }
    return 0;
}

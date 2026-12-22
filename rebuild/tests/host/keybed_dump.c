/* Runs core/keybed on a script from stdin, for the private differential
 * check against stock FUN_080109F8 (tools/oracle/keybed_diff.py):
 *   reset                        -> keybed_init
 *   debounce <ms>                -> keybed_set_debounce_ms (prints nothing)
 *   scan <tick> <22 hex bytes>   -> begin_scan; cur = bytes; end_scan;
 *                                   events with the tick; prints the events
 *                                   as "key:ticks ..." (hex), or "-" if none
 */
#include <stdio.h>
#include <string.h>

#include "keybed.h"

static keybed_state s;
static int n_out;

static void emit(uint8_t key, uint8_t ticks)
{
    printf("%s%02x:%02x", n_out++ ? " " : "", key, ticks);
}

int main(void)
{
    keybed_init(&s);
    char word[16];
    while (scanf("%15s", word) == 1) {
        if (strcmp(word, "reset") == 0) {
            keybed_init(&s);
        } else if (strcmp(word, "debounce") == 0) {
            unsigned ms;
            if (scanf("%u", &ms) != 1) {
                return 2;
            }
            keybed_set_debounce_ms(&s, (uint8_t)ms);
        } else if (strcmp(word, "scan") == 0) {
            unsigned tick;
            if (scanf("%u", &tick) != 1) {
                return 2;
            }
            keybed_begin_scan(&s);
            for (int i = 0; i < KEYBED_LINES; i++) {
                unsigned b;
                if (scanf("%x", &b) != 1) {
                    return 2;
                }
                s.cur[i] = (uint8_t)b;
            }
            keybed_end_scan(&s);
            volatile uint16_t t = (uint16_t)tick;
            n_out = 0;
            keybed_events(&s, &t, emit);
            printf(n_out ? "\n" : "-\n");
        } else {
            return 2;
        }
    }
    return 0;
}

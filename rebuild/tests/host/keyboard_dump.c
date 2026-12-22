/* Runs core/keyboard on a script from stdin, for the private differential
 * check against stock (tools/oracle/keyboard_diff.py):
 *   cfg <status> <octave> <transpose> <curve> <port> <adj_sub> <adj_add>
 *   ev <key> <ticks>          -> prints "hh hh hh hh", or "none" (no packet)
 * Numbers are decimal. */
#include <stdio.h>
#include <string.h>

#include "keyboard.h"

int main(void)
{
    keyboard_state k;
    keyboard_settings s = {0x90, 8, 8, 0, 0xF0};
    keyboard_init(&k, &s);
    char word[8];
    while (scanf("%7s", word) == 1) {
        if (strcmp(word, "cfg") == 0) {
            unsigned v[7];
            if (scanf("%u %u %u %u %u %u %u", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6]) != 7) {
                return 2;
            }
            keyboard_settings n = {(uint8_t)v[0], (uint8_t)v[1], (uint8_t)v[2], (uint8_t)v[3], (uint8_t)v[4]};
            keyboard_init(&k, &n);
            k.adj_sub = (uint8_t)v[5];
            k.adj_add = (uint8_t)v[6];
        } else if (strcmp(word, "ev") == 0) {
            unsigned key, ticks;
            if (scanf("%u %u", &key, &ticks) != 2) {
                return 2;
            }
            uint8_t p[4];
            if (keyboard_event(&k, (uint8_t)key, (uint8_t)ticks, p)) {
                printf("%02x %02x %02x %02x\n", p[0], p[1], p[2], p[3]);
            } else {
                printf("none\n");
            }
        } else {
            return 2;
        }
    }
    return 0;
}

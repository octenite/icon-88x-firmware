/* Runs core/panel on a script from stdin (private differential check:
 * tools/oracle/panel_diff.py, against stock FUN_080107B0 / FUN_08009C58).
 *   reset
 *   b R0 R1 R2 R3   (hex row reads) -> pressed released held state (4 bytes each, hex)
 *   e A B           (0/1 levels)    -> fall_a fall_b rise_a rise_b latch_a latch_b */
#include <stdio.h>
#include <string.h>

#include "panel.h"

static void hex4(const uint8_t *v)
{
    printf("%02x%02x%02x%02x", v[0], v[1], v[2], v[3]);
}

int main(void)
{
    panel_buttons b;
    panel_encoder e;
    panel_buttons_init(&b);
    panel_encoder_init(&e);
    char line[256];
    while (fgets(line, sizeof line, stdin)) {
        unsigned r[4];
        if (strncmp(line, "reset", 5) == 0) {
            panel_buttons_init(&b);
            panel_encoder_init(&e);
        } else if (sscanf(line, "b %x %x %x %x", &r[0], &r[1], &r[2], &r[3]) == 4) {
            const uint8_t rows[4] = {(uint8_t)r[0], (uint8_t)r[1], (uint8_t)r[2], (uint8_t)r[3]};
            panel_buttons_update(&b, rows);
            hex4(b.pressed);
            putchar(' ');
            hex4(b.released);
            putchar(' ');
            hex4(b.held);
            putchar(' ');
            hex4(b.state);
            putchar('\n');
        } else if (sscanf(line, "e %u %u", &r[0], &r[1]) == 2) {
            panel_encoder_update(&e, (uint8_t)r[0], (uint8_t)r[1]);
            printf("%u %u %u %u %u %u\n", e.fall_a, e.fall_b, e.rise_a, e.rise_b, e.latch_a, e.latch_b);
        }
    }
    return 0;
}

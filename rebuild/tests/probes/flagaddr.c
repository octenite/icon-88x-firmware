/* Guard probe: reads the update flag from ordinary code, outside the
 * flag-writer window. Only the window may name the flag page; the build must
 * fail. Never run. */
#include <stdint.h>

static volatile uint16_t sink;

int main(void)
{
    sink = *(volatile const uint16_t *)0x0803E800u;
    for (;;) {
    }
}

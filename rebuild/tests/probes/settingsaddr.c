/* Guard probe: reads the rebuild's settings sector from ordinary code,
 * outside the settings-writer window. Only the pinned window may name the
 * sector (DEBOUNCE-DESIGN DB5); the build must fail. Never run. */
#include <stdint.h>

static volatile uint16_t sink;

int main(void)
{
    sink = *(volatile const uint16_t *)0x0803C800u;
    for (;;) {
    }
}

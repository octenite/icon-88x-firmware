/* Guard probe: touches the flash controller (CTRL, writing only the lock
 * bit) with no unlock key anywhere. The image scan must find the controller
 * address and fail the build. Never run. */
#include <stdint.h>

int main(void)
{
    *(volatile uint32_t *)0x40022010u = 0x80u;
    for (;;) {
    }
}

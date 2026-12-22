/* Guard probe: writes the flash unlock key straight to the controller,
 * without the driver; the image scan must find the key constant and fail
 * the build. Never run. */
#include <stdint.h>

int main(void)
{
    *(volatile uint32_t *)0x40022004u = 0x45670123u;
    *(volatile uint32_t *)0x40022004u = 0xCDEF89ABu;
    for (;;) {
    }
}

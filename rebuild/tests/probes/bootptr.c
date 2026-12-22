/* Guard probe: calls the vendor bootloader's flash-unlock routine
 * (FUN_080019b8, REFERENCE.md) through a function pointer. The image scan
 * must find the pointer constant 0x080019b9 and fail the build. Never run. */
#include <stdint.h>

int main(void)
{
    ((void (*)(void))0x080019B9u)();
    for (;;) {
    }
}

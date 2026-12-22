/* Guard probe: builds flash unlock key 1 from immediates (movw/movt), so no
 * literal copy of it exists anywhere in the image. Only flash_guard.py's
 * movw/movt decoding can find it; the build must fail with "FORBIDDEN
 * CONSTANT built by movw/movt". The key goes to RAM, not to the controller,
 * so no other rule fires first. Never run. */
#include <stdint.h>

static volatile uint32_t sink;

int main(void)
{
    uint32_t key;
    __asm__ __volatile__("movw %0, #0x0123\n\tmovt %0, #0x4567" : "=r"(key));
    sink = key;
    for (;;) {
    }
}

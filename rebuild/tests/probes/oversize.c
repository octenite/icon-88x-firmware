/* Guard probe: 140,000 bytes of referenced constant data cannot fit the
 * 128 KiB FLASH region, so linking must fail with "region `FLASH'
 * overflowed". Never part of the firmware. */
#include <stdint.h>

const uint8_t probe_oversize_blob[140000] = {1};

int main(void)
{
    /* A volatile index keeps the whole array live through --gc-sections. */
    static volatile uint32_t index;
    static volatile uint8_t sink;
    for (;;) {
        sink = probe_oversize_blob[index];
    }
}

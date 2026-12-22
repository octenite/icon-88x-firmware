/* CRC-32 (zlib). On the device both functions sit in the loader's first
 * sector (section .boot_s0), because the self-check uses them before
 * anything else of the loader is trusted. The table is built at run time
 * into the caller's buffer (1 KB of stack or RAM), so no flash holds it. */
#include "crc32.h"

#ifdef BOOT_DEVICE
#define S0 __attribute__((section(".boot_s0")))
#else
#define S0
#endif

S0 void crc32_make_table(uint32_t t[256])
{
    for (uint32_t i = 0; i < 256u; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) {
            c = (c & 1u) ? (c >> 1) ^ 0xEDB88320u : c >> 1;
        }
        t[i] = c;
    }
}

S0 uint32_t crc32_update(const uint32_t t[256], uint32_t crc, const void *data, uint32_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    crc = ~crc;
    while (len--) {
        crc = t[(crc ^ *p++) & 0xFFu] ^ (crc >> 8);
    }
    return ~crc;
}

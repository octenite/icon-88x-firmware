/* CRC-32 as zlib computes it (reflected polynomial 0xEDB88320, initial and
 * final value 0xFFFFFFFF), so host tools check images with zlib.crc32.
 * crc32_update(crc32_update(0, a), b) == crc32 of a followed by b. */
#ifndef BOOT_CRC32_H
#define BOOT_CRC32_H

#include <stdint.h>

/* Fills t with the 256-entry table. */
void crc32_make_table(uint32_t t[256]);

uint32_t crc32_update(const uint32_t t[256], uint32_t crc, const void *data, uint32_t len);

#endif

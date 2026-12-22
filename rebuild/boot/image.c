#include "image.h"

#include <string.h>

#include "crc32.h"

static uint32_t table[256];
static bool table_ready;

uint32_t boot_crc32(uint32_t crc, const void *data, uint32_t len)
{
    if (!table_ready) {
        crc32_make_table(table);
        table_ready = true;
    }
    return crc32_update(table, crc, data, len);
}

uint32_t image_crc(const uint8_t *image, uint32_t len)
{
    const uint32_t f = (uint32_t)IMAGE_CRC_FIELD_OFFSET;
    if (len <= f + 4u) {
        return boot_crc32(0, image, len < f ? len : f);
    }
    uint32_t crc = boot_crc32(0, image, f);
    return boot_crc32(crc, image + f + 4u, len - f - 4u);
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

image_status image_check(const uint8_t *image, uint32_t max_len, uint32_t link_addr,
                         uint32_t kind, image_header *hdr_out)
{
    image_header h;
    if (max_len < BOOT_HEADER_OFFSET + sizeof h) {
        return IMAGE_BAD_LENGTH;
    }
    memcpy(&h, image + BOOT_HEADER_OFFSET, sizeof h);
    if (h.magic != IMAGE_MAGIC) {
        return IMAGE_BAD_MAGIC;
    }
    if (h.header_version != IMAGE_HEADER_VERSION || h.header_size != sizeof h || h.kind != kind) {
        return IMAGE_BAD_HEADER;
    }
    if (h.image_len < BOOT_HEADER_OFFSET + sizeof h || h.image_len > max_len || (h.image_len & 3u)) {
        return IMAGE_BAD_LENGTH;
    }
    if (h.link_addr != link_addr) {
        return IMAGE_BAD_LINK;
    }
    const uint32_t sp = rd32(image);
    const uint32_t pc = rd32(image + 4);
    if (sp < BOOT_RAM_BASE + 0x100u || sp > BOOT_RAM_END || (sp & 3u)) {
        return IMAGE_BAD_VECTORS;
    }
    if (!(pc & 1u) || (pc & ~1u) < link_addr + 8u || (pc & ~1u) >= link_addr + h.image_len) {
        return IMAGE_BAD_VECTORS;
    }
    if (image_crc(image, h.image_len) != h.image_crc) {
        return IMAGE_BAD_CRC;
    }
    if (hdr_out) {
        *hdr_out = h;
    }
    return IMAGE_OK;
}

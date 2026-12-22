/*
 * Image header and image check (plan 6.2). Pure C: the image is a byte
 * buffer and its link address a number, so the PC tests run the same code.
 *
 * Every image of ours (the loader and the application) carries a 64-byte
 * header at BOOT_HEADER_OFFSET. The CRC covers [0, image_len) except the
 * four bytes of image_crc itself. The packer (tools/boot_pack.py) fills in
 * image_len and image_crc after linking.
 */
#ifndef BOOT_IMAGE_H
#define BOOT_IMAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "boot_layout.h"

#define IMAGE_MAGIC 0x31484D49u /* "IMH1" */
#define IMAGE_HEADER_VERSION 1u
#define IMAGE_KIND_APP 1u
#define IMAGE_KIND_LOADER 2u
#define IMAGE_KIND_UNIFIED 3u /* the unified bootloader at 0x08000000 (UNIFIED-BOOTLOADER-DESIGN.md 2) */
#define IMAGE_FLAG_TRIAL 0x1u /* the image confirms itself (L2, plan 7.3) */

typedef struct {
    uint32_t magic;
    uint16_t header_version;
    uint16_t header_size;
    uint32_t kind;
    uint32_t link_addr;
    uint32_t image_len;
    uint32_t image_crc;
    uint8_t version[4]; /* as iMap reads it: v0 + v1/10 + v2/100 + v3/1000 */
    uint32_t flags;
    uint32_t reserved[8]; /* signature space (BD7): zero, not checked */
} image_header;

_Static_assert(sizeof(image_header) == 64, "image header is 64 bytes");

#define IMAGE_CRC_FIELD_OFFSET (BOOT_HEADER_OFFSET + offsetof(image_header, image_crc))

typedef enum {
    IMAGE_OK = 0,
    IMAGE_BAD_MAGIC,
    IMAGE_BAD_HEADER,
    IMAGE_BAD_LENGTH,
    IMAGE_BAD_LINK,
    IMAGE_BAD_VECTORS,
    IMAGE_BAD_CRC,
} image_status;

/*
 * Checks the image at `image` (readable for `max_len` bytes), which must be
 * linked to run at `link_addr` and be of `kind`. Returns IMAGE_OK only if
 * the header is ours and consistent, the length fits, the initial stack
 * pointer lies in RAM, the reset vector points into the image (Thumb), and
 * the CRC matches. Reads only. On IMAGE_OK, *hdr_out (if not NULL) receives
 * a copy of the header.
 */
image_status image_check(const uint8_t *image, uint32_t max_len, uint32_t link_addr,
                         uint32_t kind, image_header *hdr_out);

/* CRC of [0, len) of `image` with the image_crc field taken out. */
uint32_t image_crc(const uint8_t *image, uint32_t len);

/* Plain CRC-32 (zlib) continuing from crc, with the module's shared table. */
uint32_t boot_crc32(uint32_t crc, const void *data, uint32_t len);

#endif

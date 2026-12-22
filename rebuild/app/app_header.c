/* The image header of the application behind the loader (slot build only;
 * boot/image.h). image_len and image_crc are filled in by
 * tools/boot_pack.py app. The version is the one iMap is told (D6). */
#include "boot_layout.h"
#include "image.h"

__attribute__((section(".app_header"), used))
const image_header app_header = {
    .magic = IMAGE_MAGIC,
    .header_version = IMAGE_HEADER_VERSION,
    .header_size = sizeof(image_header),
    .kind = IMAGE_KIND_APP,
    .link_addr = BOOT_SLOT_A,
    .image_len = 0,
    .image_crc = 0,
    .version = {0x01, 0x00, 0x07, 0x00},
    .flags = IMAGE_FLAG_TRIAL, /* confirms itself after a version query (main.c) */
};

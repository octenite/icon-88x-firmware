/* Behind the chained loader: hand a request to the loader through the RAM
 * request cell and reset (research/BOOTLOADER-PLAN.md 7.5). No flash write:
 *   BOOT_REQ_VENDOR_UPDATE  iMap's enter-update request; the loader runs the
 *                           pinned flag writer, as stock would
 *   BOOT_REQ_UPDATE         the loader's own update mode (protocol v2) */
#ifndef APP_BOOT_REQUEST_H
#define APP_BOOT_REQUEST_H

#include "boot_cell.h"

void boot_request_reset(boot_request r) __attribute__((noreturn));

#endif

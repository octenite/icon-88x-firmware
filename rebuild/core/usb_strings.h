/*
 * USB string descriptors as stock 1.06 serves them (FIRMWARE-PLAN 3.2).
 *
 * Index 0 language IDs, 1 manufacturer, 2 product, 3 serial number,
 * 4 configuration, 5 interface (Artery stack order, read from stock's
 * handler table at .data 0x20000044). Other indices are unsupported.
 *
 * Serial number (FUN_0800B3A4): with w0, w1, w2 the unique-ID words at
 * 0x1FFFF7E8, +4, +8: hex8(w0 + w2) followed by the top four hex digits of
 * w1, upper case, as UTF-16LE. If w0 + w2 == 0 the descriptor keeps its
 * header 1A 03 and 24 zero bytes. Example: UID
 * 00112233 ABCD0000 01020304 gives "01132537ABCD".
 */
#ifndef CORE_USB_STRINGS_H
#define CORE_USB_STRINGS_H

#include <stddef.h>
#include <stdint.h>

#define USB_STRING_DESC_MAX 64 /* bytes; the longest stock string is 32 */

typedef struct {
    uint16_t buf[USB_STRING_DESC_MAX / 2]; /* descriptor, 16-bit aligned */
} usb_string_desc;

/* Fills d with the descriptor for index; returns its length in bytes, or 0
 * if stock does not serve that index. uid: the three unique-ID words. */
size_t usb_string_descriptor(uint8_t index, const uint32_t uid[3], usb_string_desc *d);

#endif

#include "usb_strings.h"

#include <string.h>

#include "stock_tables.h"

static size_t from_ascii(const char *s, usb_string_desc *d)
{
    uint8_t *b = (uint8_t *)d->buf;
    size_t n = strlen(s);
    b[0] = (uint8_t)(2 + 2 * n);
    b[1] = 0x03;
    for (size_t i = 0; i < n; i++) {
        b[2 + 2 * i] = (uint8_t)s[i];
        b[3 + 2 * i] = 0;
    }
    return 2 + 2 * n;
}

static void hex_digits(uint32_t value, int count, uint8_t *dst)
{
    /* Most significant digit first, upper case, each followed by 0x00
     * (FUN_0801552E). */
    for (int i = 0; i < count; i++) {
        uint8_t nib = (uint8_t)(value >> 28);
        dst[2 * i] = (uint8_t)(nib < 10 ? '0' + nib : 'A' + nib - 10);
        dst[2 * i + 1] = 0;
        value <<= 4;
    }
}

size_t usb_string_descriptor(uint8_t index, const uint32_t uid[3], usb_string_desc *d)
{
    memset(d, 0, sizeof *d);
    switch (index) {
    case 0:
        memcpy(d->buf, stock_usb_langid_desc, STOCK_USB_LANGID_DESC_SIZE);
        return STOCK_USB_LANGID_DESC_SIZE;
    case 1:
        return from_ascii(stock_usb_str_manufacturer, d);
    case 2:
        return from_ascii(stock_usb_str_product, d);
    case 3: {
        uint8_t *b = (uint8_t *)d->buf;
        b[0] = 0x1A;
        b[1] = 0x03;
        uint32_t sum = uid[0] + uid[2];
        if (sum != 0) {
            hex_digits(sum, 8, &b[2]);
            hex_digits(uid[1], 4, &b[18]);
        }
        return 0x1A;
    }
    case 4:
        return from_ascii(stock_usb_str_config, d);
    case 5:
        return from_ascii(stock_usb_str_interface, d);
    default:
        return 0;
    }
}

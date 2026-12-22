/* core/usb_strings against the bytes stock 1.06 serves. The UID, and so the
 * serial number, is a made-up one. */
#include "check.h"
#include "usb_strings.h"

static void expect(uint8_t index, const uint32_t uid[3], const uint8_t *want, size_t n)
{
    usb_string_desc d;
    size_t got = usb_string_descriptor(index, uid, &d);
    CHECK_EQ_INT(got, n);
    CHECK_MEM(d.buf, want, n);
}

int main(void)
{
    static const uint32_t unit[3] = {0x00112233, 0xABCD0000, 0x01020304};
    static const uint8_t s0[] = {0x04, 0x03, 0x09, 0x04};
    static const uint8_t s1[] = {0x0a, 0x03, 'i', 0, 'C', 0, 'O', 0, 'N', 0};
    static const uint8_t s2[] = {0x20, 0x03, 'i', 0, 'C', 0, 'O', 0, 'N', 0, ' ', 0, 'A', 0, 'r', 0, 't', 0,
                                 'i', 0, 's', 0, 't', 0, ' ', 0, '8', 0, '8', 0, 'X', 0};
    static const uint8_t s3[] = {0x1a, 0x03, '0', 0, '1', 0, '1', 0, '3', 0, '2', 0, '5', 0, '3', 0,
                                 '7', 0, 'A', 0, 'B', 0, 'C', 0, 'D', 0};
    static const uint8_t s4[] = {0x1a, 0x03, 'A', 0, 'u', 0, 'd', 0, 'i', 0, 'o', 0, ' ', 0, 'C', 0,
                                 'o', 0, 'n', 0, 'f', 0, 'i', 0, 'g', 0};
    static const uint8_t s5[] = {0x20, 0x03, 'A', 0, 'u', 0, 'd', 0, 'i', 0, 'o', 0, ' ', 0, 'I', 0,
                                 'n', 0, 't', 0, 'e', 0, 'r', 0, 'f', 0, 'a', 0, 'c', 0, 'e', 0};
    expect(0, unit, s0, sizeof s0);
    expect(1, unit, s1, sizeof s1);
    expect(2, unit, s2, sizeof s2);
    expect(3, unit, s3, sizeof s3);
    expect(4, unit, s4, sizeof s4);
    expect(5, unit, s5, sizeof s5);

    /* Unsupported indices (Artery stack: stall). */
    usb_string_desc d;
    CHECK_EQ_INT(usb_string_descriptor(6, unit, &d), 0);
    CHECK_EQ_INT(usb_string_descriptor(0xEE, unit, &d), 0);

    /* w0 + w2 == 0: header only, 24 zero bytes (stock's .data initial value). */
    static const uint32_t zero_sum[3] = {0x00000001, 0xABCD0000, 0xFFFFFFFF};
    static const uint8_t blank[26] = {0x1a, 0x03};
    expect(3, zero_sum, blank, sizeof blank);

    /* Letters A-F and the wrap of w0 + w2. */
    static const uint32_t t[3] = {0xF0000000, 0xBEEF1234, 0x1ABCDEF0};
    static const uint8_t st[] = {0x1a, 0x03, '0', 0, 'A', 0, 'B', 0, 'C', 0, 'D', 0, 'E', 0, 'F', 0,
                                 '0', 0, 'B', 0, 'E', 0, 'E', 0, 'F', 0};
    expect(3, t, st, sizeof st);
    CHECK_DONE();
}

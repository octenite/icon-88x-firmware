#include "sysex7.h"

uint32_t sysex7_pack(const uint8_t *in, uint32_t n, uint8_t *out)
{
    uint32_t o = 0;
    for (uint32_t i = 0; i < n; i += 7u) {
        const uint32_t k = (n - i < 7u) ? n - i : 7u;
        uint8_t top = 0;
        for (uint32_t j = 0; j < k; j++) {
            top |= (uint8_t)((in[i + j] >> 7) << j);
        }
        out[o++] = top;
        for (uint32_t j = 0; j < k; j++) {
            out[o++] = in[i + j] & 0x7Fu;
        }
    }
    return o;
}

int32_t sysex7_unpack(const uint8_t *in, uint32_t m, uint8_t *out, uint32_t out_max)
{
    uint32_t o = 0;
    uint32_t i = 0;
    while (i < m) {
        const uint8_t top = in[i++];
        const uint32_t k = (m - i < 7u) ? m - i : 7u;
        if ((top & 0x80u) || k == 0 || (top >> k) != 0) {
            return -1;
        }
        if (o + k > out_max) {
            return -1;
        }
        for (uint32_t j = 0; j < k; j++) {
            const uint8_t b = in[i + j];
            if (b & 0x80u) {
                return -1;
            }
            out[o++] = (uint8_t)(b | (((top >> j) & 1u) << 7));
        }
        i += k;
    }
    return (int32_t)o;
}

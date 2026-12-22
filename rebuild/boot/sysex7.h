/*
 * 8-bit data in 7-bit SysEx bytes (plan 8.2). Each group of up to seven
 * data bytes is sent as one byte holding their top bits (bit i = top bit of
 * data byte i), then the seven bytes with the top bit cleared. Pure C.
 */
#ifndef BOOT_SYSEX7_H
#define BOOT_SYSEX7_H

#include <stdint.h>

/* Packed size of n data bytes. */
static inline uint32_t sysex7_packed_len(uint32_t n)
{
    return n + (n + 6u) / 7u;
}

/* Packs n bytes from in to out (sysex7_packed_len(n) bytes). Returns that. */
uint32_t sysex7_pack(const uint8_t *in, uint32_t n, uint8_t *out);

/* Unpacks m packed bytes into out (at most out_max bytes). Returns the data
 * length, or -1 if a byte has its top bit set, a group header claims a top
 * bit for a byte that is not there, or out_max is too small. */
int32_t sysex7_unpack(const uint8_t *in, uint32_t m, uint8_t *out, uint32_t out_max);

#endif

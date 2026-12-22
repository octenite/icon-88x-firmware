/*
 * iCON SysEx handling (FIRMWARE-PLAN 3.3, 5.2 core/config).
 *
 * Mirrors the stock parser in FUN_08006960: every incoming USB-MIDI packet
 * is taken as its three data bytes plus the header, and a small state
 * machine matches 3-byte groups:
 *   state 0: F0 1D 03                    -> state 1
 *   state 1: 20 29 00                    -> state 2   (88X product ID)
 *   state 2: 01 00 F7 on cable 2         -> version request
 *            7F 7F xx on any cable       -> enter-update request
 * Any other group returns to state 0 without effect.
 *
 * Enter-update (F0 1D 03 20 29 00 7F 7F F7) is matched as stock matches it:
 * the cable and the final F7 are not checked. Acting on it is the
 * application's job (app/service.c -> drivers/update_flag.c); SAFETY 19b as
 * relaxed by the user on 2026-12-16.
 *
 * The rebuild's own class 0x10 (not in stock; research/DEBOUNCE-DESIGN.md
 * DB3), after the header, on cable 2 only:
 *   state 1: 20 29 10                    -> state 3
 *   state 3: 03 tt F7                    -> set the release debounce to tt ms
 *            02 00 F7                    -> read it
 * Stock 1.06 matches 20 29 00 in state 1, so it ignores the whole message.
 * No group equals one of stock's (01 00 F7, 7F 7F xx, 01 35 01, 02 02 08,
 * 02 01 00): "set" is 03, so "set 0" is not the version query's tail.
 * The reply to both (config_debounce_reply) is F0 1D 03 20 29 10 02 tt F7
 * in standard SysEx packets on cable 2. Range checks are the caller's.
 *
 * Not handled yet: the mode select, the settings stream, saves, the curve
 * upload.
 */
#ifndef CORE_CONFIG_H
#define CORE_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t state;
    bool version_requested;
    bool update_requested;
    bool debounce_set_requested;   /* debounce_value holds the requested ms */
    bool debounce_query_requested;
    uint8_t debounce_value;
} config_parser;

#define CONFIG_DEBOUNCE_REPLY_PACKETS 3
void config_debounce_reply(uint8_t ms, uint8_t out[CONFIG_DEBOUNCE_REPLY_PACKETS][4]);

void config_init(config_parser *p);

/* packet: USB-MIDI event packet {header, b1, b2, b3}. */
void config_feed(config_parser *p, const uint8_t packet[4]);

/* The version reply as stock frames it: four CIN-9 packets on cable 2
 * (header 0x29): F0 1D 03 | 20 29 00 | 01 v0 v1 | v2 v3 F7, where v0..v3
 * are reply bytes 7-10. iMap reads v0 + v1/10 + v2/100 + v3/1000. */
#define CONFIG_VERSION_REPLY_PACKETS 4
void config_version_reply(const uint8_t version[4], uint8_t out[CONFIG_VERSION_REPLY_PACKETS][4]);

/* The MIDI length of a USB-MIDI event packet, from its code index number
 * (header & 0x0F; USB MIDI 1.0 table 4-1): 3 for 3 (3-byte system common),
 * 4 (SysEx start/continue), 7 (SysEx end with 3), 8-B and E; 2 for 2
 * (2-byte system common), 6 (SysEx end with 2), C and D; 1 for 5 (1-byte
 * system common or SysEx end with 1) and F (single byte). The reserved 0
 * and 1: 3, as stock sends every packet (F24). Used for DIN out. */
uint8_t config_cin_length(uint8_t header);

/* D6 (2026-12-15): the rebuild reports 1.07 (difference X1). */
extern const uint8_t config_rebuild_version[4];

#endif

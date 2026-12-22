/* UB0 size spike only (research/UNIFIED-BOOTLOADER-PLAN.md 3.1). NEVER FLASHED. */
#ifndef UB_SPIKE_H
#define UB_SPIKE_H

#include <stdbool.h>
#include <stdint.h>

#include "flash_ops.h"

void ub_hw_start(void);
bool ub_buttons_update(void);
void ub_panel_start(void);
void ub_panel_progress(uint32_t done, uint32_t total);
void ub_panel_error(uint8_t code);
uint32_t ub_vproto_feed(const uint8_t pk[4], const flash_ops *f, uint32_t slot_b, uint32_t slot_sectors,
                        uint8_t (*out)[4]);
bool ub_vproto_take_install(uint32_t *len, uint32_t *crc);
void ub_handoff(void);

#endif

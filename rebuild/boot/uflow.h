/*
 * The start flow of the unified bootloader (research/UNIFIED-BOOTLOADER-
 * DESIGN.md section 3). Pure C, through flash_ops; the bootloader maps the
 * result to hardware.
 *
 * In order:
 *   1. a swap recorded in the journal and not finished -> finish it, reset
 *      (the journal outranks everything, as in L2);
 *   2. update requests -> update mode:
 *      - Channel < + Channel > held at power-on (no image, setting or flag
 *        can bypass this),
 *      - the update flag not 0x0001 (stock's request 0x0002 for iMap, or
 *        0xFFFF after a cut during its rewrite),
 *      - the RAM cell asking for UPDATE or VENDOR_UPDATE (one update mode now);
 *   3. on trial: as L2 (confirm, trial start, return after three starts);
 *   4. slot A runnable (slotcheck.h) -> run it; otherwise update mode.
 * Every path that writes flash ends in FLOW_RESET.
 */
#ifndef BOOT_UFLOW_H
#define BOOT_UFLOW_H

#include <stdbool.h>
#include <stdint.h>

#include "flow.h"

#define UFLOW_FLAG_RUN 0x0001u

flow_result ub_flow(journal *j, const flash_ops *f, boot_request req, uint32_t arg, uint16_t flag, bool buttons);

#endif

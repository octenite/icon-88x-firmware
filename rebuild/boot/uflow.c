#include <stddef.h>
#include "uflow.h"

#include "slotcheck.h"
#include "swap.h"

static flow_result result(flow_action a, boot_request r, uint32_t arg)
{
    const flow_result x = {a, r, arg};
    return x;
}

static flow_result after_swap(journal *j, const flash_ops *f)
{
    return swap_run(j, f) == BOOT_OK ? result(FLOW_RESET, BOOT_REQ_NONE, 0)
                                     : result(FLOW_UPDATE_MODE, BOOT_REQ_NONE, 0);
}

flow_result ub_flow(journal *j, const flash_ops *f, boot_request req, uint32_t arg, uint16_t flag, bool buttons)
{
    journal_load(j, f);
    if (j->mode == JOURNAL_SWAP) {
        return after_swap(j, f);
    }
    if (buttons || flag != UFLOW_FLAG_RUN || req == BOOT_REQ_UPDATE || req == BOOT_REQ_VENDOR_UPDATE) {
        return result(FLOW_UPDATE_MODE, BOOT_REQ_NONE, 0);
    }
    const bool a_ok = SLOT_RUNNABLE(slot_check(f, j, BOOT_SLOT_A, NULL));
    if (j->mode == JOURNAL_TRIAL) {
        if (a_ok && req == BOOT_REQ_CONFIRM) {
            (void)journal_append(j, f, JOURNAL_REC_CONFIRM, 0);
            return result(FLOW_RESET, BOOT_REQ_NONE, 0);
        }
        if (a_ok && req == BOOT_REQ_TRIAL_GO && arg == j->trials && arg >= 1u && arg <= JOURNAL_MAX_TRIALS) {
            return result(FLOW_RUN_A_TRIAL, BOOT_REQ_TRIAL, arg);
        }
        if (a_ok && j->trials < JOURNAL_MAX_TRIALS) {
            if (journal_append(j, f, JOURNAL_REC_TRIAL, 0) != BOOT_OK) {
                return result(FLOW_UPDATE_MODE, BOOT_REQ_NONE, 0);
            }
            return result(FLOW_RESET, BOOT_REQ_TRIAL_GO, j->trials);
        }
        /* Three starts without a confirmation, or slot A no longer checks
         * out: put the previous image back. */
        if (journal_append(j, f, JOURNAL_REC_SWAP, (uint32_t)j->n | 1u << 6) != BOOT_OK) {
            return result(FLOW_UPDATE_MODE, BOOT_REQ_NONE, 0);
        }
        return after_swap(j, f);
    }
    return a_ok ? result(FLOW_RUN_A, BOOT_REQ_NONE, 0) : result(FLOW_UPDATE_MODE, BOOT_REQ_NONE, 0);
}

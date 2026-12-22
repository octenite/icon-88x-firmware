#include "flow.h"

#include "boot_layout.h"
#include "decide.h"
#include "image.h"
#include "install.h"
#include "swap.h"

static bool slot_ok(const flash_ops *f, uint32_t base, image_header *h)
{
    return image_check(f->map(f->ctx, base), BOOT_SLOT_SIZE, BOOT_SLOT_A, IMAGE_KIND_APP, h) == IMAGE_OK;
}

static bool b_ok(void *ctx)
{
    return slot_ok((const flash_ops *)ctx, BOOT_SLOT_B, NULL);
}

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

flow_result boot_flow(journal *j, const flash_ops *f, boot_request req, uint32_t arg)
{
    journal_load(j, f);
    if (j->mode == JOURNAL_SWAP) {
        return after_swap(j, f);
    }
    if (req == BOOT_REQ_VENDOR_UPDATE) {
        return result(FLOW_VENDOR_UPDATE, BOOT_REQ_NONE, 0);
    }
    if (req == BOOT_REQ_UPDATE) {
        return result(FLOW_UPDATE_MODE, BOOT_REQ_NONE, 0);
    }
    const bool a_ok = slot_ok(f, BOOT_SLOT_A, NULL);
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
    switch (boot_decide(req, a_ok, b_ok, (void *)f)) {
    case BOOT_RUN_A:
        return result(FLOW_RUN_A, BOOT_REQ_NONE, 0);
    case BOOT_INSTALL_B: {
        image_header h;
        if (slot_ok(f, BOOT_SLOT_B, &h) && install_copy(f, BOOT_SLOT_A, BOOT_SLOT_B, h.image_len) == BOOT_OK &&
            slot_ok(f, BOOT_SLOT_A, NULL)) {
            return result(FLOW_RESET, BOOT_REQ_INSTALLED, 0);
        }
        return result(FLOW_UPDATE_MODE, BOOT_REQ_NONE, 0);
    }
    case BOOT_VENDOR_UPDATE:
        return result(FLOW_VENDOR_UPDATE, BOOT_REQ_NONE, 0);
    case BOOT_UPDATE_MODE:
    default:
        return result(FLOW_UPDATE_MODE, BOOT_REQ_NONE, 0);
    }
}

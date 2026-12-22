#include "decide.h"

boot_action boot_decide(boot_request req, bool a_ok, bool (*b_ok)(void *ctx), void *ctx)
{
    if (req == BOOT_REQ_VENDOR_UPDATE) {
        return BOOT_VENDOR_UPDATE;
    }
    if (req == BOOT_REQ_UPDATE) {
        return BOOT_UPDATE_MODE;
    }
    if (a_ok) {
        return BOOT_RUN_A;
    }
    if (req == BOOT_REQ_INSTALLED) {
        return BOOT_UPDATE_MODE;
    }
    if (b_ok && b_ok(ctx)) {
        return BOOT_INSTALL_B;
    }
    return BOOT_UPDATE_MODE;
}

/*
 * The start decision (plan 6.1, step 4), install level L1. Pure C.
 *
 *   iMap's request (vendor update)        -> vendor update mode (flag writer)
 *   the application's update request      -> the loader's update mode
 *   slot A checks out                     -> start it
 *   just installed, yet slot A fails      -> update mode (never a second
 *                                            install in a row: no wear loop)
 *   slot B checks out                     -> copy B over A, then reset
 *   nothing good                          -> update mode
 *
 * b_ok is called only when the answer depends on it, so a normal start
 * checks slot A alone.
 */
#ifndef BOOT_DECIDE_H
#define BOOT_DECIDE_H

#include <stdbool.h>

#include "boot_cell.h"

typedef enum {
    BOOT_RUN_A = 1,
    BOOT_INSTALL_B,
    BOOT_UPDATE_MODE,
    BOOT_VENDOR_UPDATE,
} boot_action;

boot_action boot_decide(boot_request req, bool a_ok, bool (*b_ok)(void *ctx), void *ctx);

#endif

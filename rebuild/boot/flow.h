/*
 * The start flow with the journal (plan 6.1 and 7.3), install level L2.
 * Pure C, through flash_ops; the loader maps the result to hardware.
 *
 * In order:
 *   1. A swap recorded in the journal and not finished -> finish it, reset.
 *      The journal outranks what the slots look like (a half-written slot
 *      can pass its check, BL5 S5).
 *   2. iMap's request -> vendor update mode; the application's -> ours.
 *   3. On trial (the journal says so, and only then):
 *      - the application confirmed (cell CONFIRM)  -> record it, reset;
 *      - the trial start recorded at the last boot (cell TRIAL_GO with its
 *        number)                                    -> run A with the watchdog;
 *      - fewer than 3 trial starts                  -> record one, reset with
 *                                                      TRIAL_GO;
 *      - otherwise, or slot A fails its check       -> swap back, reset.
 *      Recording the trial start and arming the watchdog happen at two
 *      different starts, so every start that writes flash ends in a reset.
 *   4. Otherwise the L1 decision (decide.h): run A, copy B over A, update mode.
 *
 * Every path that writes flash ends in FLOW_RESET; FLOW_RUN_A follows a
 * start that wrote nothing (gate G2), and FLOW_RUN_A_TRIAL one that wrote
 * nothing at this start either.
 */
#ifndef BOOT_FLOW_H
#define BOOT_FLOW_H

#include <stdint.h>

#include "boot_cell.h"
#include "flash_ops.h"
#include "journal.h"

typedef enum {
    FLOW_RUN_A = 1,     /* jump to slot A */
    FLOW_RUN_A_TRIAL,   /* arm the watchdog, write the cell, jump to slot A */
    FLOW_RESET,         /* write the cell, system reset */
    FLOW_UPDATE_MODE,   /* the loader's update mode */
    FLOW_VENDOR_UPDATE, /* the pinned flag writer: vendor update mode */
} flow_action;

typedef struct {
    flow_action action;
    boot_request cell_req; /* BOOT_REQ_NONE: leave the cell cleared */
    uint32_t cell_arg;
} flow_result;

/* req, arg: what the request cell held at this start (already cleared). */
flow_result boot_flow(journal *j, const flash_ops *f, boot_request req, uint32_t arg);

#endif

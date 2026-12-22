/*
 * The request cell (plan 7.5): 16 bytes at the top of RAM, outside every
 * image's RAM region, through which the application and the loader pass a
 * request across a software reset without writing flash.
 *
 * After a power-on RAM holds noise; a request counts only if `magic` and
 * `check` agree. The loader clears the cell as soon as it has read it.
 * Neither the vendor bootloader nor stock 1.06 touches this range
 * (research/evidence/bl0-2026-12-16, O5 and G10).
 */
#ifndef BOOT_CELL_H
#define BOOT_CELL_H

#include <stdbool.h>
#include <stdint.h>

/* Forced inline: the first-sector code (entry.c) uses these and may not
 * call out of its section. */
#define BOOT_CELL_FN static inline __attribute__((always_inline))

#define BOOT_CELL_ADDR 0x20017FF0u
#define BOOT_CELL_MAGIC 0xB0071CE1u

typedef enum {
    BOOT_REQ_NONE = 0,
    BOOT_REQ_UPDATE = 0x55504454u,        /* "UPDT": stay in the loader's update mode */
    BOOT_REQ_VENDOR_UPDATE = 0x56454E44u, /* "VEND": iMap's request: vendor update mode */
    BOOT_REQ_INSTALLED = 0x494E5354u,     /* "INST": set by the loader before the reset
                                           * that follows an install */
    BOOT_REQ_FAULT = 0x464C5400u,         /* "FLT": the loader faulted; arg counts */
    /* Install level L2 (plan 7.3): */
    BOOT_REQ_TRIAL_GO = 0x54474F00u,      /* "TGO": loader to loader: trial start `arg`
                                           * is in the journal; arm the watchdog, jump */
    BOOT_REQ_TRIAL = 0x5452494Cu,         /* "TRIL": loader to application: you are on
                                           * trial; feed the watchdog, confirm */
    BOOT_REQ_CONFIRM = 0x434F4E46u,       /* "CONF": application to loader: enumerated
                                           * and answered a version query */
} boot_request;

typedef struct {
    uint32_t magic;
    uint32_t request;
    uint32_t arg;
    uint32_t check; /* ~(magic ^ request ^ arg) */
} boot_cell;

BOOT_CELL_FN uint32_t boot_cell_check(uint32_t request, uint32_t arg)
{
    return ~(BOOT_CELL_MAGIC ^ request ^ arg);
}

/* The request in *c, or BOOT_REQ_NONE if the cell does not hold a valid
 * one (power-on noise, or cleared). */
BOOT_CELL_FN boot_request boot_cell_read(const volatile boot_cell *c, uint32_t *arg)
{
    const uint32_t m = c->magic, r = c->request, a = c->arg, k = c->check;
    if (m != BOOT_CELL_MAGIC || k != boot_cell_check(r, a)) {
        return BOOT_REQ_NONE;
    }
    switch (r) {
    case BOOT_REQ_UPDATE:
    case BOOT_REQ_VENDOR_UPDATE:
    case BOOT_REQ_INSTALLED:
    case BOOT_REQ_FAULT:
    case BOOT_REQ_TRIAL_GO:
    case BOOT_REQ_TRIAL:
    case BOOT_REQ_CONFIRM:
        if (arg) {
            *arg = a;
        }
        return (boot_request)r;
    default:
        return BOOT_REQ_NONE;
    }
}

BOOT_CELL_FN void boot_cell_write(volatile boot_cell *c, boot_request r, uint32_t arg)
{
    c->magic = BOOT_CELL_MAGIC;
    c->request = (uint32_t)r;
    c->arg = arg;
    c->check = boot_cell_check((uint32_t)r, arg);
}

BOOT_CELL_FN void boot_cell_clear(volatile boot_cell *c)
{
    c->magic = 0;
    c->request = 0;
    c->arg = 0;
    c->check = 0;
}

#endif

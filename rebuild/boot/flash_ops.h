/*
 * What the pure modules need from the flash, as function pointers: the
 * loader passes the real driver (flash_drv.c), the PC tests a RAM model
 * with the chip's rules. Addresses are absolute (0x08xxxxxx).
 */
#ifndef BOOT_FLASH_OPS_H
#define BOOT_FLASH_OPS_H

#include <stdbool.h>
#include <stdint.h>

/* Status codes shared by the driver, the install and the protocol. */
enum {
    BOOT_OK = 0,
    BOOT_ERR_FRAME = 1,   /* frame CRC or packing wrong */
    BOOT_ERR_COMMAND = 2, /* unknown command */
    BOOT_ERR_ARGS = 3,    /* wrong argument length or value */
    BOOT_ERR_STATE = 4,   /* not allowed in this state */
    BOOT_ERR_RANGE = 5,   /* outside the slot */
    BOOT_ERR_GAP = 6,     /* data beyond what has arrived */
    BOOT_ERR_MISMATCH = 7,/* data sent again differs, or read-back differs */
    BOOT_ERR_FLASH = 8,   /* the controller reported an error, or refused */
    BOOT_ERR_SUPPLY = 9,  /* supply below the monitor level: no erase */
    BOOT_ERR_IMAGE = 10,  /* header, length, link address or vectors */
    BOOT_ERR_CRC = 11,    /* image CRC does not match */
};

typedef struct {
    /* Pointer through which addr can be read (flash is memory-mapped). */
    const uint8_t *(*map)(void *ctx, uint32_t addr);
    /* Erase the 2 KB sector starting at addr. BOOT_OK or an error. */
    int (*erase)(void *ctx, uint32_t addr);
    /* Program n bytes (n % 4 == 0, addr % 4 == 0) to erased flash, then
     * compare. BOOT_OK or an error. */
    int (*program)(void *ctx, uint32_t addr, const uint8_t *src, uint32_t n);
    /* True if the supply is high enough to erase. */
    bool (*supply_ok)(void *ctx);
    void *ctx;
} flash_ops;

#endif

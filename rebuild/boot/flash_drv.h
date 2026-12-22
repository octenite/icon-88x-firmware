/*
 * The loader's flash driver: the only code in the loader image that can
 * unlock the flash controller, apart from the pinned flag writer
 * (drivers/update_flag.c). Decision BD3; gate G5 (plan section 9).
 *
 * Bounds, checked inside the driver on every call, against constants
 * compiled into it:
 *   erase:   addr sector-aligned, BOOT_WRITE_LO <= addr < BOOT_WRITE_HI,
 *            and the sector number checked again on its own;
 *   program: addr and n multiples of 4, 0 < n <= 2048, the whole range
 *            inside [BOOT_WRITE_LO, BOOT_WRITE_HI), each word checked
 *            again before it is written.
 * The range is checked once more after the unlock, right before the
 * operation starts. The driver does nothing unless bflash_arm() was called
 * (a RAM word), so a stray jump into the middle of it finds it disarmed.
 * Every call ends with the controller locked again. Error flags are
 * checked after each operation and every result is read back.
 *
 * No user-system-data, sLib, FAP or EPP register is named anywhere
 * (constraint C1); flash_guard.py checks that on the binary.
 *
 * The code lives in its own section, .boot_flash, at a fixed address and
 * padded to a fixed size, so flash_guard.py can confine the unlock keys
 * and the controller addresses to it and pin its bytes by SHA-256: any
 * change fails the build until it is reviewed again.
 */
#ifndef BOOT_FLASH_DRV_H
#define BOOT_FLASH_DRV_H

#include <stdint.h>

void bflash_arm(void);
void bflash_disarm(void);
int bflash_erase(uint32_t addr);
int bflash_program(uint32_t addr, const uint8_t *src, uint32_t n);

#endif

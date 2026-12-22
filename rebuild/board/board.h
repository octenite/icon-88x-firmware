#ifndef BOARD_H
#define BOARD_H

/* Link address of the application: 0x08006000, where the vendor bootloader
 * jumps; or slot A (0x0800B000) behind our loader, set by the slot build
 * (cmake/device.cmake, research/BOOTLOADER-PLAN.md BL4). */
#ifndef BOARD_APP_BASE
#define BOARD_APP_BASE 0x08006000u
#endif

/* Bring the chip from whatever the bootloader left to a known state.
 * M0: clock tree back to reset state (Artery SystemInit), VTOR restored. */
void board_early_init(void);

#endif

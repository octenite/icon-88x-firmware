#ifndef BOARD_USB_HW_H
#define BOARD_USB_HW_H

/* Asserts a USB disconnect for at least USB_HW_DETACH_MS (stock never does;
 * FIRMWARE-PLAN 3.2; difference I1 in research/STOCK-DIFFERENCES.md), reads the unique ID, then starts the USB-MIDI stack. */
#define USB_HW_DETACH_MS 20u
void usb_hw_init(void);

/* Disconnects from the host and holds the detach for USB_HW_DETACH_MS, so
 * the host sees the device leave before a reset (FIRMWARE-PLAN 3.2, I1). */
void usb_hw_detach(void);

#endif

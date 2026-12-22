#ifndef DRIVERS_USB_MIDI_H
#define DRIVERS_USB_MIDI_H

#include <stdbool.h>
#include <stdint.h>

/* Portable USB-MIDI glue over TinyUSB (no register access; also built for
 * the host tests with a mock controller). Hardware set-up is board/usb_hw.c. */

/* Records the unique-ID words for the serial number, then starts TinyUSB
 * with the stock descriptors. */
void usb_midi_start(const uint32_t uid[3]);

/* Runs the USB stack; passes every received packet to fn. */
void usb_midi_task(void (*fn)(const uint8_t packet[4]));

/* Queues one USB-MIDI event packet; false if not configured or full. */
bool usb_midi_send(const uint8_t packet[4]);

#endif

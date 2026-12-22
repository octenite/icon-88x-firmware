/*
 * USB-MIDI on TinyUSB with the stock 1.06 descriptors (FIRMWARE-PLAN 3.2).
 *
 * Device and configuration descriptors are the stock bytes
 * (core/tables/stock_usb.c). Strings come from core/usb_strings, the serial
 * number from the chip's unique ID, as stock computes it. No register
 * access here: board/usb_hw.c owns the hardware.
 */
#include "usb_midi.h"

#include <string.h>

#include "tusb.h"
#include "stock_tables.h"
#include "usb_strings.h"

static uint32_t uid[3];
static usb_string_desc string_desc;

void usb_midi_start(const uint32_t unique_id[3])
{
    memcpy(uid, unique_id, sizeof uid);
    tusb_rhport_init_t dev_init = {.role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_FULL};
    tusb_init(0, &dev_init);
}

void usb_midi_task(void (*fn)(const uint8_t packet[4]))
{
    tud_task();
    uint8_t pk[4];
    while (tud_midi_available() && tud_midi_packet_read(pk)) {
        fn(pk);
    }
}

bool usb_midi_send(const uint8_t packet[4])
{
    return tud_mounted() && tud_midi_packet_write(packet);
}

/* --- TinyUSB descriptor callbacks ---------------------------------------- */

#ifdef UB_UPDATE_DESCRIPTORS
/* The unified bootloader's update mode (only the ub_boot target defines
 * UB_UPDATE_DESCRIPTORS) presents the vendor bootloader's
 * update-mode identity (boot/ub_usbdesc.c), not the application's. */
extern const uint8_t ub_update_device_desc[18];
extern const uint8_t ub_update_config_desc[101];

uint8_t const *tud_descriptor_device_cb(void)
{
    return ub_update_device_desc;
}

uint8_t const *tud_descriptor_configuration_cb(uint8_t index)
{
    (void)index;
    return ub_update_config_desc;
}
#else
uint8_t const *tud_descriptor_device_cb(void)
{
    return stock_usb_device_desc;
}

uint8_t const *tud_descriptor_configuration_cb(uint8_t index)
{
    (void)index;
    return stock_usb_config_desc;
}
#endif

uint16_t const *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    (void)langid;
    return usb_string_descriptor(index, uid, &string_desc) ? string_desc.buf : NULL;
}

/* TinyUSB configuration for the host-side USB session test: the device
 * settings of drivers/tusb_config.h, with the controller replaced by
 * tests/host/usb/mock_dcd.c. The MCU option only selects TinyUSB's
 * per-chip constants (endpoint count); no chip header is included. */
#ifndef TUSB_CONFIG_H
#define TUSB_CONFIG_H

#define CFG_TUSB_MCU             OPT_MCU_AT32F403A_407
#define CFG_TUSB_OS              OPT_OS_NONE
#ifndef CFG_TUSB_DEBUG
#define CFG_TUSB_DEBUG           0
#endif
#define CFG_TUSB_RHPORT0_MODE    OPT_MODE_DEVICE
#define CFG_TUD_ENABLED          1
#define CFG_TUD_MAX_SPEED        OPT_MODE_FULL_SPEED
#define CFG_TUSB_MEM_SECTION
#define CFG_TUSB_MEM_ALIGN       __attribute__((aligned(4)))

#define CFG_TUD_ENDPOINT0_SIZE   64
#define CFG_TUD_CDC              0
#define CFG_TUD_MSC              0
#define CFG_TUD_HID              0
#define CFG_TUD_VENDOR           0
#define CFG_TUD_AUDIO            0
#define CFG_TUD_MIDI             1
#define CFG_TUD_MIDI_RX_BUFSIZE  64
#define CFG_TUD_MIDI_TX_BUFSIZE  64

#endif

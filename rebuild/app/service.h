#ifndef APP_SERVICE_H
#define APP_SERVICE_H

#include <stdbool.h>
#include <stdint.h>

/* One pass of the main loop's USB service: run USB, feed every received
 * packet to the iCON parser, queue the version reply when it was asked for,
 * and move queued MIDI events into TinyUSB's FIFO as room allows. Portable:
 * the host tests run it against a mock USB controller. */
void service_init(void);
void service_step(void);

/* Queues one outgoing USB-MIDI packet (key events). The queue holds
 * SERVICE_QUEUE_PACKETS, more than one scan can produce (88 note-ons plus 88
 * note-offs), so a burst is never dropped while the host reads. Packets are
 * dropped (and counted) only while the device is not mounted or is suspended, or if the
 * host stops reading long enough to fill the queue. Returns false if dropped. */
#define SERVICE_QUEUE_PACKETS 512u
bool service_queue_midi(const uint8_t packet[4]);
uint32_t service_dropped(void);

/* DIN out (STOCK-DIFFERENCES T2, K14, F24): put gets the MIDI message (n =
 * config_cin_length of its header: 1-3 bytes; stock always 3) of every packet sent on USB (queued events, the version and debounce
 * replies), in the USB order; also those dropped for USB (not mounted,
 * suspended, queue full), as stock sends DIN with no host. Unset: no DIN. */
void service_set_din(void (*put)(const uint8_t *bytes, uint8_t n));

/* Every received packet goes to the iCON parser (core/config) and the
 * loader's ENTER match first, as before M5. After service_keep_received(),
 * it is also kept, in order, for the DAW feedback (core/feedback, run by
 * app/panel_app.c between scans): service_take_received hands them out. While
 * SERVICE_RX_PACKETS are waiting, no more are read from USB (the host waits),
 * so none is dropped. */
#define SERVICE_RX_PACKETS 128u
void service_keep_received(void);
bool service_take_received(uint8_t packet[4]);

/* True once iMap's enter-update request (F0 1D 03 20 29 00 7F 7F F7, matched
 * as stock matches it) has arrived. The main loop then detaches USB and
 * calls update_flag_write_and_reset() (drivers/update_flag.h). */
bool service_update_requested(void);

/* The rebuild's debounce message (core/config.h, DEBOUNCE-DESIGN DB3).
 * service_take_debounce_set: true once per "set" message, with the value
 * asked for (0..127, unchecked: the caller decides). service_take_debounce_
 * query: true once per "read" message. service_reply_debounce queues the
 * reply with the value in effect (sent before queued key events). */
bool service_take_debounce_set(uint8_t *ms);
bool service_take_debounce_query(void);
void service_reply_debounce(uint8_t ms);

#ifdef BOOT_BEHIND_LOADER
/* True once the loader's ENTER request (boot/proto.h PROTO_ENTER) arrived:
 * the main loop resets into the loader's update mode (app/boot_request.h). */
bool service_loader_requested(void);

/* Version replies handed whole to the USB stack since service_init (an image
 * on trial confirms itself after one, plan 7.3). */
uint32_t service_version_replies(void);
#endif

#endif

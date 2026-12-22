#include "service.h"

#include <stddef.h>

#include "config.h"
#include "tusb.h"
#include "usb_midi.h"

static config_parser parser;
static uint8_t reply[CONFIG_VERSION_REPLY_PACKETS][4];
static int pending; /* packets of the reply still to queue */
static uint8_t dreply[CONFIG_DEBOUNCE_REPLY_PACKETS][4];
static int dpending; /* packets of the debounce reply still to queue */
static uint8_t dvalue;
static bool dwanted;
#ifdef BOOT_BEHIND_LOADER
static uint32_t version_replies; /* replies handed whole to TinyUSB */
#endif

static uint8_t queue[SERVICE_QUEUE_PACKETS][4];
/* Received packets kept for the DAW feedback (panel_app drains them), once
 * service_keep_received() was called; until then none are kept. */
static uint8_t rx[SERVICE_RX_PACKETS][4];
static uint32_t rx_head, rx_tail; /* free-running; count = head - tail */
static bool rx_keep;
static uint32_t q_head, q_tail; /* free-running; count = head - tail */
static uint32_t dropped;

#ifdef BOOT_BEHIND_LOADER
/* The loader's ENTER request (boot/proto.h): one fixed SysEx string,
 * compared whole, F0 to F7. Built once from the protocol code itself. */
#include <string.h>

#include "proto.h"

static uint8_t enter_frame[16];
static uint32_t enter_len;
static uint8_t sx[16];
static uint32_t sx_n;
static bool sx_on, loader_requested;

static void enter_feed(const uint8_t pk[4])
{
    uint32_t nb;
    switch (pk[0] & 0x0Fu) {
    case 0x4: case 0x7: nb = 3; break;
    case 0x6: nb = 2; break;
    case 0x5: nb = 1; break;
    default: return;
    }
    for (uint32_t i = 0; i < nb; i++) {
        const uint8_t b = pk[1 + i];
        if (b == 0xF0) {
            sx_on = true;
            sx_n = 0;
        }
        if (!sx_on) {
            continue;
        }
        if (sx_n >= sizeof sx) {
            sx_on = false;
            continue;
        }
        sx[sx_n++] = b;
        if (b == 0xF7) {
            sx_on = false;
            if (sx_n == enter_len && memcmp(sx, enter_frame, enter_len) == 0) {
                loader_requested = true;
            }
        }
    }
}

bool service_loader_requested(void)
{
    return loader_requested;
}
#endif

static void on_packet(const uint8_t packet[4])
{
    config_feed(&parser, packet);
#ifdef BOOT_BEHIND_LOADER
    enter_feed(packet);
#endif
    if (rx_keep) {
        uint8_t *slot = rx[rx_head % SERVICE_RX_PACKETS];
        for (int i = 0; i < 4; i++) {
            slot[i] = packet[i];
        }
        rx_head++;
    }
}

void service_keep_received(void)
{
    rx_keep = true;
}

bool service_take_received(uint8_t packet[4])
{
    if (rx_tail == rx_head) {
        return false;
    }
    const uint8_t *slot = rx[rx_tail % SERVICE_RX_PACKETS];
    for (int i = 0; i < 4; i++) {
        packet[i] = slot[i];
    }
    rx_tail++;
    return true;
}

void service_init(void)
{
#ifdef BOOT_BEHIND_LOADER
    enter_len = proto_build_request(PROTO_ENTER, 0, NULL, 0, enter_frame, sizeof enter_frame);
    sx_on = loader_requested = false;
#endif
    config_init(&parser);
    pending = 0;
    dpending = 0;
    dwanted = false;
#ifdef BOOT_BEHIND_LOADER
    version_replies = 0;
#endif
    q_head = q_tail = 0;
    dropped = 0;
    rx_head = rx_tail = 0;
    rx_keep = false;
}

/* DIN (STOCK-DIFFERENCES T2, K14, F24): every packet sent on USB has its
 * MIDI message (the length its code index gives; stock: always three bytes)
 * copied to the DIN sink, in the USB order: when it is handed to
 * TinyUSB, or at once when it never will be (not mounted, suspended, queue
 * full), as stock writes DIN whether or not a host reads. */
static void (*din_sink)(const uint8_t *bytes, uint8_t n);

void service_set_din(void (*put)(const uint8_t *bytes, uint8_t n))
{
    din_sink = put;
}

static void din(const uint8_t packet[4])
{
    if (din_sink != NULL) {
        din_sink(&packet[1], config_cin_length(packet[0])); /* F24: the message's length */
    }
}

/* usb_midi_send, and on success the copy to DIN. */
static bool send(const uint8_t packet[4])
{
    if (!usb_midi_send(packet)) {
        return false;
    }
    din(packet);
    return true;
}

bool service_queue_midi(const uint8_t packet[4])
{
    if (!tud_mounted() || tud_suspended() || q_head - q_tail >= SERVICE_QUEUE_PACKETS) {
        dropped++;
        din(packet);
        return false;
    }
    uint8_t *slot = queue[q_head % SERVICE_QUEUE_PACKETS];
    for (int i = 0; i < 4; i++) {
        slot[i] = packet[i];
    }
    q_head++;
    return true;
}

uint32_t service_dropped(void)
{
    return dropped;
}

#ifdef BOOT_BEHIND_LOADER
uint32_t service_version_replies(void)
{
    return version_replies;
}
#endif

bool service_update_requested(void)
{
    return parser.update_requested;
}

bool service_take_debounce_set(uint8_t *ms)
{
    if (!parser.debounce_set_requested) {
        return false;
    }
    parser.debounce_set_requested = false;
    *ms = parser.debounce_value;
    return true;
}

bool service_take_debounce_query(void)
{
    const bool q = parser.debounce_query_requested;
    parser.debounce_query_requested = false;
    return q;
}

void service_reply_debounce(uint8_t ms)
{
    /* Built when the previous reply has gone out whole, so a reply is never
     * cut; of several asked for meanwhile, the last value is sent. */
    dvalue = ms;
    dwanted = true;
}

void service_step(void)
{
    /* usb_midi_task, but a received packet is read only while the feedback
     * queue has room: when it is full, TinyUSB's FIFO fills and the host is
     * held off (NAK), so nothing is lost and the iCON requests stay in order. */
    tud_task();
    uint8_t pk[4];
    while ((!rx_keep || rx_head - rx_tail < SERVICE_RX_PACKETS) && tud_midi_available()
           && tud_midi_packet_read(pk)) {
        on_packet(pk);
    }
    if (!tud_mounted() || tud_suspended()) {
        while (q_tail != q_head) { /* nobody reading: forget what was queued (DIN still gets it) */
            din(queue[q_tail++ % SERVICE_QUEUE_PACKETS]);
        }
    }
    if (parser.version_requested && pending == 0 && dpending == 0) {
        parser.version_requested = false;
        config_version_reply(config_rebuild_version, reply);
        pending = CONFIG_VERSION_REPLY_PACKETS;
    }
    while (pending > 0 && send(reply[CONFIG_VERSION_REPLY_PACKETS - pending])) {
        pending--;
#ifdef BOOT_BEHIND_LOADER
        if (pending == 0) {
            version_replies++;
        }
#endif
    }
    /* After a whole version reply, so the two never interleave on cable 2. */
    if (dwanted && dpending == 0) {
        dwanted = false;
        config_debounce_reply(dvalue, dreply);
        dpending = CONFIG_DEBOUNCE_REPLY_PACKETS;
    }
    while (pending == 0 && dpending > 0
           && send(dreply[CONFIG_DEBOUNCE_REPLY_PACKETS - dpending])) {
        dpending--;
    }
    while (q_tail != q_head && send(queue[q_tail % SERVICE_QUEUE_PACKETS])) {
        q_tail++;
    }
}

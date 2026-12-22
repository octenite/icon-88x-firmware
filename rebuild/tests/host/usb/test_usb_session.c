/* The M1 USB path on the host: TinyUSB's device core and MIDI class, our
 * descriptor callbacks and app/service.c, against a mock controller played
 * as the host. Checks that the stock descriptors are served byte for byte and
 * accepted by TinyUSB (SET_CONFIGURATION opens the two 8-byte bulk
 * endpoints), then sends iMap's version query and checks the reply.
 * Expected bytes: core/tables (stock), the emulated stock strings
 * (research/evidence/m0-2026-12-15/usb-strings-emulated.txt), REFERENCE 1.4.
 */
#include <stdio.h>
#include <string.h>

#include "check.h"
#include "config.h"
#include "mock_dcd.h"
#include "service.h"
#include "stock_tables.h"
#include "tusb.h"
#include "device/dcd.h"
#include "usb_midi.h"

static tusb_control_request_t get_desc(uint8_t type, uint8_t index, uint16_t len)
{
    tusb_control_request_t r = {0};
    r.bmRequestType = 0x80;
    r.bRequest = TUSB_REQ_GET_DESCRIPTOR;
    r.wValue = (uint16_t)(type << 8 | index);
    r.wIndex = type == TUSB_DESC_STRING && index ? 0x0409 : 0;
    r.wLength = len;
    return r;
}

static tusb_control_request_t std_out(uint8_t req, uint16_t value)
{
    tusb_control_request_t r = {0};
    r.bmRequestType = 0x00;
    r.bRequest = req;
    r.wValue = value;
    return r;
}

/* Sends USB-MIDI packets on EP 0x02 as the host does (the armed size limits
 * one transfer), running the main loop in between. */
static void send_packets(const uint8_t *bytes, int n)
{
    int off = 0;
    for (int guard = 0; off < n && guard < 32; guard++) {
        service_step();
        uint16_t room = mock_eps[2][0].armed ? mock_eps[2][0].len : 0;
        if (!room) {
            continue;
        }
        uint16_t chunk = (uint16_t)(n - off < room ? n - off : room);
        CHECK(host_out(0x02, bytes + off, chunk));
        off += chunk;
    }
    CHECK_EQ_INT(off, n);
}

/* Runs the main loop and collects everything the device sends on EP 0x82. */
static int collect(uint8_t *out, int *xfers, int max_xfers)
{
    int total = 0, count = 0;
    for (int i = 0; i < 64; i++) {
        service_step();
        int n = host_in(0x82, out + total);
        if (n >= 0) {
            if (count < max_xfers) {
                xfers[count] = n;
            }
            count++;
            total += n;
        }
    }
    return total | (count << 16);
}

/* The DIN tap (STOCK-DIFFERENCES T2, K14): what the service hands to DIN. */
static uint8_t din_bytes[4096];
static int din_n;
static void din_put(const uint8_t *bytes, uint8_t n)
{
    for (uint8_t i = 0; i < n && din_n < (int)sizeof din_bytes; i++) {
        din_bytes[din_n++] = bytes[i];
    }
}

int main(void)
{
    static const uint32_t unit_uid[3] = {0x00112233, 0xABCD0000, 0x01020304};
    uint8_t buf[512];

    mock_reset();
    service_init();
    service_set_din(din_put);
    /* Before enumeration nobody reads USB: the packet is dropped there, but
     * DIN gets it (stock writes DIN with no host). */
    static const uint8_t early[4] = {0x09, 0x90, 0x3C, 0x40};
    CHECK(!service_queue_midi(early));
    CHECK_EQ_INT(din_n, 3);
    CHECK(din_bytes[0] == 0x90 && din_bytes[1] == 0x3C && din_bytes[2] == 0x40);
    /* F24: each message with its MIDI length from the code index number: a
     * program change (C) and channel pressure (D) 2 bytes; SysEx start (4) 3,
     * end with 1 (5), 2 (6), 3 (7); a single byte (F) 1; pitch bend (E) 3. */
    static const uint8_t msgs[][4] = {{0x0C, 0xC0, 0x05, 0x77}, {0x0D, 0xD0, 0x40, 0x77}, {0x04, 0xF0, 0x7E, 0x7F},
                                      {0x05, 0xF7, 0x77, 0x77}, {0x06, 0x01, 0xF7, 0x77}, {0x07, 0x02, 0x03, 0xF7},
                                      {0x0F, 0xF8, 0x77, 0x77}, {0x0E, 0xE0, 0x00, 0x40}, {0x02, 0xF3, 0x01, 0x77}};
    static const uint8_t want_din[] = {0x90, 0x3C, 0x40, 0xC0, 0x05, 0xD0, 0x40, 0xF0, 0x7E, 0x7F, 0xF7, 0x01, 0xF7,
                                       0x02, 0x03, 0xF7, 0xF8, 0xE0, 0x00, 0x40, 0xF3, 0x01};
    for (unsigned i = 0; i < sizeof msgs / sizeof msgs[0]; i++) {
        CHECK(!service_queue_midi(msgs[i]));
    }
    CHECK_EQ_INT(din_n, (int)sizeof want_din);
    CHECK_MEM(din_bytes, want_din, sizeof want_din);
    din_n = 0;
    usb_midi_start(unit_uid);
    dcd_event_bus_reset(0, TUSB_SPEED_FULL, false);
    tud_task();

    /* Enumeration as Windows starts it: device descriptor (64), address,
     * device (18), configuration (9 then all), strings. */
    tusb_control_request_t r = get_desc(TUSB_DESC_DEVICE, 0, 64);
    CHECK_EQ_INT(host_control(&r, buf), 18);
    CHECK_MEM(buf, stock_usb_device_desc, 18);

    r = std_out(TUSB_REQ_SET_ADDRESS, 5);
    CHECK_EQ_INT(host_control(&r, buf), 0);
    CHECK_EQ_INT(mock_address, 5);

    r = get_desc(TUSB_DESC_CONFIGURATION, 0, 9);
    CHECK_EQ_INT(host_control(&r, buf), 9);
    CHECK_MEM(buf, stock_usb_config_desc, 9);
    r = get_desc(TUSB_DESC_CONFIGURATION, 0, 0xFF);
    CHECK_EQ_INT(host_control(&r, buf), STOCK_USB_CONFIG_DESC_SIZE);
    CHECK_MEM(buf, stock_usb_config_desc, STOCK_USB_CONFIG_DESC_SIZE);

    static const uint8_t s3[] = {0x1a, 0x03, '0', 0, '1', 0, '1', 0, '3', 0, '2', 0, '5', 0, '3', 0,
                                 '7', 0, 'A', 0, 'B', 0, 'C', 0, 'D', 0};
    static const uint8_t s2_head[] = {0x20, 0x03, 'i', 0, 'C', 0, 'O', 0, 'N', 0};
    static const int str_len[6] = {4, 10, 32, 26, 26, 32};
    for (uint8_t i = 0; i < 6; i++) {
        r = get_desc(TUSB_DESC_STRING, i, 0xFF);
        int n = host_control(&r, buf);
        CHECK_EQ_INT(n, str_len[i]);
        if (i == 2) CHECK_MEM(buf, s2_head, sizeof s2_head);
        if (i == 3) CHECK_MEM(buf, s3, sizeof s3);
    }
    r = get_desc(TUSB_DESC_STRING, 6, 0xFF);
    CHECK_EQ_INT(host_control(&r, buf), -1); /* unsupported index: stall */

    /* SET_CONFIGURATION: TinyUSB's MIDI driver must take both stock
     * interfaces and open the two 8-byte bulk endpoints. */
    r = std_out(TUSB_REQ_SET_CONFIGURATION, 1);
    CHECK_EQ_INT(host_control(&r, buf), 0);
    CHECK(tud_mounted());
    CHECK_EQ_INT(mock_opened, 2);
    for (int i = 0; i < 2 && i < mock_opened; i++) {
        CHECK(mock_open_desc[i].bEndpointAddress == 0x82 || mock_open_desc[i].bEndpointAddress == 0x02);
        CHECK_EQ_INT(mock_open_desc[i].bmAttributes.xfer, TUSB_XFER_BULK);
        CHECK_EQ_INT(tu_edpt_packet_size(&mock_open_desc[i]), 8);
    }
    CHECK(mock_eps[2][0].armed);
    printf("EP 0x02 armed for %u bytes\n", (unsigned)mock_eps[2][0].len);

    /* iMap's version query on cable 2 (SysEx CIN 4, 4, 7). */
    static const uint8_t query[] = {0x24, 0xF0, 0x1D, 0x03, 0x24, 0x20, 0x29, 0x00, 0x27, 0x01, 0x00, 0xF7};
    send_packets(query, sizeof query);
    int xfers[16] = {0};
    int res = collect(buf, xfers, 16);
    int total = res & 0xFFFF, count = res >> 16;
    static const uint8_t reply[] = {0x29, 0xF0, 0x1D, 0x03, 0x29, 0x20, 0x29, 0x00,
                                    0x29, 0x01, 0x01, 0x00, 0x29, 0x07, 0x00, 0xF7};
    CHECK_EQ_INT(total, sizeof reply);
    CHECK_MEM(buf, reply, sizeof reply);
    printf("reply: %d bytes in %d IN transfer(s):", total, count);
    for (int i = 0; i < count && i < 16; i++) printf(" %d", xfers[i]);
    printf("\n");

    /* The enter-update request must produce nothing (SAFETY 19b). */
    static const uint8_t enter_update[] = {0x24, 0xF0, 0x1D, 0x03, 0x24, 0x20, 0x29, 0x00,
                                           0x27, 0x7F, 0x7F, 0xF7};
    send_packets(enter_update, sizeof enter_update);
    res = collect(buf, xfers, 16);
    CHECK_EQ_INT(res & 0xFFFF, 0);

    /* The same query again still works (the parser returned to idle). */
    send_packets(query, sizeof query);
    res = collect(buf, xfers, 16);
    CHECK_EQ_INT(res & 0xFFFF, sizeof reply);

    /* A burst far beyond TinyUSB's 16-packet TX FIFO (a forearm across the
     * keys: 88 note-ons and 88 note-offs, plus margin): every packet must
     * arrive, in order, with nothing dropped. */
    enum { BURST = 200 };
    for (int i = 0; i < BURST; i++) {
        const uint8_t pk[4] = {0x09, (uint8_t)(i & 1 ? 0x80 : 0x90), (uint8_t)(i / 2 % 128), (uint8_t)(i % 128)};
        CHECK(service_queue_midi(pk));
    }
    static uint8_t burst[BURST * 4 + 64];
    int got = 0;
    for (int guard = 0; got < BURST * 4 && guard < 4000; guard++) {
        service_step();
        int n = host_in(0x82, burst + got);
        if (n > 0) {
            got += n;
        }
    }
    CHECK_EQ_INT(got, BURST * 4);
    int in_order = 1;
    for (int i = 0; i < BURST && i * 4 + 3 < got; i++) {
        if (burst[i * 4] != 0x09 || burst[i * 4 + 1] != (i & 1 ? 0x80 : 0x90) ||
            burst[i * 4 + 2] != i / 2 % 128 || burst[i * 4 + 3] != i % 128) {
            in_order = 0;
        }
    }
    CHECK(in_order);
    CHECK_EQ_INT(service_dropped(), 10); /* the ten queued before enumeration */
    printf("burst: %d packets arrived in order, %u dropped\n", got / 4, (unsigned)service_dropped());

    /* DIN: the data bytes of every packet sent on USB since enumeration (two
     * version replies, the burst), in the USB order. */
    static uint8_t want[4096];
    int w = 0;
    for (int k = 0; k < 2; k++) {
        for (int i = 0; i < (int)sizeof reply; i += 4) {
            const uint8_t n = config_cin_length(reply[i]); /* CIN 9 (as stock): 3 */
            memcpy(&want[w], &reply[i + 1], n);
            w += n;
        }
    }
    for (int i = 0; i < BURST; i++) {
        const uint8_t n = config_cin_length(burst[i * 4]);
        memcpy(&want[w], &burst[i * 4 + 1], n);
        w += n;
    }
    CHECK_EQ_INT(din_n, w);
    CHECK_MEM(din_bytes, want, w);
    printf("DIN: %d bytes = the USB packets' data bytes in order\n", din_n);
    CHECK_DONE();
}

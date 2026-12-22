#include "mock_dcd.h"

#include <string.h>

#include "device/dcd.h"

mock_ep mock_eps[16][2];
bool mock_stalled[16][2];
uint8_t mock_address;
int mock_opened;
tusb_desc_endpoint_t mock_open_desc[8];

void mock_reset(void)
{
    memset(mock_eps, 0, sizeof mock_eps);
    memset(mock_stalled, 0, sizeof mock_stalled);
    mock_address = 0;
    mock_opened = 0;
}

/* --- the DCD API TinyUSB calls ------------------------------------------- */

bool dcd_init(uint8_t rhport, const tusb_rhport_init_t *rh_init)
{
    (void)rhport;
    (void)rh_init;
    return true;
}
void dcd_int_handler(uint8_t rhport) { (void)rhport; }
void dcd_int_enable(uint8_t rhport) { (void)rhport; }
void dcd_int_disable(uint8_t rhport) { (void)rhport; }
void dcd_set_address(uint8_t rhport, uint8_t dev_addr)
{
    (void)rhport;
    mock_address = dev_addr;
    /* As real controllers do: the status stage of SET_ADDRESS is an IN ZLP. */
    dcd_edpt_xfer(rhport, 0x80, NULL, 0, false);
}
void dcd_remote_wakeup(uint8_t rhport) { (void)rhport; }
void dcd_sof_enable(uint8_t rhport, bool en)
{
    (void)rhport;
    (void)en;
}
bool dcd_edpt_open(uint8_t rhport, tusb_desc_endpoint_t const *desc_ep)
{
    (void)rhport;
    if (mock_opened < 8) {
        mock_open_desc[mock_opened] = *desc_ep;
    }
    mock_opened++;
    return true;
}
void dcd_edpt_close_all(uint8_t rhport) { (void)rhport; }
void dcd_edpt_close(uint8_t rhport, uint8_t ep_addr)
{
    (void)rhport;
    (void)ep_addr;
}
bool dcd_edpt_xfer(uint8_t rhport, uint8_t ep_addr, uint8_t *buffer, uint16_t total_bytes, bool is_isr)
{
    (void)rhport;
    (void)is_isr;
    mock_ep *e = &mock_eps[tu_edpt_number(ep_addr)][tu_edpt_dir(ep_addr)];
    e->armed = true;
    e->buf = buffer;
    e->ff = NULL;
    e->len = total_bytes;
    return true;
}
bool dcd_edpt_xfer_fifo(uint8_t rhport, uint8_t ep_addr, tu_fifo_t *ff, uint16_t total_bytes, bool is_isr)
{
    (void)rhport;
    (void)is_isr;
    mock_ep *e = &mock_eps[tu_edpt_number(ep_addr)][tu_edpt_dir(ep_addr)];
    e->armed = true;
    e->buf = NULL;
    e->ff = ff;
    e->len = total_bytes;
    return true;
}
void dcd_edpt_stall(uint8_t rhport, uint8_t ep_addr)
{
    (void)rhport;
    mock_stalled[tu_edpt_number(ep_addr)][tu_edpt_dir(ep_addr)] = true;
}
void dcd_edpt_clear_stall(uint8_t rhport, uint8_t ep_addr)
{
    (void)rhport;
    mock_stalled[tu_edpt_number(ep_addr)][tu_edpt_dir(ep_addr)] = false;
}

/* Isochronous endpoints: not used by this device; refuse. */
bool dcd_edpt_iso_alloc(uint8_t rhport, uint8_t ep_addr, uint16_t largest_packet_size)
{
    (void)rhport;
    (void)ep_addr;
    (void)largest_packet_size;
    return false;
}
bool dcd_edpt_iso_activate(uint8_t rhport, tusb_desc_endpoint_t const *desc_ep)
{
    (void)rhport;
    (void)desc_ep;
    return false;
}

uint32_t tusb_time_millis_api(void)
{
    return 0;
}

/* --- the host side --------------------------------------------------------- */

int host_in(uint8_t ep, uint8_t *data)
{
    mock_ep *e = &mock_eps[tu_edpt_number(ep)][1];
    if (!e->armed) {
        return -1;
    }
    e->armed = false;
    uint16_t n = e->len;
    if (e->ff) {
        uint8_t tmp[512];
        n = tu_fifo_read_n(e->ff, tmp, n);
        if (data) {
            memcpy(data, tmp, n);
        }
    } else if (n && data) {
        memcpy(data, e->buf, n);
    }
    dcd_event_xfer_complete(0, ep, n, XFER_RESULT_SUCCESS, false);
    tud_task();
    return n;
}

bool host_out(uint8_t ep, const uint8_t *data, uint16_t len)
{
    mock_ep *e = &mock_eps[tu_edpt_number(ep)][0];
    if (!e->armed || len > e->len) {
        return false;
    }
    e->armed = false;
    if (len && e->ff) {
        tu_fifo_write_n(e->ff, data, len);
    } else if (len) {
        memcpy(e->buf, data, len);
    }
    dcd_event_xfer_complete(0, ep, len, XFER_RESULT_SUCCESS, false);
    tud_task();
    return true;
}

int host_control(const tusb_control_request_t *req, uint8_t *out)
{
    mock_stalled[0][0] = mock_stalled[0][1] = false;
    dcd_event_setup_received(0, (const uint8_t *)req, false);
    tud_task();
    if (mock_stalled[0][1] || mock_stalled[0][0]) {
        return -1;
    }
    int total = 0;
    if (req->bmRequestType_bit.direction == TUSB_DIR_IN && req->wLength) {
        /* Data stage: IN packets until the device stops queueing data. */
        for (int guard = 0; guard < 64 && mock_eps[0][1].armed && mock_eps[0][1].len; guard++) {
            int n = host_in(0x80, out + total);
            total += n;
            if (n < CFG_TUD_ENDPOINT0_SIZE || total >= req->wLength) {
                break;
            }
        }
        if (mock_stalled[0][1]) {
            return -1;
        }
        /* Status stage: the host sends an OUT ZLP. */
        if (mock_eps[0][0].armed) {
            host_out(0x00, NULL, 0);
        }
    } else {
        /* No data: the device sends the IN ZLP status. */
        if (mock_eps[0][1].armed) {
            host_in(0x80, NULL);
        }
    }
    return total;
}

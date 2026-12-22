/* A mock USB device controller for TinyUSB, played by the test as the host. */
#ifndef MOCK_DCD_H
#define MOCK_DCD_H

#include <stdbool.h>
#include <stdint.h>

#include "tusb.h"

typedef struct {
    bool armed;
    uint8_t *buf;     /* plain transfer, or */
    tu_fifo_t *ff;    /* FIFO transfer (dcd_edpt_xfer_fifo, as the fsdev driver has) */
    uint16_t len;
} mock_ep;

extern mock_ep mock_eps[16][2]; /* [number][direction: 0 OUT, 1 IN] */
extern bool mock_stalled[16][2];
extern uint8_t mock_address;
extern int mock_opened;
extern tusb_desc_endpoint_t mock_open_desc[8];

void mock_reset(void);

/* Runs a control transfer as a host would: SETUP, then IN data (read up to
 * wLength into out), then the status stage. Returns the IN byte count, or -1
 * if the device stalled. */
int host_control(const tusb_control_request_t *req, uint8_t *out);

/* Completes the armed OUT transfer on ep with data (at most the armed size). */
bool host_out(uint8_t ep, const uint8_t *data, uint16_t len);

/* Takes the armed IN transfer on ep (copies its bytes), completes it. Returns
 * the byte count, or -1 if nothing is armed. */
int host_in(uint8_t ep, uint8_t *data);

#endif

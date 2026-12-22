#include "config.h"

#include <string.h>

const uint8_t config_rebuild_version[4] = {0x01, 0x00, 0x07, 0x00};

static const uint8_t ICON_HEADER[3] = {0xF0, 0x1D, 0x03};
static const uint8_t PRODUCT_88X[3] = {0x20, 0x29, 0x00};
static const uint8_t VERSION_QUERY_TAIL[3] = {0x01, 0x00, 0xF7};
/* The rebuild's own class (DEBOUNCE-DESIGN DB3). */
static const uint8_t PRODUCT_88X_REBUILD[3] = {0x20, 0x29, 0x10};
static const uint8_t DEBOUNCE_QUERY_TAIL[3] = {0x02, 0x00, 0xF7};

enum { ST_IDLE = 0, ST_HEADER = 1, ST_PRODUCT = 2, ST_REBUILD = 3 };

void config_init(config_parser *p)
{
    p->state = ST_IDLE;
    p->version_requested = false;
    p->update_requested = false;
    p->debounce_set_requested = false;
    p->debounce_query_requested = false;
    p->debounce_value = 0;
}

void config_feed(config_parser *p, const uint8_t packet[4])
{
    const uint8_t *b = &packet[1];
    const uint8_t cable = packet[0] >> 4;

    if (memcmp(b, ICON_HEADER, 3) == 0) {
        p->state = ST_HEADER;
        return;
    }
    switch (p->state) {
    case ST_HEADER:
        if (memcmp(b, PRODUCT_88X, 3) == 0) {
            p->state = ST_PRODUCT;
        } else if (memcmp(b, PRODUCT_88X_REBUILD, 3) == 0) {
            p->state = ST_REBUILD;
        } else {
            p->state = ST_IDLE;
        }
        break;
    case ST_REBUILD:
        p->state = ST_IDLE;
        if (cable != 2) {
            break;
        }
        if (b[0] == 0x03 && b[1] <= 0x7F && b[2] == 0xF7) {
            p->debounce_value = b[1];
            p->debounce_set_requested = true;
        } else if (memcmp(b, DEBOUNCE_QUERY_TAIL, 3) == 0) {
            p->debounce_query_requested = true;
        }
        break;
    case ST_PRODUCT:
        p->state = ST_IDLE;
        if (memcmp(b, VERSION_QUERY_TAIL, 3) == 0 && cable == 2) {
            p->version_requested = true;
        } else if (b[0] == 0x7F && b[1] == 0x7F) {
            /* Enter update mode, as stock matches it (FUN_08006960): any
             * cable, the third byte (F7) not checked. */
            p->update_requested = true;
        }
        /* Everything else after the product ID (mode select, stream start)
         * is not handled yet. */
        break;
    default:
        p->state = ST_IDLE;
        break;
    }
}

void config_debounce_reply(uint8_t ms, uint8_t out[CONFIG_DEBOUNCE_REPLY_PACKETS][4])
{
    /* Standard SysEx packets on cable 2: CIN 4, 4, 7. */
    const uint8_t pk[CONFIG_DEBOUNCE_REPLY_PACKETS][4] = {
        {0x24, 0xF0, 0x1D, 0x03},
        {0x24, 0x20, 0x29, 0x10},
        {0x27, 0x02, (uint8_t)(ms & 0x7Fu), 0xF7},
    };
    memcpy(out, pk, sizeof pk);
}

void config_version_reply(const uint8_t version[4], uint8_t out[CONFIG_VERSION_REPLY_PACKETS][4])
{
    static const uint8_t HDR = 0x29; /* cable 2, CIN 9, as stock */
    const uint8_t pk[CONFIG_VERSION_REPLY_PACKETS][3] = {
        {0xF0, 0x1D, 0x03},
        {0x20, 0x29, 0x00},
        {0x01, version[0], version[1]},
        {version[2], version[3], 0xF7},
    };
    for (int i = 0; i < CONFIG_VERSION_REPLY_PACKETS; i++) {
        out[i][0] = HDR;
        memcpy(&out[i][1], pk[i], 3);
    }
}

uint8_t config_cin_length(uint8_t header)
{
    static const uint8_t len[16] = {3, 3, 2, 3, 3, 1, 2, 3, 3, 3, 3, 3, 2, 2, 3, 1};
    return len[header & 0x0Fu];
}

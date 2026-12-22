#include "proto.h"

#include <string.h>

#include "boot_layout.h"
#include "image.h"
#include "install.h"
#include "journal.h"
#include "swap.h"
#include "sysex7.h"
#ifdef BOOT_UNIFIED
#include "slotcheck.h"
#include "uinstall.h"
#endif

static const uint8_t PREFIX[PROTO_PREFIX_LEN - 1u] = {0x1D, 0x03, 0x20, 0x29, 0x7E};

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

void proto_init(proto_state *s)
{
    memset(s, 0, sizeof *s);
}

/* --- frames -------------------------------------------------------------- */

static uint32_t frame_bytes(const uint8_t *raw, uint32_t n, uint8_t *out, uint32_t out_max)
{
    const uint32_t need = 1u + sizeof PREFIX + sysex7_packed_len(n) + 1u;
    if (need > out_max) {
        return 0;
    }
    uint32_t o = 0;
    out[o++] = 0xF0;
    memcpy(out + o, PREFIX, sizeof PREFIX);
    o += sizeof PREFIX;
    o += sysex7_pack(raw, n, out + o);
    out[o++] = 0xF7;
    return o;
}

uint32_t proto_build_request(uint8_t cmd, uint8_t seq, const uint8_t *args, uint32_t n,
                             uint8_t *out, uint32_t out_max)
{
    uint8_t raw[PROTO_MAX_RAW];
    if (n + 6u > sizeof raw) {
        return 0;
    }
    raw[0] = cmd;
    raw[1] = seq;
    if (n) {
        memcpy(raw + 2, args, n);
    }
    put32(raw + 2 + n, boot_crc32(0, raw, 2u + n));
    return frame_bytes(raw, 2u + n + 4u, out, out_max);
}

/* Reply raw body -> USB-MIDI packets on the request's cable. */
static uint32_t reply_packets(const proto_state *s, uint8_t *raw, uint32_t n,
                              uint8_t out[PROTO_MAX_REPLY_PACKETS][4])
{
    put32(raw + n, boot_crc32(0, raw, n));
    uint8_t sx[PROTO_PREFIX_LEN + (PROTO_MAX_REPLY_RAW + 4u) + (PROTO_MAX_REPLY_RAW + 4u + 6u) / 7u + 1u];
    const uint32_t m = frame_bytes(raw, n + 4u, sx, sizeof sx);
    uint32_t k = 0;
    for (uint32_t i = 0; i < m && k < PROTO_MAX_REPLY_PACKETS; i += 3u, k++) {
        const uint32_t left = m - i;
        const uint8_t cin = (left > 3u) ? 0x4u : (uint8_t)(0x4u + left); /* 5, 6, 7 end */
        out[k][0] = (uint8_t)(s->cable << 4 | cin);
        for (uint32_t j = 0; j < 3u; j++) {
            out[k][1 + j] = (j < left) ? sx[i + j] : 0;
        }
    }
    return k;
}

/* --- commands ------------------------------------------------------------ */

static uint32_t slot_info(const proto_env *e, uint32_t base, uint8_t *p)
{
    image_header h;
    const image_status st =
        image_check(e->flash.map(e->flash.ctx, base), BOOT_SLOT_SIZE, BOOT_SLOT_A, IMAGE_KIND_APP, &h);
    p[0] = (uint8_t)st;
    put32(p + 1, st == IMAGE_OK ? h.image_len : 0);
    put32(p + 5, st == IMAGE_OK ? h.image_crc : 0);
    memcpy(p + 9, st == IMAGE_OK ? h.version : (const uint8_t[4]){0, 0, 0, 0}, 4);
    return 13;
}

static int cmd_data(proto_state *s, const proto_env *e, const uint8_t *a, uint32_t n)
{
    if (s->state != PROTO_RECEIVING) {
        return BOOT_ERR_STATE;
    }
    if (n < 8u || n - 4u > PROTO_MAX_DATA || ((n - 4u) & 3u)) {
        return BOOT_ERR_ARGS;
    }
    const uint32_t off = get32(a), cnt = n - 4u;
    const uint8_t *data = a + 4;
    if ((off & 3u) || off > s->len || cnt > s->len - off) {
        return BOOT_ERR_RANGE;
    }
    if (off > s->hw) {
        return BOOT_ERR_GAP;
    }
    const uint32_t end = off + cnt;
    /* Already here: must be the same bytes. */
    const uint32_t old_end = end < s->hw ? end : s->hw;
    if (old_end > off &&
        memcmp(e->flash.map(e->flash.ctx, BOOT_SLOT_B + off), data, old_end - off) != 0) {
        return BOOT_ERR_MISMATCH;
    }
    if (end <= s->hw) {
        return BOOT_OK;
    }
    /* New bytes [hw, end): erase each sector once, then program. */
    while (s->erased_upto < end) {
        if (!e->flash.supply_ok(e->flash.ctx)) {
            return BOOT_ERR_SUPPLY;
        }
        const int st = e->flash.erase(e->flash.ctx, BOOT_SLOT_B + s->erased_upto);
        if (st != BOOT_OK) {
            return st;
        }
        s->erased_upto += BOOT_SECTOR_SIZE;
    }
    const int st = e->flash.program(e->flash.ctx, BOOT_SLOT_B + s->hw, data + (s->hw - off), end - s->hw);
    if (st != BOOT_OK) {
        return st;
    }
    s->hw = end;
    return BOOT_OK;
}

#ifdef BOOT_UNIFIED
/* Protocol 3: images with or without a header, through uinstall.c. */
static int cmd_commit(proto_state *s, const proto_env *e)
{
    journal *j = e->journal;
    if (s->state != PROTO_RECEIVING || s->hw != s->len || !j || j->mode != JOURNAL_IDLE) {
        return BOOT_ERR_STATE;
    }
    const uint8_t *b = e->flash.map(e->flash.ctx, BOOT_SLOT_B);
    if (boot_crc32(0, b, s->len) != s->crc) {
        return BOOT_ERR_CRC;
    }
    bool trial = false;
    if (!s->raw) {
        image_header h;
        const image_status st = image_check(b, s->len, BOOT_SLOT_A, IMAGE_KIND_APP, &h);
        if (st == IMAGE_BAD_CRC) {
            return BOOT_ERR_CRC;
        }
        if (st != IMAGE_OK || h.image_len != s->len) {
            return BOOT_ERR_IMAGE;
        }
        trial = (h.flags & IMAGE_FLAG_TRIAL) != 0;
    }
    if (memcmp(e->flash.map(e->flash.ctx, BOOT_SLOT_A), b, s->len) == 0 &&
        SLOT_RUNNABLE(slot_check(&e->flash, j, BOOT_SLOT_A, NULL))) {
        /* Already installed and runnable: nothing to move, no trial. */
        s->state = PROTO_IDLE;
        s->after = PROTO_AFTER_RESET;
        return BOOT_OK;
    }
    bool copied = false;
    const int r = ub_install(j, &e->flash, s->len, s->raw, s->crc, trial, &copied);
    if (r != BOOT_OK) {
        return r;
    }
    s->state = PROTO_IDLE;
    s->after = copied ? PROTO_AFTER_RESET_INSTALLED : PROTO_AFTER_RESET;
    return BOOT_OK;
}
#else
static int cmd_commit(proto_state *s, const proto_env *e)
{
    if (s->state != PROTO_RECEIVING || s->hw != s->len ||
        (e->journal && e->journal->mode != JOURNAL_IDLE)) {
        return BOOT_ERR_STATE;
    }
    const uint8_t *b = e->flash.map(e->flash.ctx, BOOT_SLOT_B);
    if (boot_crc32(0, b, s->len) != s->crc) {
        return BOOT_ERR_CRC;
    }
    image_header h;
    const image_status st = image_check(b, s->len, BOOT_SLOT_A, IMAGE_KIND_APP, &h);
    if (st == IMAGE_BAD_CRC) {
        return BOOT_ERR_CRC;
    }
    if (st != IMAGE_OK) {
        return BOOT_ERR_IMAGE;
    }
    journal *j = e->journal;
    image_header ha;
    const bool a_ok = image_check(e->flash.map(e->flash.ctx, BOOT_SLOT_A), BOOT_SLOT_SIZE, BOOT_SLOT_A,
                                  IMAGE_KIND_APP, &ha) == IMAGE_OK;
    const uint32_t n_new = swap_sectors(h.image_len);
    const uint32_t n_old = a_ok ? swap_sectors(ha.image_len) : 0u;
    if (a_ok && ha.image_len == h.image_len &&
        memcmp(e->flash.map(e->flash.ctx, BOOT_SLOT_A), b, h.image_len) == 0) {
        /* Already installed: nothing to move, no trial. */
        s->state = PROTO_IDLE;
        s->after = PROTO_AFTER_RESET;
        return BOOT_OK;
    }
    if (!j || n_new > SWAP_MAX_SECTORS || n_old > SWAP_MAX_SECTORS) {
        /* L1: copy (no journal, or an image in slot A too large to move). */
        const int r = install_copy(&e->flash, BOOT_SLOT_A, BOOT_SLOT_B, h.image_len);
        if (r != BOOT_OK) {
            return r;
        }
        s->state = PROTO_IDLE;
        s->after = PROTO_AFTER_RESET_INSTALLED;
        return BOOT_OK;
    }
    /* L2: record the swap; the next start carries it out (flow.c), so the
     * first run and a resumed one take the same path. A trial only if the
     * image asks for one and there is a good image to return to. */
    const uint32_t n = n_new > n_old ? n_new : n_old;
    const bool trial = (h.flags & IMAGE_FLAG_TRIAL) && a_ok;
    int r = journal_reserve(j, &e->flash, JOURNAL_NEED(n));
    if (r != BOOT_OK) {
        return r;
    }
    r = journal_append(j, &e->flash, JOURNAL_REC_SWAP, n | (trial ? 1u << 7 : 0u));
    if (r != BOOT_OK) {
        return r;
    }
    s->state = PROTO_IDLE;
    s->after = PROTO_AFTER_RESET;
    return BOOT_OK;
}
#endif

/* Downloads and installs wait while a swap or a trial is open: slot B then
 * holds the image to return to (plan 7.3). */
static bool busy(const proto_env *e)
{
    return e->journal && e->journal->mode != JOURNAL_IDLE;
}

/* Handles one checked request; fills results after the status byte. */
static int handle(proto_state *s, const proto_env *e, uint8_t cmd, const uint8_t *a, uint32_t n,
                  uint8_t *res, uint32_t *res_len)
{
    *res_len = 0;
    switch (cmd) {
    case PROTO_IDENTIFY: {
        if (n != 0) {
            return BOOT_ERR_ARGS;
        }
        uint8_t *p = res;
        memcpy(p, e->loader_version, 4);
        p += 4;
        *p++ = PROTO_VERSION;
        *p++ = (uint8_t)PROTO_MAX_DATA;
        *p++ = (uint8_t)(PROTO_MAX_DATA >> 8);
        put32(p, BOOT_SLOT_SIZE);
        p += 4;
        p += slot_info(e, BOOT_SLOT_A, p);
        p += slot_info(e, BOOT_SLOT_B, p);
        put32(p, e->reset_cause);
        p += 4;
        *p++ = (uint8_t)s->state;
        put32(p, s->hw);
        p += 4;
        /* Protocol 2: the journal (L2). */
        const journal *j = e->journal;
        *p++ = j ? j->mode : 0u;
        *p++ = j ? j->trials : 0u;
        *p++ = j ? j->outcome : 0u;
        *p++ = j ? j->n : 0u;
        *p++ = j ? (uint8_t)j->steps : 0u;
        *p++ = j ? (uint8_t)(j->steps >> 8) : 0u;
#ifdef BOOT_UNIFIED
        /* Protocol 3: the unified bootloader. */
        *p++ = 1u;
        put32(p, e->loader_crc);
        p += 4;
        *p++ = j ? (uint8_t)slot_check(&e->flash, j, BOOT_SLOT_A, NULL) : (uint8_t)SLOT_EMPTY;
        *p++ = j ? (uint8_t)slot_check(&e->flash, j, BOOT_SLOT_B, NULL) : (uint8_t)SLOT_EMPTY;
        *p++ = j ? (uint8_t)journal_img_count(j) : 0u;
#endif
        *res_len = (uint32_t)(p - res);
        return BOOT_OK;
    }
    case PROTO_BEGIN: {
#ifdef BOOT_UNIFIED
        if (n != 8u && n != 9u) {
            return BOOT_ERR_ARGS;
        }
        const bool raw = n == 9u && (a[8] & 1u);
        if (n == 9u && (a[8] & ~1u)) {
            return BOOT_ERR_ARGS;
        }
#else
        if (n != 8u) {
            return BOOT_ERR_ARGS;
        }
#endif
        const uint32_t len = get32(a), crc = get32(a + 4);
        if (len < BOOT_HEADER_OFFSET + sizeof(image_header) || len > BOOT_IMAGE_MAX || (len & 3u)) {
            return BOOT_ERR_ARGS;
        }
#ifdef BOOT_UNIFIED
        if (raw && (len % UINSTALL_BLOCK)) {
            return BOOT_ERR_ARGS;
        }
#endif
        if (busy(e)) {
            return BOOT_ERR_STATE;
        }
#ifdef BOOT_UNIFIED
        if (!(s->state == PROTO_RECEIVING && s->len == len && s->crc == crc && s->raw == raw)) {
            s->raw = raw;
#else
        if (!(s->state == PROTO_RECEIVING && s->len == len && s->crc == crc)) {
#endif
            s->state = PROTO_RECEIVING;
            s->len = len;
            s->crc = crc;
            s->hw = 0;
            s->erased_upto = 0;
        }
        put32(res, s->hw);
        *res_len = 4;
        return BOOT_OK;
    }
    case PROTO_DATA: {
        const int st = busy(e) ? BOOT_ERR_STATE : cmd_data(s, e, a, n);
        put32(res, s->hw);
        *res_len = 4;
        return st;
    }
    case PROTO_STATUS:
        if (n != 0) {
            return BOOT_ERR_ARGS;
        }
        res[0] = (uint8_t)s->state;
        put32(res + 1, s->len);
        put32(res + 5, s->crc);
        put32(res + 9, s->hw);
        *res_len = 13;
        return BOOT_OK;
    case PROTO_COMMIT:
        return n != 0 ? BOOT_ERR_ARGS : cmd_commit(s, e);
    case PROTO_ABORT:
        if (n != 0) {
            return BOOT_ERR_ARGS;
        }
        s->state = PROTO_IDLE;
        s->hw = 0;
        return BOOT_OK;
    case PROTO_READ_CRC: {
        if (n != 9u) {
            return BOOT_ERR_ARGS;
        }
        const uint32_t off = get32(a + 1), len = get32(a + 5);
        uint32_t base, size;
        switch (a[0]) {
        case 0: base = BOOT_SLOT_A; size = BOOT_SLOT_SIZE; break;
        case 1: base = BOOT_SLOT_B; size = BOOT_SLOT_SIZE; break;
        case 2: base = BOOT_LOADER_BASE; size = BOOT_LOADER_SIZE; break;
        default: return BOOT_ERR_ARGS;
        }
        if (off > size || len > size - off) {
            return BOOT_ERR_RANGE;
        }
        put32(res, boot_crc32(0, e->flash.map(e->flash.ctx, base + off), len));
        *res_len = 4;
        return BOOT_OK;
    }
    case PROTO_ENTER:
        return n != 0 ? BOOT_ERR_ARGS : BOOT_OK;
    case PROTO_RESET:
        if (n != 0) {
            return BOOT_ERR_ARGS;
        }
        s->after = PROTO_AFTER_RESET;
        return BOOT_OK;
#ifdef BOOT_UNIFIED
    case PROTO_SWAP_BACK: {
        if (n != 0) {
            return BOOT_ERR_ARGS;
        }
        if (!e->journal || s->state == PROTO_RECEIVING) {
            return BOOT_ERR_STATE;
        }
        const int r = ub_swap_back(e->journal, &e->flash);
        if (r == BOOT_OK) {
            s->after = PROTO_AFTER_RESET;
        }
        return r;
    }
    case PROTO_FORGET: {
        if (n != 0) {
            return BOOT_ERR_ARGS;
        }
        if (!e->journal || e->journal->mode != JOURNAL_IDLE) {
            return BOOT_ERR_STATE;
        }
        int r = journal_reserve(e->journal, &e->flash, 4u);
        return r != BOOT_OK ? r : journal_append(e->journal, &e->flash, JOURNAL_REC_FORGET, 0);
    }
#endif
    default:
        return BOOT_ERR_COMMAND;
    }
}

static uint32_t frame_done(proto_state *s, const proto_env *e, uint8_t out[PROTO_MAX_REPLY_PACKETS][4])
{
    if (s->sx_overflow || s->sx_len < sizeof PREFIX || memcmp(s->sx, PREFIX, sizeof PREFIX) != 0) {
        return 0; /* not ours */
    }
    uint8_t raw[PROTO_MAX_RAW];
    uint8_t rep[PROTO_MAX_REPLY_RAW + 4u];
    const int32_t n = sysex7_unpack(s->sx + sizeof PREFIX, s->sx_len - sizeof PREFIX, raw, sizeof raw);
    if (n < 6 || boot_crc32(0, raw, (uint32_t)n - 4u) != get32(raw + n - 4)) {
        rep[0] = 0x40;
        rep[1] = n >= 2 ? raw[1] : 0;
        rep[2] = BOOT_ERR_FRAME;
        return reply_packets(s, rep, 3, out);
    }
    uint32_t res_len;
    rep[0] = (uint8_t)(raw[0] | 0x40u);
    rep[1] = raw[1];
    rep[2] = (uint8_t)handle(s, e, raw[0], raw + 2, (uint32_t)n - 6u, rep + 3, &res_len);
    return reply_packets(s, rep, 3u + res_len, out);
}

uint32_t proto_feed(proto_state *s, const proto_env *e, const uint8_t packet[4],
                    uint8_t out[PROTO_MAX_REPLY_PACKETS][4])
{
    uint32_t nb;
    switch (packet[0] & 0x0Fu) {
    case 0x4: case 0x7: nb = 3; break;
    case 0x6: nb = 2; break;
    case 0x5: nb = 1; break;
    default: return 0; /* not SysEx: ignored, a frame in progress goes on */
    }
    uint32_t replies = 0;
    for (uint32_t i = 0; i < nb; i++) {
        const uint8_t b = packet[1 + i];
        if (b == 0xF0) {
            s->sx_active = true;
            s->sx_len = 0;
            s->sx_overflow = false;
            s->cable = packet[0] >> 4;
        } else if (b == 0xF7) {
            if (s->sx_active) {
                s->sx_active = false;
                replies = frame_done(s, e, out);
            }
        } else if (b & 0x80u) {
            s->sx_active = false;
        } else if (s->sx_active) {
            if (s->sx_len < sizeof s->sx) {
                s->sx[s->sx_len++] = b;
            } else {
                s->sx_overflow = true;
            }
        }
    }
    return replies;
}

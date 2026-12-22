#include "vproto.h"

#include <string.h>

#include "image.h"
#include "install.h"
#include "slotcheck.h"
#include "swap.h"
#include "uinstall.h"

static const uint8_t HDR[14] = {0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x1D, 0x03, 0x00, 0x49};

void vproto_init(vproto *v, uint32_t slot)
{
    memset(v, 0, sizeof *v);
    v->slot = slot;
}

static uint32_t reply(uint8_t out[1][4], uint8_t cmd, bool ok)
{
    out[0][0] = 0x09;
    out[0][1] = 0x9F;
    out[0][2] = cmd;
    out[0][3] = ok ? 0x00 : 0x7F;
    return 1;
}

/* Drops bytes up to the next possible header start (0x55 after index 0). */
static void resync(vproto *v)
{
    uint32_t k = 1;
    while (k < v->n && v->buf[k] != 0x55u) {
        k++;
    }
    memmove(v->buf, v->buf + k, v->n - k);
    v->n -= k;
    v->sum = 0;
    for (uint32_t i = 0; i < v->n; i++) {
        v->sum = (uint8_t)(v->sum + v->buf[i]);
    }
    /* the remaining bytes must still be a header prefix */
    for (uint32_t i = 0; i < v->n && i < sizeof HDR; i++) {
        if (v->buf[i] != HDR[i]) {
            resync(v);
            return;
        }
    }
}

static int data_block(vproto *v, const flash_ops *f)
{
    const uint8_t num = v->buf[15];
    if (!v->active) {
        return BOOT_ERR_STATE;
    }
    if (v->blocks && num == v->last_block) {
        return BOOT_OK; /* the same block again: acknowledged, not written twice */
    }
    if (v->blocks && num != (uint8_t)(v->last_block + 1u)) {
        return BOOT_ERR_ARGS;
    }
    if (v->blocks >= VPROTO_MAX_BLOCKS) {
        return BOOT_ERR_RANGE;
    }
    const uint32_t off = v->blocks * VPROTO_BLOCK;
    if ((off % BOOT_SECTOR_SIZE) == 0) {
        if (!f->supply_ok(f->ctx)) {
            return BOOT_ERR_SUPPLY;
        }
        const int st = f->erase(f->ctx, v->slot + off);
        if (st != BOOT_OK) {
            return st;
        }
    }
    const uint8_t *d = v->buf + VPROTO_DATA_OFFSET;
    const int st = f->program(f->ctx, v->slot + off, d, VPROTO_BLOCK);
    if (st != BOOT_OK) {
        return st;
    }
    v->crc = boot_crc32(v->crc, d, VPROTO_BLOCK);
    v->blocks++;
    v->last_block = num;
    return BOOT_OK;
}

static uint32_t frame(vproto *v, const flash_ops *f, uint8_t out[1][4])
{
    const uint8_t cmd = v->buf[14];
    const uint32_t len = v->n;
    if ((uint8_t)(v->sum - v->buf[len - 1u]) != v->buf[len - 1u]) {
        v->last_error = BOOT_ERR_CRC;
        return reply(out, cmd, false);
    }
    switch (cmd) {
    case VP_HELLO:
        return reply(out, cmd, true);
    case VP_MODEL:
        v->active = true;
        v->blocks = 0;
        v->crc = 0;
        v->after = VP_AFTER_NONE;
        return reply(out, cmd, true);
    case VP_DATA: {
        const int st = data_block(v, f);
        if (st != BOOT_OK) {
            v->last_error = st;
            return reply(out, cmd, false);
        }
        return reply(out, cmd, true);
    }
    case VP_END:
        v->after = (v->active && v->blocks) ? VP_AFTER_INSTALL : VP_AFTER_LEAVE;
        v->active = false;
        return reply(out, cmd, true);
    default:
        v->last_error = BOOT_ERR_ARGS;
        return reply(out, cmd, false);
    }
}

uint32_t vproto_feed(vproto *v, const flash_ops *f, const uint8_t ev[4], uint8_t out[1][4])
{
    if ((ev[0] & 0x0Fu) != 0x09u || ev[1] != 0x9Fu) {
        return 0;
    }
    const uint8_t byte = (uint8_t)((ev[2] & 0x0Fu) << 4 | (ev[3] & 0x0Fu));
    if (v->n >= sizeof v->buf) {
        resync(v);
    }
    v->buf[v->n++] = byte;
    v->sum = (uint8_t)(v->sum + byte);
    if (v->n <= sizeof HDR) {
        if (v->buf[v->n - 1u] != HDR[v->n - 1u]) {
            resync(v);
        }
        return 0;
    }
    const uint32_t need = v->buf[14] == VP_DATA ? VPROTO_DATA_LEN : VPROTO_CMD_LEN;
    if (v->n < need) {
        return 0;
    }
    const uint32_t r = frame(v, f, out);
    v->n = 0;
    v->sum = 0;
    return r;
}

int vproto_commit(const vproto *v, journal *j, const flash_ops *f)
{
    if (v->after != VP_AFTER_INSTALL || v->blocks == 0 || v->slot != BOOT_SLOT_B) {
        return BOOT_ERR_STATE;
    }
    return ub_install(j, f, v->blocks * VPROTO_BLOCK, true, v->crc, false, NULL);
}
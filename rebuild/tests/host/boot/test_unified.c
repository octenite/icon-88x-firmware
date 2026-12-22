/*
 * Host tests for the unified bootloader's pure modules (built with
 * BOOT_UNIFIED; research/UNIFIED-BOOTLOADER-DESIGN.md): the journal's image
 * records and FORGET (section 6), with power cuts at every operation.
 *
 * The flash model is the one of test_boot.c: a word can be programmed only
 * if erased (or to zero); erase works on 2 KB sectors; any operation outside
 * [BOOT_WRITE_LO, BOOT_WRITE_HI) is a violation; the n-th operation is left
 * half done and every later one fails until the test "restarts".
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "boot_layout.h"
#include "check.h"
#include "image.h"
#include "journal.h"
#include "proto.h"
#include "sysex7.h"
#include "slotcheck.h"
#include "swap.h"
#include "uflow.h"
#include "vproto.h"

#ifndef BOOT_UNIFIED
#error "test_unified needs BOOT_UNIFIED"
#endif

/* --- flash model (as test_boot.c) ------------------------------------------- */

#define FLASH_SIZE 0x40000u
static uint8_t flash[FLASH_SIZE];
static long ops, cut_at = -1;
static int power_lost, violations;
static uint32_t rng = 777;

static uint32_t rnd(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

static uint8_t *at(uint32_t a) { return &flash[a - BOOT_FLASH_BASE]; }

static const uint8_t *m_map(void *c, uint32_t a)
{
    (void)c;
    return at(a);
}

static int m_erase(void *c, uint32_t a)
{
    (void)c;
    if (power_lost) {
        return BOOT_ERR_FLASH;
    }
    if (a < BOOT_WRITE_LO || a >= BOOT_WRITE_HI || (a & (BOOT_SECTOR_SIZE - 1u))) {
        violations++;
        return BOOT_ERR_RANGE;
    }
    if (ops++ == cut_at) {
        for (uint32_t i = 0; i < BOOT_SECTOR_SIZE; i++) {
            at(a)[i] |= (uint8_t)rnd();
        }
        power_lost = 1;
        return BOOT_ERR_FLASH;
    }
    memset(at(a), 0xFF, BOOT_SECTOR_SIZE);
    return BOOT_OK;
}

static int m_program(void *c, uint32_t a, const uint8_t *src, uint32_t n)
{
    (void)c;
    if (power_lost) {
        return BOOT_ERR_FLASH;
    }
    if ((a & 3u) || (n & 3u) || n == 0 || n > BOOT_SECTOR_SIZE) {
        return BOOT_ERR_ARGS;
    }
    if (a < BOOT_WRITE_LO || a > BOOT_WRITE_HI - n) {
        violations++;
        return BOOT_ERR_RANGE;
    }
    for (uint32_t i = 0; i < n; i += 4u) {
        uint32_t old, val;
        memcpy(&old, at(a + i), 4);
        memcpy(&val, src + i, 4);
        if (ops++ == cut_at) {
            const uint32_t clear = old & ~val;
            const uint32_t now = old & ~(clear & rnd());
            memcpy(at(a + i), &now, 4);
            power_lost = 1;
            return BOOT_ERR_FLASH;
        }
        if (old != 0xFFFFFFFFu && val != 0) {
            return BOOT_ERR_FLASH;
        }
        old &= val;
        memcpy(at(a + i), &old, 4);
    }
    return memcmp(at(a), src, n) ? BOOT_ERR_MISMATCH : BOOT_OK;
}

static bool m_supply(void *c)
{
    (void)c;
    return true;
}

static const flash_ops FOPS = {m_map, m_erase, m_program, m_supply, 0};

static void flash_reset(void)
{
    memset(flash, 0xFF, sizeof flash);
    ops = 0;
    cut_at = -1;
    power_lost = 0;
    violations = 0;
}

static void restart(void)
{
    cut_at = -1;
    power_lost = 0;
}

/* --- journal image records ------------------------------------------------- */

static void test_img_records(void)
{
    journal j;
    flash_reset();
    journal_load(&j, &FOPS);
    CHECK(journal_img_count(&j) == 0);
    CHECK(journal_reserve(&j, &FOPS, 32) == BOOT_OK);
    CHECK(journal_append_image(&j, &FOPS, 136, 0xA1B2C3D4u) == BOOT_OK);
    CHECK(journal_img_count(&j) == 1 && journal_img_match(&j, 136, 0xA1B2C3D4u));
    CHECK(!journal_img_match(&j, 136, 0xA1B2C3D5u) && !journal_img_match(&j, 135, 0xA1B2C3D4u));

    journal k;
    journal_load(&k, &FOPS);
    CHECK(journal_img_count(&k) == 1 && journal_img_match(&k, 136, 0xA1B2C3D4u));

    /* a second and a third set: the oldest drops out (two live) */
    CHECK(journal_append_image(&k, &FOPS, 33, 0x00000001u) == BOOT_OK);
    CHECK(journal_append_image(&k, &FOPS, 196, 0xFFFFFFFFu) == BOOT_OK);
    journal_load(&j, &FOPS);
    CHECK(journal_img_count(&j) == 2);
    CHECK(!journal_img_match(&j, 136, 0xA1B2C3D4u));
    CHECK(journal_img_match(&j, 33, 1u) && journal_img_match(&j, 196, 0xFFFFFFFFu));

    /* other records between sets do not disturb complete sets */
    CHECK(journal_append(&j, &FOPS, JOURNAL_REC_SWAP, 34) == BOOT_OK);
    journal_load(&k, &FOPS);
    CHECK(journal_img_count(&k) == 2 && k.mode == JOURNAL_SWAP);

    /* FORGET retires every record */
    flash_reset();
    journal_load(&j, &FOPS);
    CHECK(journal_append_image(&j, &FOPS, 10, 0x1234u) == BOOT_OK);
    CHECK(journal_append(&j, &FOPS, JOURNAL_REC_FORGET, 0) == BOOT_OK);
    journal_load(&k, &FOPS);
    CHECK(journal_img_count(&k) == 0 && !journal_img_match(&k, 10, 0x1234u));
    CHECK(journal_append_image(&k, &FOPS, 11, 0x5678u) == BOOT_OK);
    journal_load(&j, &FOPS);
    CHECK(journal_img_count(&j) == 1 && journal_img_match(&j, 11, 0x5678u));

    /* a set broken by another record, or with a wrong tag, is never valid */
    flash_reset();
    journal_load(&j, &FOPS);
    CHECK(journal_append(&j, &FOPS, JOURNAL_REC_IMG_A, 0x000u | 50u) == BOOT_OK);
    CHECK(journal_append(&j, &FOPS, JOURNAL_REC_IMG_B, 0x111u) == BOOT_OK);
    CHECK(journal_append(&j, &FOPS, JOURNAL_REC_TRIAL, 0) == BOOT_OK);
    CHECK(journal_append(&j, &FOPS, JOURNAL_REC_IMG_C, 0x222u) == BOOT_OK);
    CHECK(journal_append(&j, &FOPS, JOURNAL_REC_IMG_D, 0x033u) == BOOT_OK);
    CHECK(journal_append(&j, &FOPS, JOURNAL_REC_IMG_A, 0x300u | 50u) == BOOT_OK);
    CHECK(journal_append(&j, &FOPS, JOURNAL_REC_IMG_B, 0x111u) == BOOT_OK);
    CHECK(journal_append(&j, &FOPS, JOURNAL_REC_IMG_C, 0x222u) == BOOT_OK);
    CHECK(journal_append(&j, &FOPS, JOURNAL_REC_IMG_D, 0x433u) == BOOT_OK); /* tag 4 != 3 */
    journal_load(&k, &FOPS);
    CHECK(journal_img_count(&k) == 0);
    CHECK(journal_append_image(&j, &FOPS, 0, 1) == BOOT_ERR_ARGS);
    CHECK(journal_append_image(&j, &FOPS, 256, 1) == BOOT_ERR_ARGS);
    CHECK(violations == 0);
}

/* A power cut at every operation of appending a set: afterwards the set is
 * either complete and exact, or absent; the earlier record survives. */
static void test_img_cuts(void)
{
    long n_ops = -1, partial = 0, complete = 0, absent = 0;
    for (long cut = 0;; cut++) {
        flash_reset();
        journal j;
        journal_load(&j, &FOPS);
        CHECK(journal_append_image(&j, &FOPS, 20, 0xCAFEF00Du) == BOOT_OK);
        ops = 0;
        cut_at = cut;
        journal_load(&j, &FOPS);
        const int r = journal_append_image(&j, &FOPS, 40, 0x0BADBEEFu);
        if (!power_lost) {
            CHECK(r == BOOT_OK);
            n_ops = ops;
            break;
        }
        restart();
        journal k;
        journal_load(&k, &FOPS);
        CHECK(journal_img_match(&k, 20, 0xCAFEF00Du));
        const bool has = journal_img_match(&k, 40, 0x0BADBEEFu);
        uint32_t n = journal_img_count(&k);
        if (has) {
            complete++;
        } else {
            absent++;
        }
        /* never a wrong record: every live record is one of the two */
        for (uint32_t i = 0; i < JOURNAL_IMG_LIVE; i++) {
            if (k.img[i].valid && !((k.img[i].blocks == 20 && k.img[i].crc == 0xCAFEF00Du) ||
                                    (k.img[i].blocks == 40 && k.img[i].crc == 0x0BADBEEFu))) {
                partial++;
            }
        }
        CHECK(n == (has ? 2u : 1u));
        /* and the journal still works: append again, it must now count */
        CHECK(journal_append_image(&k, &FOPS, 40, 0x0BADBEEFu) == BOOT_OK);
        journal_load(&j, &FOPS);
        CHECK(journal_img_match(&j, 40, 0x0BADBEEFu));
    }
    CHECK(partial == 0);
    CHECK(violations == 0);
    printf("image set: power cut at each of %ld operations: %ld complete, %ld absent, 0 wrong\n", n_ops, complete,
           absent);
}

/* Compaction carries the live records into the new sector, with the header
 * written last: a power cut at every operation of it loses no record. */
static void test_img_compaction_cuts(void)
{
    long n_ops = -1;
    for (long cut = 0;; cut++) {
        flash_reset();
        journal j;
        journal_load(&j, &FOPS);
        CHECK(journal_append_image(&j, &FOPS, 17, 0x11111111u) == BOOT_OK);
        CHECK(journal_append_image(&j, &FOPS, 18, 0x22222222u) == BOOT_OK);
        /* fill the active sector with completed trials to force a compaction */
        while (journal_free(&j) > 30u) {
            CHECK(journal_append(&j, &FOPS, JOURNAL_REC_TRIAL, 0) == BOOT_OK);
        }
        const uint32_t s0 = j.sector;
        ops = 0;
        cut_at = cut;
        const int r = journal_reserve(&j, &FOPS, 200);
        if (!power_lost) {
            CHECK(r == BOOT_OK && j.sector != s0);
            n_ops = ops;
            journal k;
            journal_load(&k, &FOPS);
            CHECK(k.sector != s0 && journal_img_count(&k) == 2);
            CHECK(journal_img_match(&k, 17, 0x11111111u) && journal_img_match(&k, 18, 0x22222222u));
            break;
        }
        restart();
        journal k;
        journal_load(&k, &FOPS);
        CHECK(journal_img_count(&k) == 2);
        CHECK(journal_img_match(&k, 17, 0x11111111u) && journal_img_match(&k, 18, 0x22222222u));
        CHECK(journal_reserve(&k, &FOPS, 200) == BOOT_OK);
        journal_load(&j, &FOPS);
        CHECK(journal_img_count(&j) == 2 && journal_free(&j) >= 200u);
    }
    CHECK(violations == 0);
    printf("compaction with records: power cut at each of %ld operations: no record lost\n", n_ops);
}

/* --- images ------------------------------------------------------------------- */

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

/* A headerless image, like stock: random body, sane vectors, no IMH1. */
static void make_raw(uint8_t *img, uint32_t len, uint32_t seed)
{
    rng = seed;
    for (uint32_t i = 0; i < len; i++) {
        img[i] = (uint8_t)rnd();
    }
    put32(img, 0x20003000u);
    put32(img + 4, BOOT_SLOT_A + 0x265u);
    memset(img + BOOT_HEADER_OFFSET, 0, 8); /* never IMH1 by accident */
}

/* An image of ours, with a header. */
static void make_hdr(uint8_t *img, uint32_t len, uint32_t seed)
{
    make_raw(img, len, seed);
    image_header h = {0};
    h.magic = IMAGE_MAGIC;
    h.header_version = IMAGE_HEADER_VERSION;
    h.header_size = sizeof h;
    h.kind = IMAGE_KIND_APP;
    h.link_addr = BOOT_SLOT_A;
    h.image_len = len;
    h.version[0] = 1;
    memcpy(img + BOOT_HEADER_OFFSET, &h, sizeof h);
    const uint32_t crc = image_crc(img, len);
    memcpy(img + IMAGE_CRC_FIELD_OFFSET, &crc, 4);
}

static void place(uint32_t base, const uint8_t *img, uint32_t len)
{
    memcpy(at(base), img, len);
}

static uint8_t img_a[BOOT_SLOT_SIZE], img_b[BOOT_SLOT_SIZE];

static void test_slotcheck(void)
{
    journal j;
    uint32_t len = 0;
    flash_reset();
    journal_load(&j, &FOPS);
    CHECK(slot_check(&FOPS, &j, BOOT_SLOT_A, &len) == SLOT_EMPTY);

    make_hdr(img_a, 0x3000, 5);
    place(BOOT_SLOT_A, img_a, 0x3000);
    CHECK(slot_check(&FOPS, &j, BOOT_SLOT_A, &len) == SLOT_RUN_HEADER && len == 0x3000);
    at(BOOT_SLOT_A + 0x2000)[0] ^= 1u;
    CHECK(slot_check(&FOPS, &j, BOOT_SLOT_A, &len) == SLOT_BAD_HEADER);

    /* stock-like, no record: runs (openness), its length from used sectors */
    flash_reset();
    journal_load(&j, &FOPS);
    make_raw(img_a, 69632, 6);
    place(BOOT_SLOT_A, img_a, 69632);
    CHECK(slot_check(&FOPS, &j, BOOT_SLOT_A, &len) == SLOT_RUN_NO_RECORD && len == 69632);
    /* with its record: runs by the record */
    CHECK(journal_append_image(&j, &FOPS, 136, boot_crc32(0, img_a, 69632)) == BOOT_OK);
    CHECK(slot_check(&FOPS, &j, BOOT_SLOT_A, &len) == SLOT_RUN_RECORD && len == 69632);
    /* decayed: one bit -> not started */
    at(BOOT_SLOT_A + 0x8000)[3] ^= 0x10u;
    CHECK(slot_check(&FOPS, &j, BOOT_SLOT_A, &len) == SLOT_BAD_RECORD);
    /* FORGET: judged by its vectors again (openness rule 2) */
    CHECK(journal_append(&j, &FOPS, JOURNAL_REC_FORGET, 0) == BOOT_OK);
    CHECK(slot_check(&FOPS, &j, BOOT_SLOT_A, &len) == SLOT_RUN_NO_RECORD);
    /* insane vectors, no record: empty */
    put32(at(BOOT_SLOT_A + 4), 0xFFFFFFFFu);
    CHECK(slot_check(&FOPS, &j, BOOT_SLOT_A, &len) == SLOT_EMPTY);
    /* insane vectors WITH a matching record (data uploaded, not a program for
     * this slot; found by ub_gate hardening, UB5): not started either */
    CHECK(journal_append_image(&j, &FOPS, 136, boot_crc32(0, at(BOOT_SLOT_A), 69632)) == BOOT_OK);
    CHECK(slot_check(&FOPS, &j, BOOT_SLOT_A, &len) == SLOT_EMPTY);
    put32(at(BOOT_SLOT_A + 4), 0x01020304u); /* even (no Thumb bit), outside slot A */
    CHECK(slot_check(&FOPS, &j, BOOT_SLOT_A, &len) == SLOT_BAD_RECORD);
    CHECK(violations == 0);
}

/* --- the vendor protocol ------------------------------------------------------ */

static vproto vp;
static uint8_t frame_buf[VPROTO_DATA_LEN];
static uint32_t acks_ok, acks_bad;
static uint8_t last_ack_cmd;

static uint32_t mk_frame(uint8_t cmd, uint8_t arg, const uint8_t *payload)
{
    static const uint8_t hdr[14] = {0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x1D, 0x03, 0x00, 0x49};
    uint32_t n = 0;
    memcpy(frame_buf, hdr, 14);
    n = 14;
    frame_buf[n++] = cmd;
    frame_buf[n++] = arg;
    if (cmd == VP_DATA) {
        frame_buf[n++] = 0;
        memcpy(frame_buf + n, payload, VPROTO_BLOCK);
        n += VPROTO_BLOCK;
    }
    uint8_t s = 0;
    for (uint32_t i = 0; i < n; i++) {
        s = (uint8_t)(s + frame_buf[i]);
    }
    frame_buf[n++] = s;
    return n;
}

/* Sends bytes as 9F events; skip = index of one byte to drop (or -1). */
static void send_bytes(const uint8_t *b, uint32_t n, long skip)
{
    for (uint32_t i = 0; i < n; i++) {
        if ((long)i == skip) {
            continue;
        }
        const uint8_t ev[4] = {0x09, 0x9F, (uint8_t)(b[i] >> 4), (uint8_t)(b[i] & 0xFu)};
        uint8_t out[1][4];
        if (vproto_feed(&vp, &FOPS, ev, out)) {
            CHECK(out[0][0] == 0x09 && out[0][1] == 0x9F);
            last_ack_cmd = out[0][2];
            if (out[0][3] == 0x00) {
                acks_ok++;
            } else {
                acks_bad++;
            }
        }
    }
}

static void send_frame(uint8_t cmd, uint8_t arg, const uint8_t *payload)
{
    const uint32_t n = mk_frame(cmd, arg, payload);
    send_bytes(frame_buf, n, -1);
}

/* A whole upload as iMap does it (hello, model, blocks numbered from
 * `base`, end). Returns acks_bad after it. */
static uint32_t upload(const uint8_t *img, uint32_t len, uint8_t base)
{
    acks_ok = acks_bad = 0;
    send_frame(VP_HELLO, 0, NULL);
    send_frame(VP_MODEL, 0x70, NULL);
    for (uint32_t b = 0; b * VPROTO_BLOCK < len; b++) {
        send_frame(VP_DATA, (uint8_t)(base + b), img + b * VPROTO_BLOCK);
    }
    send_frame(VP_END, 0, NULL);
    return acks_bad;
}

static void test_vproto(void)
{
    const uint32_t len = 9u * 512u * 4u; /* 9 sectors */
    /* iMap numbering (from 0) and usbflash numbering (from 1) */
    for (uint8_t base = 0; base < 2; base++) {
        flash_reset();
        vproto_init(&vp, BOOT_SLOT_B);
        make_raw(img_b, len, 40u + base);
        CHECK(upload(img_b, len, base) == 0);
        CHECK(acks_ok == 2u + len / 512u + 1u);
        CHECK(vp.after == VP_AFTER_INSTALL && vp.blocks == len / 512u);
        CHECK(memcmp(at(BOOT_SLOT_B), img_b, len) == 0);
        CHECK(vp.crc == boot_crc32(0, img_b, len));
        CHECK(at(BOOT_SLOT_A)[0] == 0xFFu); /* slot A untouched */
    }

    /* a resent block (lost ack) is acknowledged and not written twice; a
     * wrong number is refused; data before "model" is refused */
    flash_reset();
    vproto_init(&vp, BOOT_SLOT_B);
    make_raw(img_b, 0x1000, 50);
    acks_ok = acks_bad = 0;
    send_frame(VP_DATA, 0, img_b);
    CHECK(acks_bad == 1 && at(BOOT_SLOT_B)[0] == 0xFFu);
    send_frame(VP_MODEL, 0x70, NULL);
    send_frame(VP_DATA, 0, img_b);
    send_frame(VP_DATA, 0, img_b);
    CHECK(acks_bad == 1 && vp.blocks == 1);
    send_frame(VP_DATA, 5, img_b + 512);
    CHECK(acks_bad == 2 && vp.blocks == 1);
    for (uint32_t b = 1; b < 8; b++) {
        send_frame(VP_DATA, (uint8_t)b, img_b + b * 512);
    }
    CHECK(vp.blocks == 8 && memcmp(at(BOOT_SLOT_B), img_b, 0x1000) == 0);

    /* a bad sum is refused; garbage, a lost byte and a 0x55 storm resync */
    acks_ok = acks_bad = 0;
    uint32_t n = mk_frame(VP_HELLO, 0, NULL);
    frame_buf[n - 1] ^= 1u;
    send_bytes(frame_buf, n, -1);
    CHECK(acks_bad == 1);
    const uint8_t junk[] = {0x12, 0x55, 0x55, 0x34, 0x55, 0x1D, 0xFF};
    send_bytes(junk, sizeof junk, -1);
    for (int k = 0; k < 600; k++) {
        const uint8_t s = 0x55;
        send_bytes(&s, 1, -1);
        CHECK(vp.n <= VPROTO_DATA_LEN);
    }
    vp.n = 0;
    vp.sum = 0;
    n = mk_frame(VP_DATA, 8, img_b);
    send_bytes(frame_buf, n, 200); /* one byte lost in a data frame */
    send_frame(VP_HELLO, 0, NULL);
    send_frame(VP_HELLO, 0, NULL);
    CHECK(last_ack_cmd == VP_HELLO);
    CHECK(vp.blocks == 8); /* the damaged block was not written */
    send_frame(VP_DATA, 8, img_b); /* sent again: accepted */
    CHECK(vp.blocks == 9);

    /* a stand-alone end (iMap's window close): leave, nothing installed */
    vproto_init(&vp, BOOT_SLOT_B);
    acks_ok = acks_bad = 0;
    send_frame(VP_END, 0, NULL);
    CHECK(vp.after == VP_AFTER_LEAVE && acks_ok == 1);
    /* "model" then end with no block: leave too */
    send_frame(VP_MODEL, 0x70, NULL);
    send_frame(VP_END, 0, NULL);
    CHECK(vp.after == VP_AFTER_LEAVE);

    /* the block limit: 192 blocks (48 sectors), the 193rd refused */
    flash_reset();
    vproto_init(&vp, BOOT_SLOT_B);
    static uint8_t big[VPROTO_MAX_BLOCKS * 512u + 512u];
    make_raw(big, sizeof big, 60);
    CHECK(upload(big, sizeof big, 0) == 1);
    CHECK(vp.blocks == VPROTO_MAX_BLOCKS);
    CHECK(violations == 0);
}

/* Commit and swap: a stock-like image in slot A (no record), a new
 * headerless image uploaded; a power cut at every operation of the upload,
 * the commit and the swap; each start goes on from the journal. Afterwards
 * slot A holds the old or the new image, and it is runnable. */
static void test_vproto_install_cuts(void)
{
    const uint32_t old_len = 0x2800, new_len = 0x3C00;
    static uint8_t old_img[0x2800], new_img[0x3C00];
    make_raw(old_img, old_len, 70);
    make_raw(new_img, new_len, 71);
    long n_ops = -1, ended_new = 0, ended_old = 0;
    for (long cut = 0;; cut++) {
        flash_reset();
        place(BOOT_SLOT_A, old_img, old_len);
        journal j;
        journal_load(&j, &FOPS);
        ops = 0;
        cut_at = cut;
        vproto_init(&vp, BOOT_SLOT_B);
        upload(new_img, new_len, 0);
        int r = BOOT_ERR_STATE;
        if (!power_lost && vp.after == VP_AFTER_INSTALL) {
            r = vproto_commit(&vp, &j, &FOPS);
        }
        if (!power_lost && r == BOOT_OK && j.mode == JOURNAL_SWAP) {
            r = swap_run(&j, &FOPS);
        }
        const bool finished = !power_lost;
        restart();
        /* the next start: finish a swap the journal holds */
        journal_load(&j, &FOPS);
        if (j.mode == JOURNAL_SWAP) {
            CHECK(swap_run(&j, &FOPS) == BOOT_OK);
            journal_load(&j, &FOPS);
        }
        uint32_t len = 0;
        const slot_verdict v = slot_check(&FOPS, &j, BOOT_SLOT_A, &len);
        CHECK(SLOT_RUNNABLE(v));
        const bool is_new = memcmp(at(BOOT_SLOT_A), new_img, new_len) == 0;
        const bool is_old = memcmp(at(BOOT_SLOT_A), old_img, old_len) == 0;
        CHECK(is_new || is_old);
        if (is_new) {
            ended_new++;
            CHECK(v == SLOT_RUN_RECORD);
            CHECK(memcmp(at(BOOT_SLOT_B), old_img, old_len) == 0); /* the way back */
        } else {
            ended_old++;
        }
        if (finished) {
            CHECK(r == BOOT_OK && is_new);
            n_ops = ops;
            break;
        }
    }
    CHECK(violations == 0);
    printf("vendor-protocol install (%u -> %u bytes, headerless): power cut at each of %ld operations: "
           "%ld ended new, %ld old, all runnable\n",
           (unsigned)old_len, (unsigned)new_len, n_ops, ended_new, ended_old);
}

/* --- the start flow ----------------------------------------------------------- */

static void test_uflow(void)
{
    journal j;
    flow_result r;
    /* stock-like slot A, no record */
    flash_reset();
    make_raw(img_a, 69632, 80);
    place(BOOT_SLOT_A, img_a, 69632);
    r = ub_flow(&j, &FOPS, BOOT_REQ_NONE, 0, 0x0001, false);
    CHECK(r.action == FLOW_RUN_A);
    /* every update request wins over a good slot A */
    CHECK(ub_flow(&j, &FOPS, BOOT_REQ_NONE, 0, 0x0001, true).action == FLOW_UPDATE_MODE);  /* buttons */
    CHECK(ub_flow(&j, &FOPS, BOOT_REQ_NONE, 0, 0x0002, false).action == FLOW_UPDATE_MODE); /* stock's flag */
    CHECK(ub_flow(&j, &FOPS, BOOT_REQ_NONE, 0, 0xFFFF, false).action == FLOW_UPDATE_MODE); /* torn flag */
    CHECK(ub_flow(&j, &FOPS, BOOT_REQ_UPDATE, 0, 0x0001, false).action == FLOW_UPDATE_MODE);
    CHECK(ub_flow(&j, &FOPS, BOOT_REQ_VENDOR_UPDATE, 0, 0x0001, false).action == FLOW_UPDATE_MODE);
    /* a decayed recorded image: update mode, never a start */
    CHECK(journal_append_image(&j, &FOPS, 136, boot_crc32(0, img_a, 69632)) == BOOT_OK);
    CHECK(ub_flow(&j, &FOPS, BOOT_REQ_NONE, 0, 0x0001, false).action == FLOW_RUN_A);
    at(BOOT_SLOT_A + 0x100)[0] ^= 0x80u;
    CHECK(ub_flow(&j, &FOPS, BOOT_REQ_NONE, 0, 0x0001, false).action == FLOW_UPDATE_MODE);
    /* an empty slot A: update mode */
    flash_reset();
    CHECK(ub_flow(&j, &FOPS, BOOT_REQ_NONE, 0, 0x0001, false).action == FLOW_UPDATE_MODE);
    /* an unfinished swap is finished first, even with the buttons held */
    flash_reset();
    make_raw(img_a, 0x2000, 81);
    make_raw(img_b, 0x2000, 82);
    place(BOOT_SLOT_A, img_a, 0x2000);
    place(BOOT_SLOT_B, img_b, 0x2000);
    journal_load(&j, &FOPS);
    CHECK(journal_append_image(&j, &FOPS, 16, boot_crc32(0, img_a, 0x2000)) == BOOT_OK);
    CHECK(journal_append_image(&j, &FOPS, 16, boot_crc32(0, img_b, 0x2000)) == BOOT_OK);
    CHECK(journal_append(&j, &FOPS, JOURNAL_REC_SWAP, 4) == BOOT_OK);
    r = ub_flow(&j, &FOPS, BOOT_REQ_NONE, 0, 0x0001, true);
    CHECK(r.action == FLOW_RESET);
    CHECK(memcmp(at(BOOT_SLOT_A), img_b, 0x2000) == 0 && memcmp(at(BOOT_SLOT_B), img_a, 0x2000) == 0);
    CHECK(ub_flow(&j, &FOPS, BOOT_REQ_NONE, 0, 0x0001, false).action == FLOW_RUN_A);

    /* a trial that never confirms: three trial starts, then the return */
    flash_reset();
    make_hdr(img_a, 0x2000, 83);
    place(BOOT_SLOT_B, img_a, 0x2000); /* the previous image, now in B after an install */
    make_hdr(img_b, 0x2000, 84);
    image_header h;
    memcpy(&h, img_b + BOOT_HEADER_OFFSET, sizeof h);
    h.flags = IMAGE_FLAG_TRIAL;
    memcpy(img_b + BOOT_HEADER_OFFSET, &h, sizeof h);
    const uint32_t c = image_crc(img_b, 0x2000);
    memcpy(img_b + IMAGE_CRC_FIELD_OFFSET, &c, 4);
    place(BOOT_SLOT_A, img_b, 0x2000);
    journal_load(&j, &FOPS);
    CHECK(journal_append(&j, &FOPS, JOURNAL_REC_SWAP, 4u | 1u << 7) == BOOT_OK);
    for (uint32_t s = 0; s < 12; s++) {
        CHECK(journal_append(&j, &FOPS, JOURNAL_REC_STEP, s) == BOOT_OK);
    }
    CHECK(journal_append(&j, &FOPS, JOURNAL_REC_DONE, 0) == BOOT_OK);
    boot_request req = BOOT_REQ_NONE;
    uint32_t arg = 0, trial_runs = 0;
    for (int start = 0; start < 12; start++) {
        r = ub_flow(&j, &FOPS, req, arg, 0x0001, false);
        if (r.action == FLOW_RUN_A_TRIAL) {
            trial_runs++;
            req = BOOT_REQ_NONE; /* the image never confirms; the watchdog resets */
            arg = 0;
            continue;
        }
        if (r.action == FLOW_RUN_A) {
            break;
        }
        req = r.cell_req;
        arg = r.cell_arg;
    }
    CHECK(trial_runs == JOURNAL_MAX_TRIALS);
    CHECK(memcmp(at(BOOT_SLOT_A), img_a, 0x2000) == 0); /* the previous image is back */
    CHECK(j.outcome == JOURNAL_OUT_REVERTED);
    CHECK(violations == 0);
}

/* --- v2 protocol 3 ------------------------------------------------------------ */

static proto_state ps;
static proto_env env;
static journal jr;
static uint8_t reply_body[128];
static int reply_status;
static uint8_t reply_cmd, reply_seq, seq;
static uint32_t reply_len;

static int send_sysex(const uint8_t *sx, uint32_t n)
{
    uint8_t out[PROTO_MAX_REPLY_PACKETS][4];
    int frames = 0;
    for (uint32_t i = 0; i < n; i += 3u) {
        const uint32_t left = n - i;
        uint8_t pk[4] = {(uint8_t)(left > 3u ? 0x4u : 0x4u + left), 0, 0, 0};
        for (uint32_t k = 0; k < 3u && k < left; k++) {
            pk[1 + k] = sx[i + k];
        }
        const uint32_t k = proto_feed(&ps, &env, pk, out);
        if (!k) {
            continue;
        }
        frames++;
        uint8_t rsx[256];
        uint32_t m = 0;
        for (uint32_t p = 0; p < k; p++) {
            const uint8_t cin = out[p][0] & 0xFu;
            const uint32_t nb = cin == 0x4u ? 3u : cin - 0x4u;
            for (uint32_t b = 0; b < nb; b++) {
                rsx[m++] = out[p][1 + b];
            }
        }
        const int32_t r = sysex7_unpack(rsx + 6, m - 7, reply_body, sizeof reply_body);
        CHECK(r >= 7);
        reply_cmd = reply_body[0];
        reply_seq = reply_body[1];
        reply_status = reply_body[2];
        reply_len = (uint32_t)r - 7u;
    }
    return frames;
}

static int request(uint8_t cmd, const uint8_t *args, uint32_t n)
{
    uint8_t sx[512];
    const uint32_t m = proto_build_request(cmd, ++seq, args, n, sx, sizeof sx);
    reply_status = -1;
    CHECK_EQ_INT(send_sysex(sx, m), 1);
    CHECK_EQ_INT(reply_cmd, cmd | 0x40);
    return reply_status;
}

static int begin3(uint32_t len, uint32_t crc, int flags)
{
    uint8_t a[9];
    put32(a, len);
    put32(a + 4, crc);
    a[8] = (uint8_t)flags;
    return request(PROTO_BEGIN, a, flags < 0 ? 8u : 9u);
}

static int send_image(const uint8_t *img, uint32_t len)
{
    for (uint32_t off = 0; off < len; off += PROTO_MAX_DATA) {
        uint8_t a[4 + PROTO_MAX_DATA];
        const uint32_t n = len - off < PROTO_MAX_DATA ? len - off : PROTO_MAX_DATA;
        put32(a, off);
        memcpy(a + 4, img + off, n);
        const int st = request(PROTO_DATA, a, 4 + n);
        if (st != BOOT_OK) {
            return st;
        }
    }
    return BOOT_OK;
}

static void proto_start(void)
{
    proto_init(&ps);
    memset(&env, 0, sizeof env);
    env.flash = FOPS;
    env.loader_version[1] = 9;
    env.loader_version[2] = 5;
    env.journal = &jr;
    env.loader_crc = 0x5EED1234u;
    journal_load(&jr, &FOPS);
}

/* A start of the bootloader: the flow, which finishes a recorded swap. */
static void boot_once(void)
{
    flow_result r = ub_flow(&jr, &FOPS, BOOT_REQ_NONE, 0, 0x0001, false);
    if (r.action == FLOW_RESET) {
        r = ub_flow(&jr, &FOPS, BOOT_REQ_NONE, 0, 0x0001, false);
    }
    (void)r;
}

static void test_proto3(void)
{
    flash_reset();
    static uint8_t stock[0x3000], raw_img[0x2800], hdr_img[0x2400];
    make_raw(stock, sizeof stock, 90);
    place(BOOT_SLOT_A, stock, sizeof stock);
    proto_start();

    /* IDENTIFY: protocol 3, 8 more bytes: kind, bootloader CRC, verdicts, records */
    CHECK_EQ_INT(request(PROTO_IDENTIFY, NULL, 0), BOOT_OK);
    CHECK_EQ_INT(reply_len, 60);
    CHECK_EQ_INT(reply_body[3 + 4], 3);
    const uint8_t *x = reply_body + 3 + 52;
    uint32_t crc;
    memcpy(&crc, x + 1, 4);
    CHECK(x[0] == 1 && crc == 0x5EED1234u);
    CHECK(x[5] == SLOT_RUN_NO_RECORD && x[6] == SLOT_EMPTY && x[7] == 0);

    /* BEGIN refuses: a headerless length not a multiple of 512, unknown flags */
    CHECK_EQ_INT(begin3(0x2804, 1, 1), BOOT_ERR_ARGS);
    CHECK_EQ_INT(begin3(0x2800, 1, 2), BOOT_ERR_ARGS);

    /* a headerless image through v2: records for stock and for it, the swap */
    make_raw(raw_img, sizeof raw_img, 91);
    const uint32_t c_raw = boot_crc32(0, raw_img, sizeof raw_img);
    CHECK_EQ_INT(begin3(sizeof raw_img, c_raw, 1), BOOT_OK);
    CHECK_EQ_INT(send_image(raw_img, sizeof raw_img), BOOT_OK);
    CHECK_EQ_INT(request(PROTO_COMMIT, NULL, 0), BOOT_OK);
    CHECK(ps.after == PROTO_AFTER_RESET && jr.mode == JOURNAL_SWAP && journal_img_count(&jr) == 2);
    boot_once();
    CHECK(memcmp(at(BOOT_SLOT_A), raw_img, sizeof raw_img) == 0);
    CHECK(memcmp(at(BOOT_SLOT_B), stock, sizeof stock) == 0);
    CHECK(slot_check(&FOPS, &jr, BOOT_SLOT_A, NULL) == SLOT_RUN_RECORD);
    CHECK(slot_check(&FOPS, &jr, BOOT_SLOT_B, NULL) == SLOT_RUN_RECORD);

    /* SWAP_BACK: stock again in A, the headerless image in B */
    proto_start();
    CHECK_EQ_INT(request(PROTO_SWAP_BACK, NULL, 0), BOOT_OK);
    CHECK(ps.after == PROTO_AFTER_RESET);
    boot_once();
    CHECK(memcmp(at(BOOT_SLOT_A), stock, sizeof stock) == 0);
    CHECK(memcmp(at(BOOT_SLOT_B), raw_img, sizeof raw_img) == 0);
    CHECK(jr.outcome == JOURNAL_OUT_REVERTED);

    /* FORGET: no records; slot A judged by its vectors */
    proto_start();
    CHECK_EQ_INT(request(PROTO_FORGET, NULL, 0), BOOT_OK);
    CHECK(journal_img_count(&jr) == 0);
    CHECK(slot_check(&FOPS, &jr, BOOT_SLOT_A, NULL) == SLOT_RUN_NO_RECORD);
    /* SWAP_BACK refused now: B has neither header nor record */
    CHECK_EQ_INT(request(PROTO_SWAP_BACK, NULL, 0), BOOT_ERR_IMAGE);

    /* an image of ours, with a header asking for a trial, over stock */
    make_hdr(hdr_img, sizeof hdr_img, 92);
    image_header h;
    memcpy(&h, hdr_img + BOOT_HEADER_OFFSET, sizeof h);
    h.flags = IMAGE_FLAG_TRIAL;
    memcpy(hdr_img + BOOT_HEADER_OFFSET, &h, sizeof h);
    const uint32_t ic = image_crc(hdr_img, sizeof hdr_img);
    memcpy(hdr_img + IMAGE_CRC_FIELD_OFFSET, &ic, 4);
    proto_start();
    CHECK_EQ_INT(begin3(sizeof hdr_img, boot_crc32(0, hdr_img, sizeof hdr_img), -1), BOOT_OK);
    CHECK_EQ_INT(send_image(hdr_img, sizeof hdr_img), BOOT_OK);
    CHECK_EQ_INT(request(PROTO_COMMIT, NULL, 0), BOOT_OK);
    CHECK(jr.mode == JOURNAL_SWAP && jr.trial == 1);
    CHECK(journal_img_count(&jr) == 1); /* stock recorded first; ours has a header */
    boot_once();
    CHECK(jr.mode == JOURNAL_TRIAL && memcmp(at(BOOT_SLOT_A), hdr_img, sizeof hdr_img) == 0);
    /* downloads wait while the trial is open */
    proto_start();
    CHECK_EQ_INT(begin3(sizeof raw_img, c_raw, 1), BOOT_ERR_STATE);
    CHECK_EQ_INT(request(PROTO_FORGET, NULL, 0), BOOT_ERR_STATE);
    CHECK(violations == 0);
}

/* A headerless image through v2 over unrecorded stock, with a power cut at
 * every operation of the download, the commit and the swap. */
static void test_proto3_cuts(void)
{
    static uint8_t stock[0x2800], img[0x3000];
    make_raw(stock, sizeof stock, 95);
    make_raw(img, sizeof img, 96);
    const uint32_t c = boot_crc32(0, img, sizeof img);
    long n_ops = -1, ended_new = 0, ended_old = 0;
    for (long cut = 0;; cut++) {
        flash_reset();
        place(BOOT_SLOT_A, stock, sizeof stock);
        proto_start();
        ops = 0;
        cut_at = cut;
        int st = begin3(sizeof img, c, 1);
        if (st == BOOT_OK) {
            st = send_image(img, sizeof img);
        }
        if (st == BOOT_OK) {
            st = request(PROTO_COMMIT, NULL, 0);
        }
        if (st == BOOT_OK && jr.mode == JOURNAL_SWAP) {
            st = swap_run(&jr, &FOPS);
        }
        const bool finished = !power_lost;
        restart();
        journal_load(&jr, &FOPS);
        boot_once();
        const bool is_new = memcmp(at(BOOT_SLOT_A), img, sizeof img) == 0;
        const bool is_old = memcmp(at(BOOT_SLOT_A), stock, sizeof stock) == 0;
        CHECK(is_new || is_old);
        CHECK(SLOT_RUNNABLE(slot_check(&FOPS, &jr, BOOT_SLOT_A, NULL)));
        is_new ? ended_new++ : ended_old++;
        if (finished) {
            CHECK(st == BOOT_OK && is_new);
            n_ops = ops;
            break;
        }
    }
    CHECK(violations == 0);
    printf("v2 headerless install over unrecorded stock: power cut at each of %ld operations: "
           "%ld ended new, %ld old, all runnable\n",
           n_ops, ended_new, ended_old);
}

int main(void)
{
    test_proto3();
    test_proto3_cuts();
    test_uflow();
    test_img_records();
    test_img_cuts();
    test_img_compaction_cuts();
    test_slotcheck();
    test_vproto();
    test_vproto_install_cuts();
    CHECK_DONE();
}

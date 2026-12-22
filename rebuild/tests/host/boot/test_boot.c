/*
 * Host tests for the loader's pure modules (research/BOOTLOADER-PLAN.md
 * BL2): sysex7, CRC, image check, start decision, L1 install, protocol v2.
 *
 * The flash model below follows the chip's rules (RM 5.2.3): a word can be
 * programmed only if erased (all ones), unless the value is zero; erase
 * works on 2 KB sectors. It refuses, and records as a violation, any
 * operation outside [BOOT_WRITE_LO, BOOT_WRITE_HI). Power cuts: the n-th
 * operation is left half done (seeded random bits) and every later
 * operation fails, as if the power were gone, until the test "restarts".
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "boot_cell.h"
#include "boot_layout.h"
#include "check.h"
#include "decide.h"
#include "flow.h"
#include "journal.h"
#include "swap.h"
#include "image.h"
#include "install.h"
#include "proto.h"
#include "sysex7.h"

/* --- flash model ------------------------------------------------------------ */

#define FLASH_SIZE 0x40000u
static uint8_t flash[FLASH_SIZE];
static long ops, cut_at = -1;
static int power_lost, violations, supply_low;
static uint32_t rng = 12345;

static uint32_t rnd(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

static uint8_t *at(uint32_t a)
{
    return &flash[a - BOOT_FLASH_BASE];
}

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
    return !supply_low;
}

static const flash_ops FOPS = {m_map, m_erase, m_program, m_supply, 0};

static void flash_reset(void)
{
    memset(flash, 0xFF, sizeof flash);
    ops = 0;
    cut_at = -1;
    power_lost = 0;
    violations = 0;
    supply_low = 0;
}

/* --- images ------------------------------------------------------------------- */

static void put32(uint8_t *p, uint32_t v)
{
    memcpy(p, &v, 4);
}

static uint32_t img_flags; /* header flags for make_image (IMAGE_FLAG_TRIAL) */

/* An application image for slot A, len bytes, contents from seed. */
static uint32_t make_image(uint8_t *img, uint32_t len, uint32_t seed, uint8_t ver)
{
    rng = seed;
    for (uint32_t i = 0; i < len; i++) {
        img[i] = (uint8_t)rnd();
    }
    put32(img, 0x20017FF0u);
    put32(img + 4, BOOT_SLOT_A + 0x401u);
    image_header h = {0};
    h.magic = IMAGE_MAGIC;
    h.header_version = IMAGE_HEADER_VERSION;
    h.header_size = sizeof h;
    h.kind = IMAGE_KIND_APP;
    h.link_addr = BOOT_SLOT_A;
    h.image_len = len;
    h.version[0] = 1;
    h.version[2] = ver;
    h.flags = img_flags;
    memcpy(img + BOOT_HEADER_OFFSET, &h, sizeof h);
    const uint32_t crc = image_crc(img, len);
    memcpy(img + IMAGE_CRC_FIELD_OFFSET, &crc, 4);
    return boot_crc32(0, img, len);
}

static int slot_ok(uint32_t base)
{
    return image_check(at(base), BOOT_SLOT_SIZE, BOOT_SLOT_A, IMAGE_KIND_APP, NULL) == IMAGE_OK;
}

/* --- sysex7 and CRC ---------------------------------------------------------- */

static void test_sysex7_crc(void)
{
    CHECK_EQ_INT(boot_crc32(0, "123456789", 9), 0xCBF43926u);
    CHECK_EQ_INT(boot_crc32(boot_crc32(0, "1234", 4), "56789", 5), 0xCBF43926u);
    uint8_t in[300], packed[400], out[300];
    for (uint32_t n = 0; n <= 300; n++) {
        for (uint32_t i = 0; i < n; i++) {
            in[i] = (uint8_t)rnd();
        }
        const uint32_t m = sysex7_pack(in, n, packed);
        CHECK_EQ_INT(m, sysex7_packed_len(n));
        for (uint32_t i = 0; i < m; i++) {
            CHECK(packed[i] < 0x80u);
        }
        CHECK_EQ_INT(sysex7_unpack(packed, m, out, sizeof out), n);
        CHECK_MEM(in, out, n);
    }
    const uint8_t bad_hi[] = {0x00, 0x80};
    CHECK_EQ_INT(sysex7_unpack(bad_hi, 2, out, sizeof out), -1);
    const uint8_t bad_top[] = {0x02, 0x11}; /* top bit claimed for a missing byte */
    CHECK_EQ_INT(sysex7_unpack(bad_top, 2, out, sizeof out), -1);
    const uint8_t lone[] = {0x00};
    CHECK_EQ_INT(sysex7_unpack(lone, 1, out, sizeof out), -1);
    uint8_t big[16];
    memset(big, 0, sizeof big);
    CHECK_EQ_INT(sysex7_unpack(big, 16, out, 3), -1);
}

/* --- image check ---------------------------------------------------------------- */

static uint8_t img_a[BOOT_SLOT_SIZE], img_b[BOOT_SLOT_SIZE];

static void test_image(void)
{
    make_image(img_a, 0x4000, 1, 1);
    CHECK_EQ_INT(image_check(img_a, BOOT_SLOT_SIZE, BOOT_SLOT_A, IMAGE_KIND_APP, NULL), IMAGE_OK);
    CHECK_EQ_INT(image_check(img_a, BOOT_SLOT_SIZE, BOOT_SLOT_B, IMAGE_KIND_APP, NULL), IMAGE_BAD_LINK);
    CHECK_EQ_INT(image_check(img_a, BOOT_SLOT_SIZE, BOOT_SLOT_A, IMAGE_KIND_LOADER, NULL), IMAGE_BAD_HEADER);
    CHECK_EQ_INT(image_check(img_a, 0x3FFC, BOOT_SLOT_A, IMAGE_KIND_APP, NULL), IMAGE_BAD_LENGTH);
    img_a[0x3000] ^= 1;
    CHECK_EQ_INT(image_check(img_a, BOOT_SLOT_SIZE, BOOT_SLOT_A, IMAGE_KIND_APP, NULL), IMAGE_BAD_CRC);
    make_image(img_a, 0x4000, 1, 1);
    img_a[BOOT_HEADER_OFFSET] ^= 1;
    CHECK_EQ_INT(image_check(img_a, BOOT_SLOT_SIZE, BOOT_SLOT_A, IMAGE_KIND_APP, NULL), IMAGE_BAD_MAGIC);
    make_image(img_a, 0x4000, 1, 1);
    put32(img_a, 0x20018000u); /* stack over the request cell */
    CHECK_EQ_INT(image_check(img_a, BOOT_SLOT_SIZE, BOOT_SLOT_A, IMAGE_KIND_APP, NULL), IMAGE_BAD_VECTORS);
    make_image(img_a, 0x4000, 1, 1);
    put32(img_a + 4, BOOT_SLOT_A + 0x4001u); /* reset vector past the end */
    CHECK_EQ_INT(image_check(img_a, BOOT_SLOT_SIZE, BOOT_SLOT_A, IMAGE_KIND_APP, NULL), IMAGE_BAD_VECTORS);
    memset(img_a, 0xFF, sizeof img_a); /* erased slot */
    CHECK_EQ_INT(image_check(img_a, BOOT_SLOT_SIZE, BOOT_SLOT_A, IMAGE_KIND_APP, NULL), IMAGE_BAD_MAGIC);
    /* The CRC field is outside its own CRC. */
    make_image(img_a, 0x4000, 1, 1);
    image_header h;
    CHECK_EQ_INT(image_check(img_a, BOOT_SLOT_SIZE, BOOT_SLOT_A, IMAGE_KIND_APP, &h), IMAGE_OK);
    CHECK_EQ_INT(h.image_len, 0x4000);
}

/* --- request cell and decision ---------------------------------------------- */

static bool yes(void *c) { (void)c; return true; }
static bool no(void *c) { (void)c; return false; }
static int b_calls;
static bool counted_no(void *c) { (void)c; b_calls++; return false; }

static void test_cell_decide(void)
{
    boot_cell c;
    memset(&c, 0xA5, sizeof c);
    CHECK_EQ_INT(boot_cell_read(&c, NULL), BOOT_REQ_NONE);
    boot_cell_write(&c, BOOT_REQ_UPDATE, 0);
    CHECK_EQ_INT(boot_cell_read(&c, NULL), BOOT_REQ_UPDATE);
    c.arg ^= 1;
    CHECK_EQ_INT(boot_cell_read(&c, NULL), BOOT_REQ_NONE);
    boot_cell_write(&c, (boot_request)0x12345678u, 0);
    CHECK_EQ_INT(boot_cell_read(&c, NULL), BOOT_REQ_NONE);
    boot_cell_clear(&c);
    CHECK_EQ_INT(boot_cell_read(&c, NULL), BOOT_REQ_NONE);

    CHECK_EQ_INT(boot_decide(BOOT_REQ_NONE, true, no, 0), BOOT_RUN_A);
    CHECK_EQ_INT(boot_decide(BOOT_REQ_NONE, false, yes, 0), BOOT_INSTALL_B);
    CHECK_EQ_INT(boot_decide(BOOT_REQ_NONE, false, no, 0), BOOT_UPDATE_MODE);
    CHECK_EQ_INT(boot_decide(BOOT_REQ_UPDATE, true, yes, 0), BOOT_UPDATE_MODE);
    CHECK_EQ_INT(boot_decide(BOOT_REQ_VENDOR_UPDATE, true, yes, 0), BOOT_VENDOR_UPDATE);
    CHECK_EQ_INT(boot_decide(BOOT_REQ_INSTALLED, false, yes, 0), BOOT_UPDATE_MODE);
    CHECK_EQ_INT(boot_decide(BOOT_REQ_INSTALLED, true, yes, 0), BOOT_RUN_A);
    CHECK_EQ_INT(boot_decide(BOOT_REQ_FAULT, true, no, 0), BOOT_RUN_A);
    b_calls = 0;
    CHECK_EQ_INT(boot_decide(BOOT_REQ_NONE, true, counted_no, 0), BOOT_RUN_A);
    CHECK_EQ_INT(b_calls, 0); /* a normal start checks slot A only */
}

/* --- install ---------------------------------------------------------------------- */

static void test_install(void)
{
    flash_reset();
    make_image(img_a, 0x5000, 2, 1);
    make_image(img_b, 0x6000, 3, 2);
    memcpy(at(BOOT_SLOT_A), img_a, 0x5000);
    memcpy(at(BOOT_SLOT_B), img_b, 0x6000);
    CHECK_EQ_INT(install_copy(&FOPS, BOOT_SLOT_A, BOOT_SLOT_B, 0x6000), BOOT_OK);
    CHECK_MEM(at(BOOT_SLOT_A), img_b, 0x6000);
    CHECK(slot_ok(BOOT_SLOT_A));
    const long n_ops = ops;
    CHECK_EQ_INT(install_copy(&FOPS, BOOT_SLOT_A, BOOT_SLOT_B, 0x6000), BOOT_OK);
    CHECK_EQ_INT(ops, n_ops); /* equal already: nothing erased */
    CHECK_EQ_INT(violations, 0);

    /* Supply low: refused before any erase. */
    flash_reset();
    memcpy(at(BOOT_SLOT_A), img_a, 0x5000);
    memcpy(at(BOOT_SLOT_B), img_b, 0x6000);
    supply_low = 1;
    CHECK_EQ_INT(install_copy(&FOPS, BOOT_SLOT_A, BOOT_SLOT_B, 0x6000), BOOT_ERR_SUPPLY);
    CHECK_EQ_INT(ops, 0);
    CHECK(slot_ok(BOOT_SLOT_A));

    /* A power cut at every operation, then the start sequence until it
     * settles: A must end as the new image, and B is never changed. */
    long total;
    flash_reset();
    memcpy(at(BOOT_SLOT_A), img_a, 0x5000);
    memcpy(at(BOOT_SLOT_B), img_b, 0x6000);
    install_copy(&FOPS, BOOT_SLOT_A, BOOT_SLOT_B, 0x6000);
    total = ops;
    int bad = 0;
    for (long cut = 0; cut < total; cut++) {
        flash_reset();
        memcpy(at(BOOT_SLOT_A), img_a, 0x5000);
        memcpy(at(BOOT_SLOT_B), img_b, 0x6000);
        cut_at = cut;
        rng = (uint32_t)cut * 7919u + 1u;
        (void)install_copy(&FOPS, BOOT_SLOT_A, BOOT_SLOT_B, 0x6000);
        if (!power_lost) {
            bad++;
            continue;
        }
        /* restart */
        power_lost = 0;
        cut_at = -1;
        if (memcmp(at(BOOT_SLOT_B), img_b, 0x6000) != 0) {
            bad++;
        }
        const bool a_ok = slot_ok(BOOT_SLOT_A);
        const boot_action act = boot_decide(BOOT_REQ_NONE, a_ok, yes, 0);
        if (act == BOOT_INSTALL_B) {
            if (install_copy(&FOPS, BOOT_SLOT_A, BOOT_SLOT_B, 0x6000) != BOOT_OK) {
                bad++;
            }
        } else if (act != BOOT_RUN_A) {
            bad++;
        }
        if (!slot_ok(BOOT_SLOT_A) || (memcmp(at(BOOT_SLOT_A), img_b, 0x6000) && memcmp(at(BOOT_SLOT_A), img_a, 0x5000))) {
            bad++;
        }
    }
    CHECK_EQ_INT(bad, 0);
    CHECK_EQ_INT(violations, 0);
    fprintf(stderr, "install: power cut at each of %ld operations: all recovered\n", total);
}

/* --- protocol --------------------------------------------------------------------- */

static proto_state ps;
static proto_env env;
static uint8_t reply_body[128];
static int reply_status, reply_cmd, reply_seq;
static uint32_t reply_len; /* results after the status byte */

/* Sends one SysEx message (F0..F7) as USB-MIDI packets on cable c, then
 * decodes the reply. Returns the number of reply frames seen. */
static int send_sysex(const uint8_t *sx, uint32_t n, uint8_t cable)
{
    uint8_t out[PROTO_MAX_REPLY_PACKETS][4];
    int frames = 0;
    for (uint32_t i = 0; i < n; i += 3u) {
        const uint32_t left = n - i;
        uint8_t pk[4] = {(uint8_t)(cable << 4 | (left > 3u ? 0x4u : 0x4u + left)), 0, 0, 0};
        for (uint32_t j = 0; j < 3u && j < left; j++) {
            pk[1 + j] = sx[i + j];
        }
        const uint32_t k = proto_feed(&ps, &env, pk, out);
        if (!k) {
            continue;
        }
        frames++;
        uint8_t rsx[256];
        uint32_t m = 0;
        for (uint32_t p = 0; p < k; p++) {
            CHECK_EQ_INT(out[p][0] >> 4, cable);
            const uint8_t cin = out[p][0] & 0xFu;
            const uint32_t nb = cin == 0x4u ? 3u : cin - 0x4u;
            CHECK(nb >= 1 && nb <= 3);
            for (uint32_t j = 0; j < nb; j++) {
                rsx[m++] = out[p][1 + j];
            }
        }
        CHECK(m > 7 && rsx[0] == 0xF0 && rsx[m - 1] == 0xF7);
        const uint8_t pre[] = {0x1D, 0x03, 0x20, 0x29, 0x7E};
        CHECK_MEM(rsx + 1, pre, 5);
        const int32_t r = sysex7_unpack(rsx + 6, m - 7, reply_body, sizeof reply_body);
        CHECK(r >= 7);
        uint32_t crc;
        memcpy(&crc, reply_body + r - 4, 4);
        CHECK_EQ_INT(crc, boot_crc32(0, reply_body, (uint32_t)r - 4u));
        reply_cmd = reply_body[0];
        reply_seq = reply_body[1];
        reply_status = reply_body[2];
        reply_len = (uint32_t)r - 7u;
    }
    return frames;
}

static uint8_t seq;

static int request(uint8_t cmd, const uint8_t *args, uint32_t n)
{
    uint8_t sx[512];
    const uint32_t m = proto_build_request(cmd, ++seq, args, n, sx, sizeof sx);
    CHECK(m > 0);
    reply_status = -1;
    CHECK_EQ_INT(send_sysex(sx, m, 0), 1);
    CHECK_EQ_INT(reply_cmd, cmd | 0x40);
    CHECK_EQ_INT(reply_seq, seq);
    return reply_status;
}

static uint32_t res32(uint32_t off)
{
    uint32_t v;
    memcpy(&v, reply_body + 3 + off, 4);
    return v;
}

static int begin(uint32_t len, uint32_t crc)
{
    uint8_t a[8];
    put32(a, len);
    put32(a + 4, crc);
    return request(PROTO_BEGIN, a, 8);
}

static int data(uint32_t off, const uint8_t *d, uint32_t n)
{
    uint8_t a[4 + PROTO_MAX_DATA + 8];
    put32(a, off);
    memcpy(a + 4, d, n);
    return request(PROTO_DATA, a, 4 + n);
}

/* Sends img[0, len) in chunks; stops at the first error. */
static int send_image(const uint8_t *img, uint32_t len, uint32_t from)
{
    for (uint32_t off = from; off < len; off += PROTO_MAX_DATA) {
        const uint32_t n = len - off < PROTO_MAX_DATA ? len - off : PROTO_MAX_DATA;
        const int st = data(off, img + off, n);
        if (st != BOOT_OK) {
            return st;
        }
    }
    return BOOT_OK;
}

static void proto_reset(void)
{
    proto_init(&ps);
    memset(&env, 0, sizeof env);
    env.flash = FOPS;
    env.loader_version[1] = 9;
    env.reset_cause = 0x0C000000u;
}

static void test_proto(void)
{
    flash_reset();
    proto_reset();
    make_image(img_a, 0x5000, 4, 1);
    memcpy(at(BOOT_SLOT_A), img_a, 0x5000);
    const uint32_t len = 0x6100;
    const uint32_t crc = make_image(img_b, len, 5, 2);

    CHECK_EQ_INT(request(PROTO_IDENTIFY, NULL, 0), BOOT_OK);
    CHECK_EQ_INT(reply_len, 52);
    CHECK_EQ_INT(reply_body[3 + 4], PROTO_VERSION);
    CHECK_EQ_INT(reply_body[3 + 11], IMAGE_OK);     /* slot A status */
    CHECK_EQ_INT(res32(12), 0x5000);                /* slot A length */
    CHECK(reply_body[3 + 24] != IMAGE_OK);          /* slot B empty */
    CHECK_EQ_INT(res32(37), 0x0C000000u);           /* reset cause */

    /* State and argument errors. */
    CHECK_EQ_INT(data(0, img_b, 256), BOOT_ERR_STATE);
    CHECK_EQ_INT(request(PROTO_COMMIT, NULL, 0), BOOT_ERR_STATE);
    CHECK_EQ_INT(begin(BOOT_SLOT_SIZE + 4, 0), BOOT_ERR_ARGS);
    CHECK_EQ_INT(begin(BOOT_IMAGE_MAX + 4, 0), BOOT_ERR_ARGS);
    CHECK_EQ_INT(begin(0x101, 0), BOOT_ERR_ARGS);
    CHECK_EQ_INT(request(0x55, NULL, 0), BOOT_ERR_COMMAND);
    CHECK_EQ_INT(request(PROTO_IDENTIFY, (const uint8_t *)"x", 1), BOOT_ERR_ARGS);

    CHECK_EQ_INT(begin(len, crc), BOOT_OK);
    CHECK_EQ_INT(res32(0), 0);
    CHECK_EQ_INT(data(256, img_b + 256, 256), BOOT_ERR_GAP);
    CHECK_EQ_INT(data(2, img_b, 256), BOOT_ERR_RANGE);
    CHECK_EQ_INT(data(0, img_b, 3), BOOT_ERR_ARGS);
    CHECK_EQ_INT(data(len - 4, img_b, 8), BOOT_ERR_RANGE);
    CHECK_EQ_INT(send_image(img_b, 0x2000, 0), BOOT_OK);
    /* Resend of what arrived: acknowledged, not written again. */
    const long before = ops;
    CHECK_EQ_INT(data(0x1000, img_b + 0x1000, 256), BOOT_OK);
    CHECK_EQ_INT(ops, before);
    CHECK_EQ_INT(res32(0), 0x2000);
    /* Resend that differs: refused. */
    uint8_t wrong[256];
    memcpy(wrong, img_b + 0x1000, 256);
    wrong[7] ^= 0x40;
    CHECK_EQ_INT(data(0x1000, wrong, 256), BOOT_ERR_MISMATCH);
    /* Overlapping: part old, part new. */
    CHECK_EQ_INT(data(0x2000 - 128, img_b + 0x2000 - 128, 256), BOOT_OK);
    CHECK_EQ_INT(res32(0), 0x2000 + 128);
    /* A frame with a bad CRC: refused, nothing changes. */
    uint8_t sx[512];
    uint8_t args[4 + 256];
    put32(args, 0x2080);
    memcpy(args + 4, img_b + 0x2080, 256);
    uint32_t m = proto_build_request(PROTO_DATA, ++seq, args, sizeof args, sx, sizeof sx);
    sx[40] ^= 0x01;
    CHECK_EQ_INT(send_sysex(sx, m, 0), 1);
    CHECK_EQ_INT(reply_status, BOOT_ERR_FRAME);
    /* Resume: same BEGIN keeps what arrived. */
    CHECK_EQ_INT(begin(len, crc), BOOT_OK);
    CHECK_EQ_INT(res32(0), 0x2080);
    CHECK_EQ_INT(request(PROTO_STATUS, NULL, 0), BOOT_OK);
    CHECK_EQ_INT(reply_body[3], PROTO_RECEIVING);
    CHECK_EQ_INT(res32(9), 0x2080);
    CHECK_EQ_INT(request(PROTO_COMMIT, NULL, 0), BOOT_ERR_STATE); /* incomplete */
    CHECK_EQ_INT(send_image(img_b, len, 0x2080), BOOT_OK);
    CHECK(slot_ok(BOOT_SLOT_A));
    CHECK_MEM(at(BOOT_SLOT_A), img_a, 0x5000); /* untouched until COMMIT */

    /* READ_CRC of slot B and of a range. */
    uint8_t rc[9] = {1};
    put32(rc + 1, 0);
    put32(rc + 5, len);
    CHECK_EQ_INT(request(PROTO_READ_CRC, rc, 9), BOOT_OK);
    CHECK_EQ_INT(res32(0), crc);
    put32(rc + 5, BOOT_SLOT_SIZE + 1);
    CHECK_EQ_INT(request(PROTO_READ_CRC, rc, 9), BOOT_ERR_RANGE);
    rc[0] = 3;
    CHECK_EQ_INT(request(PROTO_READ_CRC, rc, 9), BOOT_ERR_ARGS);

    CHECK_EQ_INT(request(PROTO_COMMIT, NULL, 0), BOOT_OK);
    CHECK_EQ_INT(ps.after, PROTO_AFTER_RESET_INSTALLED);
    CHECK_MEM(at(BOOT_SLOT_A), img_b, len);
    CHECK(slot_ok(BOOT_SLOT_A));
    CHECK_EQ_INT(violations, 0);

    /* A complete image with a wrong CRC in BEGIN: refused at COMMIT, A kept. */
    proto_reset();
    make_image(img_a, 0x3000, 6, 3);
    CHECK_EQ_INT(begin(0x3000, 0x12345678u), BOOT_OK);
    CHECK_EQ_INT(send_image(img_a, 0x3000, 0), BOOT_OK);
    CHECK_EQ_INT(request(PROTO_COMMIT, NULL, 0), BOOT_ERR_CRC);
    CHECK_MEM(at(BOOT_SLOT_A), img_b, len);

    /* An image linked for slot B (wrong link address): refused. */
    proto_reset();
    uint8_t *wl = img_a;
    make_image(wl, 0x3000, 7, 3);
    image_header h;
    memcpy(&h, wl + BOOT_HEADER_OFFSET, sizeof h);
    h.link_addr = BOOT_SLOT_B;
    memcpy(wl + BOOT_HEADER_OFFSET, &h, sizeof h);
    const uint32_t c2 = image_crc(wl, 0x3000);
    memcpy(wl + IMAGE_CRC_FIELD_OFFSET, &c2, 4);
    CHECK_EQ_INT(begin(0x3000, boot_crc32(0, wl, 0x3000)), BOOT_OK);
    CHECK_EQ_INT(send_image(wl, 0x3000, 0), BOOT_OK);
    CHECK_EQ_INT(request(PROTO_COMMIT, NULL, 0), BOOT_ERR_IMAGE);
    CHECK_MEM(at(BOOT_SLOT_A), img_b, len);

    /* ABORT and RESET. */
    CHECK_EQ_INT(request(PROTO_ABORT, NULL, 0), BOOT_OK);
    CHECK_EQ_INT(request(PROTO_COMMIT, NULL, 0), BOOT_ERR_STATE);
    CHECK_EQ_INT(request(PROTO_RESET, NULL, 0), BOOT_OK);
    CHECK_EQ_INT(ps.after, PROTO_AFTER_RESET);

    /* Replies on the request's cable. */
    proto_reset();
    m = proto_build_request(PROTO_IDENTIFY, 9, NULL, 0, sx, sizeof sx);
    CHECK_EQ_INT(send_sysex(sx, m, 2), 1);

    /* Not ours: the iMap version query, stock's update request, another
     * maker's SysEx, a v2 frame with a wrong prefix byte. No reply. */
    const uint8_t q1[] = {0xF0, 0x1D, 0x03, 0x20, 0x29, 0x00, 0x01, 0x00, 0xF7};
    const uint8_t q2[] = {0xF0, 0x1D, 0x03, 0x20, 0x29, 0x00, 0x7F, 0x7F, 0xF7};
    const uint8_t q3[] = {0xF0, 0x43, 0x10, 0x4C, 0x00, 0x00, 0x7E, 0x00, 0xF7};
    CHECK_EQ_INT(send_sysex(q1, sizeof q1, 2), 0);
    CHECK_EQ_INT(send_sysex(q2, sizeof q2, 0), 0);
    CHECK_EQ_INT(send_sysex(q3, sizeof q3, 0), 0);
    m = proto_build_request(PROTO_IDENTIFY, 9, NULL, 0, sx, sizeof sx);
    sx[5] = 0x7D;
    CHECK_EQ_INT(send_sysex(sx, m, 0), 0);
    CHECK_EQ_INT(violations, 0);
}

static bool b_slot_ok(void *c)
{
    (void)c;
    return slot_ok(BOOT_SLOT_B);
}

/* A whole update through the protocol with a power cut at every flash
 * operation; after each cut, the start decision runs until the unit
 * settles. The result must always be a valid slot A holding the old or
 * the new image (constraint C6), and no operation may leave the slots. */
static void test_update_power_cuts(void)
{
    const uint32_t len = 0x3800;
    make_image(img_a, 0x2C00, 8, 1);
    const uint32_t crc = make_image(img_b, len, 9, 2);
    long total = 0;
    for (long cut = -1; cut < total || cut == -1; cut++) {
        flash_reset();
        proto_reset();
        memcpy(at(BOOT_SLOT_A), img_a, 0x2C00);
        cut_at = cut;
        rng = (uint32_t)cut * 104729u + 3u;
        int st = begin(len, crc);
        if (st == BOOT_OK) {
            st = send_image(img_b, len, 0);
        }
        if (st == BOOT_OK) {
            st = request(PROTO_COMMIT, NULL, 0);
        }
        if (cut == -1) {
            CHECK_EQ_INT(st, BOOT_OK);
            total = ops;
            CHECK_MEM(at(BOOT_SLOT_A), img_b, len);
            continue;
        }
        CHECK(power_lost);
        power_lost = 0;
        cut_at = -1;
        for (int boots = 0; boots < 3; boots++) {
            const boot_action act = boot_decide(BOOT_REQ_NONE, slot_ok(BOOT_SLOT_A), b_slot_ok, 0);
            if (act != BOOT_INSTALL_B) {
                CHECK_EQ_INT(act, BOOT_RUN_A);
                break;
            }
            CHECK_EQ_INT(install_copy(&FOPS, BOOT_SLOT_A, BOOT_SLOT_B, len), BOOT_OK);
        }
        const int ok_old = slot_ok(BOOT_SLOT_A) && !memcmp(at(BOOT_SLOT_A), img_a, 0x2C00);
        const int ok_new = slot_ok(BOOT_SLOT_A) && !memcmp(at(BOOT_SLOT_A), img_b, len);
        if (!(ok_old || ok_new)) {
            fprintf(stderr, "cut %ld: slot A is neither the old nor the new image\n", cut);
            check_failures++;
        }
    }
    CHECK_EQ_INT(violations, 0);
    fprintf(stderr, "update: power cut at each of %ld operations: all ended old or new\n", total);
}

/* Random packets: the parser must never read or write out of bounds (the
 * host build runs this with the sanitizers where the compiler has them)
 * and never touch flash outside the slots. */
static void test_fuzz(void)
{
    flash_reset();
    proto_reset();
    uint8_t out[PROTO_MAX_REPLY_PACKETS][4];
    rng = 99;
    for (long i = 0; i < 300000; i++) {
        uint8_t pk[4];
        const uint32_t r = rnd();
        pk[0] = (uint8_t)r;
        pk[1] = (uint8_t)(r >> 8);
        pk[2] = (uint8_t)(r >> 16);
        pk[3] = (uint8_t)(r >> 24);
        if ((r & 7u) == 0) {
            pk[1] = 0xF0;
        }
        if ((r & 0x1Fu) == 1) {
            pk[0] = 0x07;
            pk[3] = 0xF7;
        }
        (void)proto_feed(&ps, &env, pk, out);
    }
    /* Valid frames with random arguments. */
    for (long i = 0; i < 20000; i++) {
        uint8_t a[300], sx[512];
        const uint32_t n = rnd() % 270u;
        for (uint32_t k = 0; k < n; k++) {
            a[k] = (uint8_t)rnd();
        }
        const uint8_t cmd = (uint8_t)(1u + rnd() % 9u);
        if (cmd == PROTO_COMMIT || cmd == PROTO_RESET) {
            continue;
        }
        const uint32_t m = proto_build_request(cmd, (uint8_t)i, a, n, sx, sizeof sx);
        if (m) {
            send_sysex(sx, m, 0);
        }
    }
    CHECK_EQ_INT(violations, 0);
}

/* --- L2: journal, swap, start flow ------------------------------------------------- */

static journal jr;

static void test_journal(void)
{
    flash_reset();
    journal_load(&jr, &FOPS);
    CHECK_EQ_INT(jr.mode, JOURNAL_IDLE);
    CHECK_EQ_INT(jr.sector, 0);
    CHECK_EQ_INT(ops, 0); /* loading writes nothing */
    CHECK_EQ_INT(journal_append(&jr, &FOPS, JOURNAL_REC_SWAP, 5u | 1u << 7), BOOT_OK);
    CHECK_EQ_INT(jr.sector, BOOT_JOURNAL);
    CHECK_EQ_INT(jr.mode, JOURNAL_SWAP);
    for (uint32_t s = 0; s < 15; s++) {
        CHECK_EQ_INT(journal_append(&jr, &FOPS, JOURNAL_REC_STEP, s), BOOT_OK);
    }
    CHECK_EQ_INT(journal_append(&jr, &FOPS, JOURNAL_REC_DONE, 0), BOOT_OK);
    CHECK_EQ_INT(jr.mode, JOURNAL_TRIAL);
    CHECK_EQ_INT(journal_append(&jr, &FOPS, JOURNAL_REC_TRIAL, 0), BOOT_OK);
    journal j2;
    journal_load(&j2, &FOPS);
    CHECK_EQ_INT(j2.mode, JOURNAL_TRIAL);
    CHECK_EQ_INT(j2.trials, 1);
    CHECK_EQ_INT(j2.n, 5);
    CHECK_EQ_INT(j2.next, jr.next);
    /* A torn word is skipped; the next record goes after it. */
    const uint32_t torn = journal_word(jr.sector, JOURNAL_REC_TRIAL, 0) & 0xFFFF00FFu;
    memcpy(at(jr.next), &torn, 4);
    journal_load(&j2, &FOPS);
    CHECK_EQ_INT(j2.trials, 1);
    CHECK_EQ_INT(j2.skipped, 1);
    CHECK_EQ_INT(journal_append(&j2, &FOPS, JOURNAL_REC_CONFIRM, 0), BOOT_OK);
    journal_load(&jr, &FOPS);
    CHECK_EQ_INT(jr.mode, JOURNAL_IDLE);
    CHECK_EQ_INT(jr.outcome, JOURNAL_OUT_CONFIRMED);
    /* A record copied into the other sector does not count there. */
    const uint32_t w = journal_word(BOOT_JOURNAL, JOURNAL_REC_HDR, 7);
    memcpy(at(BOOT_JOURNAL + BOOT_SECTOR_SIZE), &w, 4);
    journal_load(&j2, &FOPS);
    CHECK_EQ_INT(j2.sector, BOOT_JOURNAL);
    memset(at(BOOT_JOURNAL + BOOT_SECTOR_SIZE), 0xFF, 4);
    /* Compaction: only in IDLE, into the other sector, newer generation. */
    CHECK_EQ_INT(journal_reserve(&jr, &FOPS, JOURNAL_SECTOR_WORDS), BOOT_ERR_ARGS);
    CHECK_EQ_INT(journal_reserve(&jr, &FOPS, journal_free(&jr) + 1u), BOOT_OK);
    CHECK_EQ_INT(jr.sector, BOOT_JOURNAL + BOOT_SECTOR_SIZE);
    CHECK_EQ_INT(jr.gen, 1);
    journal_load(&j2, &FOPS);
    CHECK_EQ_INT(j2.sector, BOOT_JOURNAL + BOOT_SECTOR_SIZE);
    CHECK_EQ_INT(j2.mode, JOURNAL_IDLE);
    CHECK_EQ_INT(journal_append(&jr, &FOPS, JOURNAL_REC_SWAP, 2), BOOT_OK);
    CHECK_EQ_INT(journal_reserve(&jr, &FOPS, journal_free(&jr) + 1u), BOOT_ERR_STATE); /* never mid-swap */
    /* Generations wrap modulo 4096. */
    flash_reset();
    journal_load(&jr, &FOPS);
    jr.gen = 0xFFF;
    CHECK_EQ_INT(journal_reserve(&jr, &FOPS, 1), BOOT_OK); /* blank: first sector, gen 0 */
    jr.gen = 0xFFF;
    {
        const uint32_t h = journal_word(BOOT_JOURNAL, JOURNAL_REC_HDR, 0xFFF);
        memset(at(BOOT_JOURNAL), 0xFF, BOOT_SECTOR_SIZE);
        memcpy(at(BOOT_JOURNAL), &h, 4);
    }
    journal_load(&jr, &FOPS);
    CHECK_EQ_INT(jr.gen, 0xFFF);
    CHECK_EQ_INT(journal_append(&jr, &FOPS, JOURNAL_REC_CONFIRM, 0), BOOT_OK); /* ignored in IDLE */
    CHECK_EQ_INT(journal_reserve(&jr, &FOPS, JOURNAL_SECTOR_WORDS - 1u), BOOT_OK);
    journal_load(&j2, &FOPS);
    CHECK_EQ_INT(j2.sector, BOOT_JOURNAL + BOOT_SECTOR_SIZE);
    CHECK_EQ_INT(j2.gen, 0);
    CHECK_EQ_INT(violations, 0);
}

static void test_swap(void)
{
    flash_reset();
    img_flags = 0;
    make_image(img_a, 0x2900, 11, 1); /* 6 sectors */
    make_image(img_b, 0x1C00, 12, 2); /* 4 sectors */
    memcpy(at(BOOT_SLOT_A), img_a, 0x2900);
    memcpy(at(BOOT_SLOT_B), img_b, 0x1C00);
    uint8_t a0[0x3000], b0[0x3000];
    memcpy(a0, at(BOOT_SLOT_A), sizeof a0);
    memcpy(b0, at(BOOT_SLOT_B), sizeof b0);
    journal_load(&jr, &FOPS);
    CHECK_EQ_INT(journal_append(&jr, &FOPS, JOURNAL_REC_SWAP, 6), BOOT_OK);
    const long before = ops;
    CHECK_EQ_INT(swap_run(&jr, &FOPS), BOOT_OK);
    CHECK_EQ_INT(jr.mode, JOURNAL_IDLE);
    CHECK_MEM(at(BOOT_SLOT_A), b0, 6 * BOOT_SECTOR_SIZE);
    CHECK_MEM(at(BOOT_SLOT_B), a0, 6 * BOOT_SECTOR_SIZE);
    CHECK(slot_ok(BOOT_SLOT_A) && slot_ok(BOOT_SLOT_B));
    (void)before;
    /* Run again: everything back. */
    CHECK_EQ_INT(journal_append(&jr, &FOPS, JOURNAL_REC_SWAP, 6u | 1u << 6), BOOT_OK);
    CHECK_EQ_INT(swap_run(&jr, &FOPS), BOOT_OK);
    CHECK_EQ_INT(jr.outcome, JOURNAL_OUT_REVERTED);
    CHECK_MEM(at(BOOT_SLOT_A), a0, 6 * BOOT_SECTOR_SIZE);
    CHECK_MEM(at(BOOT_SLOT_B), b0, 6 * BOOT_SECTOR_SIZE);
    CHECK_EQ_INT(swap_sectors(0x800), 1);
    CHECK_EQ_INT(swap_sectors(0x801), 2);
    CHECK_EQ_INT(BOOT_IMAGE_MAX, 43u * 0x800u);
    CHECK_EQ_INT(violations, 0);
}

/* The unit after power-on or reset, until it settles: boot_flow, then what
 * the started image does. `good`: the image on trial answers a version
 * query and confirms (cell CONFIRM, reset); otherwise it never confirms and
 * the watchdog resets it. Returns the last action (RUN_A when settled);
 * *trial_runs counts starts with the watchdog. */
static int boots_watchdog;

static flow_action settle(bool new_is_good, const uint8_t *new_img, uint32_t new_len, int *trial_runs)
{
    boot_request req = BOOT_REQ_NONE;
    uint32_t arg = 0;
    for (int i = 0; i < 60; i++) {
        const flow_result r = boot_flow(&jr, &FOPS, req, arg);
        if (power_lost) {
            return FLOW_RESET; /* the caller restarts */
        }
        req = BOOT_REQ_NONE;
        arg = 0;
        switch (r.action) {
        case FLOW_RESET:
            req = r.cell_req;
            arg = r.cell_arg;
            continue;
        case FLOW_RUN_A_TRIAL: {
            (*trial_runs)++;
            const bool is_new = !memcmp(at(BOOT_SLOT_A), new_img, new_len);
            if (is_new && new_is_good) {
                req = BOOT_REQ_CONFIRM;
            } else {
                boots_watchdog++; /* never confirms: the watchdog resets it */
            }
            continue;
        }
        default:
            return r.action;
        }
    }
    return FLOW_RESET; /* did not settle */
}

/* A whole L2 update with a power cut at every flash operation (download,
 * COMMIT's journal records, the swap, the trial records, the confirmation
 * or the return), each cut followed by a restart that settles. Gate G6 for
 * L2: the unit always ends running a valid image; a good new image ends
 * installed and confirmed unless the cut came before COMMIT; an image that
 * never confirms always ends with the old image back in slot A. */
static void run_l2_cuts(bool good, uint32_t old_len, uint32_t new_len)
{
    img_flags = IMAGE_FLAG_TRIAL;
    make_image(img_a, old_len, 21, 1);
    const uint32_t crc = make_image(img_b, new_len, 22, 2);
    long total = 0;
    int bad = 0, ended_new = 0, ended_old = 0, max_trials = 0;
    for (long cut = -1; cut < total || cut == -1; cut++) {
        flash_reset();
        proto_reset();
        env.journal = &jr;
        journal_load(&jr, &FOPS);
        memcpy(at(BOOT_SLOT_A), img_a, old_len);
        cut_at = cut;
        rng = (uint32_t)cut * 2654435761u + 7u;
        int st = begin(new_len, crc);
        if (st == BOOT_OK) {
            st = send_image(img_b, new_len, 0);
        }
        if (st == BOOT_OK) {
            st = request(PROTO_COMMIT, NULL, 0);
        }
        int trial_runs = 0;
        flow_action act = FLOW_RESET;
        for (int power = 0; power < 4 && act == FLOW_RESET; power++) {
            if (power_lost) {
                power_lost = 0; /* power back; the cut happens once */
            }
            act = settle(good, img_b, new_len, &trial_runs);
        }
        if (cut == -1) {
            total = ops;
        }
        if (trial_runs > max_trials) {
            max_trials = trial_runs;
        }
        const bool is_old = slot_ok(BOOT_SLOT_A) && !memcmp(at(BOOT_SLOT_A), img_a, old_len);
        const bool is_new = slot_ok(BOOT_SLOT_A) && !memcmp(at(BOOT_SLOT_A), img_b, new_len);
        journal_load(&jr, &FOPS);
        const bool ok = act == FLOW_RUN_A && jr.mode == JOURNAL_IDLE && (good ? (is_new || is_old) : is_old) &&
                        trial_runs <= (int)JOURNAL_MAX_TRIALS + 1;
        if (!ok) {
            if (bad < 5) {
                fprintf(stderr, "L2 %s cut %ld: action %d, journal mode %d, old %d new %d, trial runs %d\n",
                        good ? "good" : "never-confirming", cut, act, jr.mode, is_old, is_new, trial_runs);
            }
            bad++;
        }
        ended_new += is_new;
        ended_old += is_old;
        if (cut == -1) {
            CHECK(good ? is_new : is_old);
            CHECK_EQ_INT(trial_runs, good ? 1 : (int)JOURNAL_MAX_TRIALS);
            CHECK_EQ_INT(jr.outcome, good ? JOURNAL_OUT_CONFIRMED : JOURNAL_OUT_REVERTED);
            if (good) {
                CHECK_MEM(at(BOOT_SLOT_B), img_a, old_len); /* the previous image kept */
            }
        }
    }
    CHECK_EQ_INT(bad, 0);
    CHECK_EQ_INT(violations, 0);
    fprintf(stderr, "L2 %s image (%u -> %u bytes): power cut at each of %ld operations: all settled "
            "(%d ended new, %d old; at most %d trial starts)\n", good ? "good" : "never-confirming",
            (unsigned)old_len, (unsigned)new_len, total, ended_new, ended_old, max_trials);
}

static void test_l2_flow(void)
{
    /* No journal, normal start: nothing written (G2), no trial. */
    flash_reset();
    img_flags = IMAGE_FLAG_TRIAL;
    make_image(img_a, 0x1800, 31, 1);
    memcpy(at(BOOT_SLOT_A), img_a, 0x1800);
    flow_result r = boot_flow(&jr, &FOPS, BOOT_REQ_NONE, 0);
    CHECK_EQ_INT(r.action, FLOW_RUN_A);
    CHECK_EQ_INT(ops, 0);
    /* A forged TRIAL_GO with an IDLE journal: a normal start, no watchdog (C4). */
    r = boot_flow(&jr, &FOPS, BOOT_REQ_TRIAL_GO, 1);
    CHECK_EQ_INT(r.action, FLOW_RUN_A);
    r = boot_flow(&jr, &FOPS, BOOT_REQ_CONFIRM, 0);
    CHECK_EQ_INT(r.action, FLOW_RUN_A);
    CHECK_EQ_INT(ops, 0);

    /* Protocol: downloads refused while on trial; IDENTIFY shows it. */
    flash_reset();
    proto_reset();
    env.journal = &jr;
    journal_load(&jr, &FOPS);
    memcpy(at(BOOT_SLOT_A), img_a, 0x1800);
    const uint32_t crc = make_image(img_b, 0x2000, 32, 2);
    CHECK_EQ_INT(begin(0x2000, crc), BOOT_OK);
    CHECK_EQ_INT(send_image(img_b, 0x2000, 0), BOOT_OK);
    CHECK_EQ_INT(request(PROTO_COMMIT, NULL, 0), BOOT_OK);
    CHECK_EQ_INT(ps.after, PROTO_AFTER_RESET);
    CHECK_EQ_INT(jr.mode, JOURNAL_SWAP);
    CHECK_EQ_INT(jr.n, 4);
    CHECK_EQ_INT(jr.trial, 1);
    CHECK_MEM(at(BOOT_SLOT_A), img_a, 0x1800); /* COMMIT moves nothing itself */
    CHECK_EQ_INT(begin(0x2000, crc), BOOT_ERR_STATE);
    r = boot_flow(&jr, &FOPS, BOOT_REQ_NONE, 0); /* the swap */
    CHECK_EQ_INT(r.action, FLOW_RESET);
    CHECK_EQ_INT(jr.mode, JOURNAL_TRIAL);
    CHECK_MEM(at(BOOT_SLOT_A), img_b, 0x2000);
    proto_reset();
    env.journal = &jr;
    CHECK_EQ_INT(begin(0x2000, crc), BOOT_ERR_STATE);
    CHECK_EQ_INT(data(0, img_b, 256), BOOT_ERR_STATE);
    CHECK_EQ_INT(request(PROTO_IDENTIFY, NULL, 0), BOOT_OK);
    CHECK_EQ_INT(reply_body[3 + 46], JOURNAL_TRIAL);
    CHECK_EQ_INT(reply_body[3 + 49], 4);
    /* Trial start in two boots: record (reset with TRIAL_GO), then run. */
    r = boot_flow(&jr, &FOPS, BOOT_REQ_NONE, 0);
    CHECK_EQ_INT(r.action, FLOW_RESET);
    CHECK_EQ_INT(r.cell_req, BOOT_REQ_TRIAL_GO);
    CHECK_EQ_INT(r.cell_arg, 1);
    const long before = ops;
    r = boot_flow(&jr, &FOPS, BOOT_REQ_TRIAL_GO, 1);
    CHECK_EQ_INT(r.action, FLOW_RUN_A_TRIAL);
    CHECK_EQ_INT(r.cell_req, BOOT_REQ_TRIAL);
    CHECK_EQ_INT(ops, before); /* the start with the watchdog writes nothing */
    /* A stale TRIAL_GO (wrong number): records the next trial start instead. */
    r = boot_flow(&jr, &FOPS, BOOT_REQ_TRIAL_GO, 7);
    CHECK_EQ_INT(r.action, FLOW_RESET);
    CHECK_EQ_INT(r.cell_arg, 2);
    /* Confirm. */
    r = boot_flow(&jr, &FOPS, BOOT_REQ_CONFIRM, 0);
    CHECK_EQ_INT(r.action, FLOW_RESET);
    r = boot_flow(&jr, &FOPS, BOOT_REQ_NONE, 0);
    CHECK_EQ_INT(r.action, FLOW_RUN_A);
    CHECK_EQ_INT(jr.outcome, JOURNAL_OUT_CONFIRMED);
    CHECK_MEM(at(BOOT_SLOT_B), img_a, 0x1800);
    /* The same image again: COMMIT finds it installed, nothing recorded. */
    proto_reset();
    env.journal = &jr;
    CHECK_EQ_INT(begin(0x2000, crc), BOOT_OK);
    CHECK_EQ_INT(send_image(img_b, 0x2000, 0), BOOT_OK);
    const uint32_t next = jr.next;
    CHECK_EQ_INT(request(PROTO_COMMIT, NULL, 0), BOOT_OK);
    CHECK_EQ_INT(jr.next, next);
    /* An image without the trial flag: swapped, no trial. */
    flash_reset();
    proto_reset();
    env.journal = &jr;
    journal_load(&jr, &FOPS);
    img_flags = 0;
    make_image(img_a, 0x1800, 33, 1);
    memcpy(at(BOOT_SLOT_A), img_a, 0x1800);
    const uint32_t c0 = make_image(img_b, 0x1000, 34, 2);
    CHECK_EQ_INT(begin(0x1000, c0), BOOT_OK);
    CHECK_EQ_INT(send_image(img_b, 0x1000, 0), BOOT_OK);
    CHECK_EQ_INT(request(PROTO_COMMIT, NULL, 0), BOOT_OK);
    CHECK_EQ_INT(boot_flow(&jr, &FOPS, BOOT_REQ_NONE, 0).action, FLOW_RESET);
    CHECK_EQ_INT(boot_flow(&jr, &FOPS, BOOT_REQ_NONE, 0).action, FLOW_RUN_A);
    CHECK_EQ_INT(jr.outcome, JOURNAL_OUT_INSTALLED);
    /* A trial image over an invalid slot A: nothing to return to, no trial. */
    flash_reset();
    proto_reset();
    env.journal = &jr;
    journal_load(&jr, &FOPS);
    img_flags = IMAGE_FLAG_TRIAL;
    const uint32_t c1 = make_image(img_b, 0x1000, 35, 2);
    CHECK_EQ_INT(begin(0x1000, c1), BOOT_OK);
    CHECK_EQ_INT(send_image(img_b, 0x1000, 0), BOOT_OK);
    CHECK_EQ_INT(request(PROTO_COMMIT, NULL, 0), BOOT_OK);
    CHECK_EQ_INT(jr.trial, 0);
    CHECK_EQ_INT(violations, 0);

    /* G6 for L2, exhaustively on small images, both kinds of image. */
    run_l2_cuts(true, 0x1400, 0x1900);
    run_l2_cuts(false, 0x1900, 0x1400);
}
int main(void)
{
    test_sysex7_crc();
    test_image();
    test_cell_decide();
    test_install();
    test_proto();
    test_update_power_cuts();
    test_fuzz();
    test_journal();
    test_swap();
    test_l2_flow();
    CHECK_DONE();
}

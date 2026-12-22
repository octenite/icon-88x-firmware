/*
 * Gate G9 for the unified bootloader (research/UNIFIED-BOOTLOADER-PLAN.md
 * section 11): the packet parsers and the flash-data parsers, driven with
 * random and mutated input. The same sources as the device build.
 *
 * Built twice:
 *   - by ctest (host.fuzz_unified), a short run without sanitizers;
 *   - by tests/host/boot/fuzz_wsl.sh under WSL with AddressSanitizer and
 *     UndefinedBehaviorSanitizer (MinGW has neither), a long run. The flash
 *     is a heap block of exactly its size, so a parser that reads past it
 *     is caught.
 *
 * Properties checked on every input:
 *   - no operation outside [BOOT_WRITE_LO, BOOT_WRITE_HI) (the flash model
 *     counts it as a violation);
 *   - the parsers' buffers stay inside their bounds (sanitizers, and the
 *     explicit length checks below);
 *   - slot A changes only through a complete, accepted install, and then
 *     holds exactly the bytes that install wrote into slot B;
 *   - the start flow always ends (no endless reset loop) with a valid action,
 *     whatever the journal sectors hold.
 *
 * usage: fuzz_unified [iterations-scale]   (default 1; the WSL run uses 50)
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "boot_layout.h"
#include "check.h"
#include "crc32.h"
#include "image.h"
#include "journal.h"
#include "proto.h"
#include "slotcheck.h"
#include "swap.h"
#include "sysex7.h"
#include "uflow.h"
#include "vproto.h"

#ifndef BOOT_UNIFIED
#error "fuzz_unified needs BOOT_UNIFIED"
#endif

#define FLASH_SIZE 0x40000u
static uint8_t *flash;
static long ops;
static int violations;
static uint64_t rs = 0x9E3779B97F4A7C15ull;

static uint32_t rnd(void)
{
    rs ^= rs << 13;
    rs ^= rs >> 7;
    rs ^= rs << 17;
    return (uint32_t)(rs >> 16);
}

static uint32_t below(uint32_t n) { return n ? rnd() % n : 0; }

static uint8_t *at(uint32_t a)
{
    if (a < BOOT_FLASH_BASE || a >= BOOT_FLASH_BASE + FLASH_SIZE) {
        fprintf(stderr, "map outside the flash: %#x\n", (unsigned)a);
        abort();
    }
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
    if (a < BOOT_WRITE_LO || a >= BOOT_WRITE_HI || (a & (BOOT_SECTOR_SIZE - 1u))) {
        violations++;
        return BOOT_ERR_RANGE;
    }
    ops++;
    memset(at(a), 0xFF, BOOT_SECTOR_SIZE);
    return BOOT_OK;
}

static int m_program(void *c, uint32_t a, const uint8_t *src, uint32_t n)
{
    (void)c;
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
        ops++;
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

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void make_raw(uint8_t *img, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++) {
        img[i] = (uint8_t)rnd();
    }
    put32(img, 0x20003000u);
    put32(img + 4, BOOT_SLOT_A + 0x265u);
    memset(img + BOOT_HEADER_OFFSET, 0, 8);
}

/* The rule of slotcheck.c, written again from the design (openness rule 2). */
static bool sane_vectors(const uint8_t *p)
{
    uint32_t sp, pc;
    memcpy(&sp, p, 4);
    memcpy(&pc, p + 4, 4);
    return sp > BOOT_RAM_BASE && sp <= BOOT_RAM_BASE + 0x18000u && !(sp & 3u) && (pc & 1u) &&
           (pc & ~1u) >= BOOT_SLOT_A + 8u && (pc & ~1u) < BOOT_SLOT_A + BOOT_SLOT_SIZE;
}

static void fresh(const uint8_t *a_img, uint32_t a_len)
{
    memset(flash, 0xFF, FLASH_SIZE);
    memcpy(at(BOOT_SLOT_A), a_img, a_len);
    ops = 0;
}

/* Starts the bootloader up to 8 times in a row, following FLOW_RESET and the
 * cell it leaves, as the chip would; every start must end in a valid action
 * and the chain must stop. */
static flow_result boot_chain(journal *j, boot_request req, uint32_t arg, uint16_t flag, bool buttons)
{
    flow_result r = {FLOW_UPDATE_MODE, BOOT_REQ_NONE, 0};
    for (int n = 0; n < 8; n++) {
        r = ub_flow(j, &FOPS, req, arg, flag, buttons);
        CHECK(r.action == FLOW_RUN_A || r.action == FLOW_RUN_A_TRIAL || r.action == FLOW_RESET ||
              r.action == FLOW_UPDATE_MODE);
        if (r.action != FLOW_RESET) {
            return r;
        }
        req = r.cell_req;
        arg = r.cell_arg;
    }
    /* a trial chain with no confirmation is at most a few starts long */
    CHECK(!"the start flow did not settle in 8 starts");
    return r;
}

/* --- the vendor protocol ------------------------------------------------------ */

static uint8_t stream[200000];
static uint32_t stream_len;

static void emit(const uint8_t *b, uint32_t n)
{
    if (stream_len + n <= sizeof stream) {
        memcpy(stream + stream_len, b, n);
        stream_len += n;
    }
}

static void vframe(uint8_t cmd, uint8_t arg, const uint8_t *payload)
{
    static const uint8_t hdr[14] = {0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
                                    0x55, 0x55, 0x55, 0x1D, 0x03, 0x00, 0x49};
    uint8_t f[VPROTO_DATA_LEN];
    uint32_t n = 14;
    memcpy(f, hdr, 14);
    f[n++] = cmd;
    f[n++] = arg;
    if (cmd == VP_DATA) {
        f[n++] = 0;
        memcpy(f + n, payload, VPROTO_BLOCK);
        n += VPROTO_BLOCK;
    }
    uint8_t s = 0;
    for (uint32_t i = 0; i < n; i++) {
        s = (uint8_t)(s + f[i]);
    }
    f[n++] = s;
    emit(f, n);
}

static void mutate(uint8_t *b, uint32_t *n, uint32_t max)
{
    const uint32_t k = 1 + below(6);
    for (uint32_t m = 0; m < k && *n; m++) {
        const uint32_t i = below(*n);
        switch (below(6)) {
        case 0: b[i] ^= (uint8_t)(1u << below(8)); break;             /* bit flip */
        case 1: b[i] = (uint8_t)rnd(); break;                          /* byte */
        case 2: memmove(b + i, b + i + 1, *n - i - 1); (*n)--; break;  /* lost byte */
        case 3:                                                        /* extra byte */
            if (*n < max) {
                memmove(b + i + 1, b + i, *n - i);
                b[i] = (uint8_t)rnd();
                (*n)++;
            }
            break;
        case 4: { /* a run duplicated (a resent or doubled stretch) */
            const uint32_t len = 1 + below(600);
            if (i + len <= *n && *n + len <= max) {
                memmove(b + i + len, b + i, *n - i);
                (*n) += len;
            }
            break;
        }
        default: *n = i; break; /* truncated */
        }
    }
}

static uint32_t vp_refused;

static uint32_t vp_feed_stream(vproto *v, const uint8_t *b, uint32_t n, bool random_events)
{
    uint32_t replies = 0;
    vp_refused = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint8_t ev[4] = {0x09, 0x9F, (uint8_t)(b[i] >> 4), (uint8_t)(b[i] & 0xFu)};
        if (random_events && below(50) == 0) {
            for (int k = 0; k < 4; k++) {
                ev[k] = (uint8_t)rnd();
            }
        }
        uint8_t out[1][4];
        const uint32_t k = vproto_feed(v, &FOPS, ev, out);
        CHECK(k <= 1u);
        CHECK(v->n <= VPROTO_DATA_LEN);
        CHECK(v->blocks <= VPROTO_MAX_BLOCKS);
        replies += k;
        vp_refused += k && out[0][3] != 0x00;
    }
    return replies;
}

static uint8_t old_img[0x10000], new_img[(VPROTO_MAX_BLOCKS + 3u) * 512u], slot_b_before[BOOT_SLOT_SIZE];

static void fuzz_vproto(long iters)
{
    long installs = 0, refused = 0;
    for (long it = 0; it < iters; it++) {
        const uint32_t old_len = 0x800u * (1 + below(16));
        make_raw(old_img, old_len);
        fresh(old_img, old_len);
        journal j;
        journal_load(&j, &FOPS);
        /* every tenth session is longer than the 192-block maximum */
        const uint32_t blocks = it % 10 == 0 ? VPROTO_MAX_BLOCKS + 1u + below(3) : 1 + below(40);
        make_raw(new_img, blocks * 512u);
        if (it % 7 == 3) { /* data, not a program for slot A */
            put32(new_img + 4, rnd() & ~1u);
        }
        stream_len = 0;
        const uint8_t base = (uint8_t)below(2);
        vframe(VP_HELLO, 0, NULL);
        vframe(VP_MODEL, (uint8_t)rnd(), NULL);
        /* blocks in order, some resent (a lost ack), sometimes one left out (a
         * lost frame); a reference model of the documented numbering rule
         * says what must be taken and what refused */
        const long skip = below(3) == 0 ? (long)below(blocks) : -1;
        uint32_t exp_blocks = 0, exp_refused = 0, first = 0;
        uint8_t exp_last = 0;
        for (uint32_t b = 0; b < blocks; b++) {
            if ((long)b == skip) {
                continue;
            }
            for (int rep = below(20) == 0 ? 2 : 1; rep > 0; rep--) {
                const uint8_t num = (uint8_t)(base + b);
                vframe(VP_DATA, num, new_img + b * 512u);
                if (exp_blocks && num == exp_last) {
                    continue;
                }
                if ((exp_blocks && num != (uint8_t)(exp_last + 1u)) || exp_blocks >= VPROTO_MAX_BLOCKS) {
                    exp_refused++;
                    continue;
                }
                if (!exp_blocks) {
                    first = b; /* the first block taken sets the numbering */
                }
                exp_blocks++;
                exp_last = num;
            }
        }
        vframe(VP_END, 0, NULL);
        const bool clean = below(4) == 0;
        const bool noisy = !clean && below(3) == 0;
        if (!clean) {
            mutate(stream, &stream_len, sizeof stream);
        }
        vproto v;
        vproto_init(&v, BOOT_SLOT_B);
        vp_feed_stream(&v, stream, stream_len, noisy);
        CHECK(violations == 0);
        CHECK(memcmp(at(BOOT_SLOT_A), old_img, old_len) == 0); /* nothing in A before the commit */
        if (clean) {
            /* intact frames: exactly what the reference model says is taken
             * and refused, and slot B holds the blocks taken, in order */
            CHECK(v.blocks == exp_blocks && vp_refused == exp_refused);
            if (memcmp(at(BOOT_SLOT_B), new_img + first * 512u, exp_blocks * 512u) != 0) {
                uint32_t d = 0;
                while (at(BOOT_SLOT_B)[d] == new_img[first * 512u + d]) {
                    d++;
                }
                fprintf(stderr, "session %ld: %u blocks, skip %ld, taken %u, first difference at %#x\n", it,
                        (unsigned)blocks, skip, (unsigned)exp_blocks, (unsigned)d);
                CHECK(!"slot B holds the blocks taken");
            }
        }
        if (v.after == VP_AFTER_INSTALL) {
            memcpy(slot_b_before, at(BOOT_SLOT_B), BOOT_SLOT_SIZE);
            const uint32_t got = v.blocks * 512u;
            CHECK(v.crc == boot_crc32(0, at(BOOT_SLOT_B), got));
            if (vproto_commit(&v, &j, &FOPS) == BOOT_OK) {
                boot_chain(&j, BOOT_REQ_NONE, 0, 0x0001, false);
                CHECK(memcmp(at(BOOT_SLOT_A), slot_b_before, got) == 0);
                /* runnable exactly when its vector table is one for slot A */
                CHECK(SLOT_RUNNABLE(slot_check(&FOPS, &j, BOOT_SLOT_A, NULL)) == sane_vectors(at(BOOT_SLOT_A)));
                installs++;
            } else {
                refused++;
                CHECK(memcmp(at(BOOT_SLOT_A), old_img, old_len) == 0);
            }
        }
        /* pure noise, as 9F events and as any events */
        stream_len = 0;
        const uint32_t nn = below(4000);
        for (uint32_t i = 0; i < nn; i++) {
            const uint8_t b = below(3) ? 0x55 : (uint8_t)rnd();
            emit(&b, 1);
        }
        vproto_init(&v, BOOT_SLOT_B);
        vp_feed_stream(&v, stream, stream_len, true);
        CHECK(violations == 0);
    }
    printf("vproto: %ld sessions (mutated, resent, noise): %ld installed exactly, %ld commits refused, "
           "no violation\n", iters, installs, refused);
}

/* --- v2 protocol 3 ------------------------------------------------------------ */

static proto_state ps;
static proto_env env;

static void proto_start(journal *j)
{
    proto_init(&ps);
    memset(&env, 0, sizeof env);
    env.flash = FOPS;
    env.loader_version[1] = 9;
    env.loader_version[2] = 5;
    env.journal = j;
    env.loader_crc = 0x5EED1234u;
    journal_load(j, &FOPS);
}

static void feed_sysex(const uint8_t *sx, uint32_t n, bool random_cin)
{
    uint8_t out[PROTO_MAX_REPLY_PACKETS][4];
    for (uint32_t i = 0; i < n; i += 3u) {
        const uint32_t left = n - i;
        uint8_t pk[4] = {(uint8_t)(left > 3u ? 0x4u : 0x4u + left), 0, 0, 0};
        if (random_cin && below(40) == 0) {
            pk[0] = (uint8_t)rnd();
        }
        for (uint32_t k = 0; k < 3u && k < left; k++) {
            pk[1 + k] = sx[i + k];
        }
        const uint32_t k = proto_feed(&ps, &env, pk, out);
        CHECK(k <= PROTO_MAX_REPLY_PACKETS);
        CHECK(ps.sx_len <= PROTO_MAX_SYSEX);
    }
}

static void request(uint8_t cmd, const uint8_t *args, uint32_t n, bool mutated)
{
    static uint8_t sx[4096];
    static uint8_t seq;
    uint32_t m = proto_build_request(cmd, ++seq, args, n, sx, 2048);
    if (mutated) {
        mutate(sx, &m, sizeof sx);
    }
    feed_sysex(sx, m, mutated);
}

static void fuzz_proto(long iters)
{
    long installs = 0;
    for (long it = 0; it < iters; it++) {
        const uint32_t old_len = 0x800u * (1 + below(12));
        make_raw(old_img, old_len);
        fresh(old_img, old_len);
        journal j;
        proto_start(&j);
        const uint32_t len = 512u * (1 + below(60));
        make_raw(new_img, len);
        const uint32_t crc = boot_crc32(0, new_img, len);
        const bool mut = below(3) == 0;
        uint8_t a[4 + PROTO_MAX_DATA + 8];
        put32(a, len);
        put32(a + 4, below(8) ? crc : rnd());
        a[8] = 1; /* headerless */
        request(PROTO_BEGIN, a, 9, mut && below(4) == 0);
        for (uint32_t off = 0; off < len; off += PROTO_MAX_DATA) {
            const uint32_t k = len - off < PROTO_MAX_DATA ? len - off : PROTO_MAX_DATA;
            put32(a, off);
            memcpy(a + 4, new_img + off, k);
            request(PROTO_DATA, a, 4 + k, mut && below(30) == 0);
        }
        /* random requests in between: any command, any arguments */
        for (int r = (int)below(4); r > 0; r--) {
            uint8_t x[300];
            const uint32_t n = below(sizeof x);
            for (uint32_t i = 0; i < n; i++) {
                x[i] = (uint8_t)rnd();
            }
            request((uint8_t)below(0x12), x, n > 2 * PROTO_MAX_DATA ? 2 * PROTO_MAX_DATA : n, below(2));
        }
        request(PROTO_COMMIT, NULL, 0, false);
        CHECK(violations == 0);
        if (ps.after != PROTO_AFTER_NONE) {
            boot_chain(&j, BOOT_REQ_NONE, 0, 0x0001, false);
            const bool is_new = memcmp(at(BOOT_SLOT_A), new_img, len) == 0;
            const bool is_old = memcmp(at(BOOT_SLOT_A), old_img, old_len) == 0;
            CHECK(is_new || is_old);
            CHECK(SLOT_RUNNABLE(slot_check(&FOPS, &j, BOOT_SLOT_A, NULL)));
            installs += is_new;
        } else {
            CHECK(memcmp(at(BOOT_SLOT_A), old_img, old_len) == 0);
        }
        /* raw noise as USB-MIDI packets */
        proto_start(&j);
        for (int p = (int)below(3000); p > 0; p--) {
            uint8_t pk[4], out[PROTO_MAX_REPLY_PACKETS][4];
            for (int k = 0; k < 4; k++) {
                pk[k] = (uint8_t)rnd();
            }
            if (below(2)) {
                pk[0] = (uint8_t)(0x4 + below(4));
            }
            CHECK(proto_feed(&ps, &env, pk, out) <= PROTO_MAX_REPLY_PACKETS);
            CHECK(ps.sx_len <= PROTO_MAX_SYSEX);
        }
        CHECK(violations == 0);
    }
    printf("v2: %ld sessions (mutated frames, wrong CRCs, random commands, noise): %ld installed, "
           "slot A always old or new and runnable, no violation\n", iters, installs);
}

/* --- flash data: the journal and the slots, whatever they hold ------------- */

static void fuzz_flash_data(long iters)
{
    long runs = 0, updates = 0;
    for (long it = 0; it < iters; it++) {
        const uint32_t a_len = 0x800u * (1 + below(8));
        make_raw(old_img, a_len);
        fresh(old_img, a_len);
        if (below(2)) {
            make_raw(new_img, a_len);
            memcpy(at(BOOT_SLOT_B), new_img, a_len);
        }
        /* a real journal history first (an install, maybe FORGET), then damage */
        journal j;
        journal_load(&j, &FOPS);
        if (below(2)) {
            proto_start(&j);
            uint8_t a[9];
            const uint32_t len = 512u * (1 + below(8));
            make_raw(new_img, len);
            put32(a, len);
            put32(a + 4, boot_crc32(0, new_img, len));
            a[8] = 1;
            request(PROTO_BEGIN, a, 9, false);
            for (uint32_t off = 0; off < len; off += PROTO_MAX_DATA) {
                uint8_t d[4 + PROTO_MAX_DATA];
                put32(d, off);
                memcpy(d + 4, new_img + off, PROTO_MAX_DATA);
                request(PROTO_DATA, d, 4 + PROTO_MAX_DATA, false);
            }
            request(PROTO_COMMIT, NULL, 0, false);
            if (below(2)) { /* a cut part-way through the swap: stop after some steps */
                journal_load(&j, &FOPS);
            } else {
                boot_chain(&j, BOOT_REQ_NONE, 0, 0x0001, false);
            }
        }
        uint8_t *jr = at(BOOT_JOURNAL);
        switch (below(4)) {
        case 0: /* random words anywhere in the journal */
            for (int k = (int)(1 + below(20)); k > 0; k--) {
                const uint32_t w = below(BOOT_JOURNAL_SIZE / 4u);
                put32(jr + 4u * w, rnd());
            }
            break;
        case 1: /* bits cleared (a program cut short) */
            for (int k = (int)(1 + below(40)); k > 0; k--) {
                jr[below(BOOT_JOURNAL_SIZE)] &= (uint8_t)rnd();
            }
            break;
        case 2: /* all random */
            for (uint32_t i = 0; i < BOOT_JOURNAL_SIZE; i++) {
                jr[i] = (uint8_t)rnd();
            }
            break;
        default: /* slot A damaged instead */
            at(BOOT_SLOT_A)[below(a_len)] ^= (uint8_t)(1u << below(8));
            break;
        }
        const boot_request reqs[] = {BOOT_REQ_NONE, BOOT_REQ_UPDATE, BOOT_REQ_TRIAL_GO, BOOT_REQ_CONFIRM,
                                     BOOT_REQ_TRIAL, BOOT_REQ_INSTALLED};
        const flow_result r = boot_chain(&j, reqs[below(6)], below(5), below(4) ? 0x0001 : (uint16_t)rnd(),
                                         below(8) == 0);
        uint32_t len = 0;
        (void)slot_check(&FOPS, &j, BOOT_SLOT_A, &len);
        (void)slot_check(&FOPS, &j, BOOT_SLOT_B, &len);
        CHECK(len <= BOOT_SLOT_SIZE);
        runs += r.action == FLOW_RUN_A || r.action == FLOW_RUN_A_TRIAL;
        updates += r.action == FLOW_UPDATE_MODE;
        CHECK(violations == 0);
    }
    printf("flash data: %ld damaged journals and slots: every start chain settled (%ld run slot A, %ld update "
           "mode), no violation\n", iters, runs, updates);
}

/* --- sysex7 ------------------------------------------------------------------- */

static void fuzz_sysex7(long iters)
{
    uint8_t in[600], out[600], back[700];
    for (long it = 0; it < iters; it++) {
        const uint32_t n = below(sizeof in);
        for (uint32_t i = 0; i < n; i++) {
            in[i] = (uint8_t)rnd();
        }
        const uint32_t cap = below(sizeof out + 1);
        const int32_t r = sysex7_unpack(in, n, out, cap);
        CHECK(r <= (int32_t)cap);
        const uint32_t m = below(400);
        const uint32_t p = sysex7_pack(in, m, back);
        CHECK(p == sysex7_packed_len(m) && p <= sizeof back);
        CHECK(sysex7_unpack(back, p, out, sizeof out) == (int32_t)m && memcmp(out, in, m) == 0);
        /* valid packed data into a heap block of exactly out_max bytes */
        const uint32_t small = below(m + 1);
        uint8_t *exact = malloc(small ? small : 1);
        const int32_t rs7 = sysex7_unpack(back, p, exact, small);
        CHECK(rs7 == (small >= m ? (int32_t)m : -1));
        free(exact);
    }
    printf("sysex7: %ld random inputs and output sizes, no overrun\n", iters);
}

int main(int argc, char **argv)
{
    const long scale = argc > 1 ? atol(argv[1]) : 1;
    flash = malloc(FLASH_SIZE);
    if (!flash) {
        return EXIT_FAILURE;
    }
    fuzz_sysex7(20000 * scale);
    fuzz_vproto(60 * scale);
    fuzz_proto(150 * scale);
    fuzz_flash_data(1500 * scale);
    free(flash);
    CHECK_DONE();
}

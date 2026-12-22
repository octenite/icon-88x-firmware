#include "journal.h"

#include "boot_layout.h"
#include "image.h"

#define S0 BOOT_JOURNAL
#define S1 (BOOT_JOURNAL + BOOT_SECTOR_SIZE)

uint32_t journal_word(uint32_t sector, uint32_t type, uint32_t arg)
{
    const uint8_t b[6] = {(uint8_t)sector, (uint8_t)(sector >> 8), (uint8_t)(sector >> 16),
                          (uint8_t)(sector >> 24), (uint8_t)type, (uint8_t)(arg & 0xFFFu)};
    const uint8_t hi = (uint8_t)(arg >> 8 & 0xFu);
    const uint32_t c = boot_crc32(boot_crc32(0, b, 6), &hi, 1);
    return (type & 0xFu) << 28 | (arg & 0xFFFu) << 16 | (c & 0xFFFFu);
}

static uint32_t rd32(const flash_ops *f, uint32_t a)
{
    const uint8_t *p = f->map(f->ctx, a);
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* type and arg of a valid record at word w of sector s, or false. */
static bool decode(uint32_t s, uint32_t w, uint32_t *type, uint32_t *arg)
{
    const uint32_t t = w >> 28, a = w >> 16 & 0xFFFu;
    if (t < JOURNAL_REC_HDR || t > JOURNAL_REC_LAST || journal_word(s, t, a) != w) {
        return false;
    }
    *type = t;
    *arg = a;
    return true;
}

#ifdef JOURNAL_HAS_IMG
/* A complete image set becomes the newest live record. */
static void img_push(journal *j, const journal_img *r)
{
    for (uint32_t i = 0; i + 1u < JOURNAL_IMG_LIVE; i++) {
        j->img[i] = j->img[i + 1u];
    }
    j->img[JOURNAL_IMG_LIVE - 1u] = *r;
    j->img_next_tag = (uint8_t)((r->tag + 1u) & 0xFu);
}

/* The image-record part of apply(): the four parts of a set must be
 * consecutive records, so any other record breaks a set in progress. */
static void apply_img(journal *j, uint32_t type, uint32_t arg)
{
    if (type < JOURNAL_REC_IMG_B || type > JOURNAL_REC_IMG_D) {
        j->img_stage = 0;
    }
    switch (type) {
    case JOURNAL_REC_IMG_A:
        j->img_pending.tag = (uint8_t)(arg >> 8 & 0xFu);
        j->img_pending.blocks = (uint16_t)(arg & 0xFFu);
        j->img_pending.crc = 0;
        j->img_stage = 1;
        break;
    case JOURNAL_REC_IMG_B:
        if (j->img_stage == 1) {
            j->img_pending.crc = (arg & 0xFFFu) << 20;
            j->img_stage = 2;
        } else {
            j->img_stage = 0;
        }
        break;
    case JOURNAL_REC_IMG_C:
        if (j->img_stage == 2) {
            j->img_pending.crc |= (arg & 0xFFFu) << 8;
            j->img_stage = 3;
        } else {
            j->img_stage = 0;
        }
        break;
    case JOURNAL_REC_IMG_D:
        if (j->img_stage == 3 && (arg >> 8 & 0xFu) == j->img_pending.tag && j->img_pending.blocks) {
            j->img_pending.crc |= arg & 0xFFu;
            j->img_pending.valid = 1;
            img_push(j, &j->img_pending);
        }
        j->img_stage = 0;
        break;
    case JOURNAL_REC_FORGET:
        for (uint32_t i = 0; i < JOURNAL_IMG_LIVE; i++) {
            j->img[i].valid = 0;
        }
        break;
    default:
        break;
    }
}
#endif

static void apply(journal *j, uint32_t type, uint32_t arg)
{
#ifdef JOURNAL_HAS_IMG
    apply_img(j, type, arg);
#endif
    switch (type) {
    case JOURNAL_REC_SWAP:
        j->mode = JOURNAL_SWAP;
        j->n = (uint8_t)(arg & 0x3Fu);
        j->revert = (uint8_t)(arg >> 6 & 1u);
        j->trial = (uint8_t)(arg >> 7 & 1u);
        j->steps = 0;
        break;
    case JOURNAL_REC_STEP:
        if (j->mode == JOURNAL_SWAP && arg == j->steps) {
            j->steps++;
        }
        break;
    case JOURNAL_REC_DONE:
        if (j->mode == JOURNAL_SWAP) {
            if (!j->revert && j->trial) {
                j->mode = JOURNAL_TRIAL;
                j->trials = 0;
                j->outcome = JOURNAL_OUT_INSTALLED;
            } else {
                j->mode = JOURNAL_IDLE;
                j->outcome = j->revert ? JOURNAL_OUT_REVERTED : JOURNAL_OUT_INSTALLED;
            }
        }
        break;
    case JOURNAL_REC_TRIAL:
        if (j->mode == JOURNAL_TRIAL && j->trials < 0xFFu) {
            j->trials++;
        }
        break;
    case JOURNAL_REC_CONFIRM:
        if (j->mode == JOURNAL_TRIAL) {
            j->mode = JOURNAL_IDLE;
            j->outcome = JOURNAL_OUT_CONFIRMED;
        }
        break;
    default:
        break;
    }
}

static bool header(const flash_ops *f, uint32_t s, uint32_t *gen)
{
    uint32_t t, a;
    if (!decode(s, rd32(f, s), &t, &a) || t != JOURNAL_REC_HDR) {
        return false;
    }
    *gen = a;
    return true;
}

static void clear_state(journal *j)
{
    j->sector = 0;
    j->next = 0;
    j->gen = 0;
    j->mode = JOURNAL_IDLE;
    j->n = 0;
    j->revert = 0;
    j->trial = 0;
    j->trials = 0;
    j->outcome = JOURNAL_OUT_NONE;
    j->steps = 0;
    j->skipped = 0;
#ifdef JOURNAL_HAS_IMG
    for (uint32_t i = 0; i < JOURNAL_IMG_LIVE; i++) {
        j->img[i].valid = 0;
        j->img[i].tag = 0;
        j->img[i].blocks = 0;
        j->img[i].crc = 0;
    }
    j->img_stage = 0;
    j->img_next_tag = 0;
    j->img_pending.valid = 0;
#endif
}

void journal_load(journal *j, const flash_ops *f)
{
    clear_state(j);
    uint32_t g0, g1;
    const bool v0 = header(f, S0, &g0), v1 = header(f, S1, &g1);
    uint32_t s;
    if (v0 && v1) {
        const uint32_t d = (g1 - g0) & 0xFFFu;
        s = (d != 0 && d < 0x800u) ? S1 : S0;
    } else if (v0) {
        s = S0;
    } else if (v1) {
        s = S1;
    } else {
        return; /* blank or unreadable: IDLE, nothing in progress */
    }
    j->sector = s;
    j->gen = (uint16_t)(s == S0 ? g0 : g1);
    j->next = s + BOOT_SECTOR_SIZE;
    for (uint32_t a = s + 4u; a < s + BOOT_SECTOR_SIZE; a += 4u) {
        const uint32_t w = rd32(f, a);
        uint32_t t, arg;
        if (w == 0xFFFFFFFFu) {
            j->next = a;
            break;
        }
        if (decode(s, w, &t, &arg) && t != JOURNAL_REC_HDR) {
            apply(j, t, arg);
        } else {
            j->skipped++;
#ifdef JOURNAL_HAS_IMG
            j->img_stage = 0; /* a torn word breaks an image set */
#endif
        }
    }
}

uint32_t journal_free(const journal *j)
{
    if (!j->sector) {
        return 0;
    }
    return (j->sector + BOOT_SECTOR_SIZE - j->next) / 4u;
}

#ifdef JOURNAL_HAS_IMG
static int put_word(const flash_ops *f, uint32_t a, uint32_t w)
{
    const uint8_t b[4] = {(uint8_t)w, (uint8_t)(w >> 8), (uint8_t)(w >> 16), (uint8_t)(w >> 24)};
    return f->program(f->ctx, a, b, 4);
}

/* Erases sector s, writes the live image records into words 1.. (carried
 * over by a compaction), then the header with generation gen into word 0
 * LAST: the new sector becomes the active one only once it already holds
 * the records, so a power cut never loses them. */
static int start_sector(journal *j, const flash_ops *f, uint32_t s, uint32_t gen)
{
    if (!f->supply_ok(f->ctx)) {
        return BOOT_ERR_SUPPLY;
    }
    int st = f->erase(f->ctx, s);
    if (st != BOOT_OK) {
        return st;
    }
    uint32_t a = s + 4u;
    for (uint32_t i = 0; i < JOURNAL_IMG_LIVE; i++) {
        const journal_img *r = &j->img[i];
        if (!r->valid) {
            continue;
        }
        const uint32_t args[4] = {(uint32_t)r->tag << 8 | (r->blocks & 0xFFu), r->crc >> 20 & 0xFFFu,
                                  r->crc >> 8 & 0xFFFu, (uint32_t)r->tag << 8 | (r->crc & 0xFFu)};
        for (uint32_t k = 0; k < 4u; k++, a += 4u) {
            st = put_word(f, a, journal_word(s, JOURNAL_REC_IMG_A + k, args[k]));
            if (st != BOOT_OK) {
                return st;
            }
        }
    }
    st = put_word(f, s, journal_word(s, JOURNAL_REC_HDR, gen & 0xFFFu));
    if (st != BOOT_OK) {
        return st;
    }
    j->sector = s;
    j->gen = (uint16_t)(gen & 0xFFFu);
    j->next = a;
    j->skipped = 0;
    j->img_stage = 0;
    return BOOT_OK;
}
#else
/* Erases sector s and writes its header with generation gen. */
static int start_sector(journal *j, const flash_ops *f, uint32_t s, uint32_t gen)
{
    if (!f->supply_ok(f->ctx)) {
        return BOOT_ERR_SUPPLY;
    }
    int st = f->erase(f->ctx, s);
    if (st != BOOT_OK) {
        return st;
    }
    const uint32_t w = journal_word(s, JOURNAL_REC_HDR, gen & 0xFFFu);
    const uint8_t b[4] = {(uint8_t)w, (uint8_t)(w >> 8), (uint8_t)(w >> 16), (uint8_t)(w >> 24)};
    st = f->program(f->ctx, s, b, 4);
    if (st != BOOT_OK) {
        return st;
    }
    j->sector = s;
    j->gen = (uint16_t)(gen & 0xFFFu);
    j->next = s + 4u;
    j->skipped = 0;
    return BOOT_OK;
}
#endif

int journal_reserve(journal *j, const flash_ops *f, uint32_t need)
{
    if (need + 1u + JOURNAL_CARRY_WORDS > JOURNAL_SECTOR_WORDS) {
        return BOOT_ERR_ARGS;
    }
    if (j->sector && journal_free(j) >= need) {
        return BOOT_OK;
    }
    if (j->mode != JOURNAL_IDLE) {
        return BOOT_ERR_STATE;
    }
    if (!j->sector) {
        return start_sector(j, f, S0, 0);
    }
    return start_sector(j, f, j->sector == S0 ? S1 : S0, (uint32_t)j->gen + 1u);
}

int journal_append(journal *j, const flash_ops *f, uint32_t type, uint32_t arg)
{
    if (!j->sector) {
        const int st = start_sector(j, f, S0, 0);
        if (st != BOOT_OK) {
            return st;
        }
    }
    if (j->next >= j->sector + BOOT_SECTOR_SIZE) {
        return BOOT_ERR_STATE;
    }
    const uint32_t w = journal_word(j->sector, type, arg);
    const uint8_t b[4] = {(uint8_t)w, (uint8_t)(w >> 8), (uint8_t)(w >> 16), (uint8_t)(w >> 24)};
    const int st = f->program(f->ctx, j->next, b, 4);
    j->next += 4u;
    if (st != BOOT_OK) {
#ifdef JOURNAL_HAS_IMG
        j->img_stage = 0; /* a skipped word breaks an image set */
#endif
        return st;
    }
    apply(j, type, arg);
    return BOOT_OK;
}

#ifdef JOURNAL_HAS_IMG
int journal_append_image(journal *j, const flash_ops *f, uint32_t blocks, uint32_t crc)
{
    if (blocks == 0u || blocks > 0xFFu) {
        return BOOT_ERR_ARGS;
    }
    const uint32_t tag = j->img_next_tag & 0xFu;
    const uint32_t args[4] = {tag << 8 | blocks, crc >> 20 & 0xFFFu, crc >> 8 & 0xFFFu, tag << 8 | (crc & 0xFFu)};
    for (uint32_t k = 0; k < 4u; k++) {
        const int st = journal_append(j, f, JOURNAL_REC_IMG_A + k, args[k]);
        if (st != BOOT_OK) {
            return st;
        }
    }
    const journal_img *r = &j->img[JOURNAL_IMG_LIVE - 1u];
    return r->valid && r->blocks == blocks && r->crc == crc ? BOOT_OK : BOOT_ERR_STATE;
}

bool journal_img_match(const journal *j, uint32_t blocks, uint32_t crc)
{
    for (uint32_t i = 0; i < JOURNAL_IMG_LIVE; i++) {
        if (j->img[i].valid && j->img[i].blocks == blocks && j->img[i].crc == crc) {
            return true;
        }
    }
    return false;
}

uint32_t journal_img_count(const journal *j)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < JOURNAL_IMG_LIVE; i++) {
        n += j->img[i].valid ? 1u : 0u;
    }
    return n;
}
#endif

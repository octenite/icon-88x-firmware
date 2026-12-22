/*
 * The install journal (plan 7.4), for install level L2. Pure C, through
 * flash_ops.
 *
 * Two 2 KB sectors at BOOT_JOURNAL, one active at a time. Each record is
 * one 32-bit word, appended into an erased word and never rewritten:
 *
 *   bits 31..28  type (1..6; 0 and 15 never valid, so erased and zeroed
 *                words are not records)
 *   bits 27..16  argument (12 bits)
 *   bits 15..0   check: CRC-32 of (sector base, type, argument), low half
 *
 * A word torn by a power cut fails its check and is skipped; the next
 * record goes into the next erased word. The check includes the sector
 * address, so a record can only count in the sector it was written to.
 *
 * Word 0 of a sector is its header (type HDR, argument = generation). The
 * active sector is the one with a valid header and the newer generation
 * (12-bit, compared modulo 4096). A sector is compacted (the other one
 * erased, a new header written into it) only while nothing is in progress,
 * before an install, and only if the free space could not hold the whole
 * install, its trial, a confirmation and a return (journal_reserve). So a
 * swap never has to compact.
 *
 * State, from replaying the records in order:
 *   IDLE   nothing in progress (also: a blank or unreadable journal)
 *   SWAP   a swap of n sectors is in progress, `steps` steps done
 *   TRIAL  the new image is on trial, `trials` starts used
 *
 * Ambiguity never leads to a trial (and so never to a watchdog): only a
 * complete SWAP_BEGIN(trial) ... DONE sequence puts the journal in TRIAL.
 */
#ifndef BOOT_JOURNAL_H
#define BOOT_JOURNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "boot_layout.h"
#include "flash_ops.h"

enum {
    JOURNAL_REC_HDR = 1,     /* arg: generation */
    JOURNAL_REC_SWAP = 2,    /* arg: n [5:0], revert [6], trial [7] */
    JOURNAL_REC_STEP = 3,    /* arg: index of the step completed */
    JOURNAL_REC_DONE = 4,    /* the swap is complete */
    JOURNAL_REC_TRIAL = 5,   /* one trial start recorded */
    JOURNAL_REC_CONFIRM = 6, /* the image on trial confirmed itself */
    /* Image records (unified bootloader, design section 6): one set of four
     * consecutive records describes one headerless image, independent of
     * the slot it is in. Parts are told apart by type. */
    JOURNAL_REC_IMG_A = 7,   /* arg: tag [11:8], length in 512-byte blocks [7:0] */
    JOURNAL_REC_IMG_B = 8,   /* arg: CRC-32 bits 31:20 */
    JOURNAL_REC_IMG_C = 9,   /* arg: CRC-32 bits 19:8 */
    JOURNAL_REC_IMG_D = 10,  /* arg: tag [11:8], CRC-32 bits 7:0 */
    JOURNAL_REC_FORGET = 11, /* retires every earlier image record */
};
#ifdef BOOT_UNIFIED
#define JOURNAL_HAS_IMG 1
#define JOURNAL_REC_LAST JOURNAL_REC_FORGET
#else
#define JOURNAL_REC_LAST JOURNAL_REC_CONFIRM /* loader 0.902 stays byte-identical */
#endif

/* Live image records kept: the last two complete sets after the last
 * FORGET (at most two images live in the slots). */
#define JOURNAL_IMG_LIVE 2u

typedef struct {
    uint8_t valid;
    uint8_t tag;
    uint16_t blocks; /* 512-byte blocks */
    uint32_t crc;    /* CRC-32 (boot_crc32) over blocks * 512 bytes */
} journal_img;

typedef enum { JOURNAL_IDLE = 0, JOURNAL_SWAP = 1, JOURNAL_TRIAL = 2 } journal_mode;

typedef enum {
    JOURNAL_OUT_NONE = 0,
    JOURNAL_OUT_INSTALLED = 1, /* swap done, no trial (or on trial now) */
    JOURNAL_OUT_CONFIRMED = 2,
    JOURNAL_OUT_REVERTED = 3,
} journal_outcome;

#define JOURNAL_SECTOR_WORDS (BOOT_SECTOR_SIZE / 4u)
#define JOURNAL_MAX_TRIALS 3u

typedef struct {
    uint32_t sector; /* active sector, 0 = none (blank journal) */
    uint32_t next;   /* address of the next free word */
    uint16_t gen;
    uint8_t mode;    /* journal_mode */
    uint8_t n;       /* sectors of the last swap */
    uint8_t revert;  /* the last swap was a return */
    uint8_t trial;   /* the last install swap ends in a trial */
    uint8_t trials;  /* trial starts recorded */
    uint8_t outcome; /* journal_outcome, for IDENTIFY */
    uint16_t steps;  /* steps of the current swap done */
    uint16_t skipped;/* torn or foreign words seen while loading */
#ifdef JOURNAL_HAS_IMG
    /* image records */
    journal_img img[JOURNAL_IMG_LIVE]; /* [1] is the newest */
    uint8_t img_stage;  /* parts of the set being read: 0 none, 1..3 */
    uint8_t img_next_tag;
    journal_img img_pending;
#endif
} journal;

/* Records an L2 install of n sectors needs at most: the swap (1 + 3n + 1),
 * three trial starts, a confirmation, and a whole return (1 + 3n + 1),
 * plus 16 words for records torn by power cuts (each cut skips at most one). */
#define JOURNAL_NEED(n) (6u * (n) + 24u)

uint32_t journal_word(uint32_t sector, uint32_t type, uint32_t arg);

/* Reads the journal; writes nothing. */
void journal_load(journal *j, const flash_ops *f);

/* Words still free in the active sector (0 if none). */
uint32_t journal_free(const journal *j);

/* Makes room for `need` records, compacting into the other sector if the
 * active one has less. Only in IDLE. Erases at most one sector. */
int journal_reserve(journal *j, const flash_ops *f, uint32_t need);

/* Appends one record and applies it. A blank journal gets its first
 * sector (one erase, one header) first. On a failed write the word is
 * skipped and the state is unchanged. */
int journal_append(journal *j, const flash_ops *f, uint32_t type, uint32_t arg);

#ifdef JOURNAL_HAS_IMG
/* Appends one image record set (four records) for an image of `blocks`
 * 512-byte blocks with CRC `crc`. Call after journal_reserve. A set cut
 * short by a power cut is never valid. */
int journal_append_image(journal *j, const flash_ops *f, uint32_t blocks, uint32_t crc);

/* True if any live image record has exactly this length and CRC. */
bool journal_img_match(const journal *j, uint32_t blocks, uint32_t crc);

/* Number of live image records (0..JOURNAL_IMG_LIVE). */
uint32_t journal_img_count(const journal *j);

/* Words journal_reserve may need on top of `need` when it compacts: the
 * live image records carried into the new sector. */
#define JOURNAL_CARRY_WORDS (4u * JOURNAL_IMG_LIVE)
#else
#define JOURNAL_CARRY_WORDS 0u
#endif

#endif

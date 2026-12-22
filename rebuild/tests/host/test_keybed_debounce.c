/* core/keybed release debounce (K21 option; research/DEBOUNCE-DESIGN.md
 * DB1-DB2). Off (T = 0) is stock: that is test_keybed and the private
 * tools/oracle/keybed_diff.py / device_core_diff.py. Here: T > 0. */
#include "check.h"
#include "keybed.h"

static uint8_t ev_key[32], ev_t[32];
static int n_ev;

static void emit(uint8_t key, uint8_t t)
{
    if (n_ev < 32) {
        ev_key[n_ev] = key;
        ev_t[n_ev] = t;
    }
    n_ev++;
}

/* One scan; first/second: closed contacts, lists ending in -1. */
static void scan(keybed_state *s, uint16_t tick, const int *first, const int *second)
{
    keybed_begin_scan(s);
    for (int i = 0; i < KEYBED_LINES; i++) s->cur[i] = 0xFF;
    for (; first && *first >= 0; first++) s->cur[2 * (*first / 8)] &= (uint8_t)~(1u << (*first % 8));
    for (; second && *second >= 0; second++) s->cur[2 * (*second / 8) + 1] &= (uint8_t)~(1u << (*second % 8));
    keybed_end_scan(s);
    volatile uint16_t t = tick;
    n_ev = 0;
    keybed_events(s, &t, emit);
}

int main(void)
{
    keybed_state s;
    const int none[] = {-1}, k60[] = {60, -1}, k61[] = {61, -1}, k60_61[] = {60, 61, -1};

    /* Rounding and limits: ms -> 800 us ticks, rounded up; clamped at 30. */
    keybed_init(&s);
    CHECK_EQ_INT(s.debounce_ticks, 0);
    keybed_set_debounce_ms(&s, 1);
    CHECK_EQ_INT(s.debounce_ticks, 2);
    keybed_set_debounce_ms(&s, 4);
    CHECK_EQ_INT(s.debounce_ticks, 5);
    keybed_set_debounce_ms(&s, 30);
    CHECK_EQ_INT(s.debounce_ticks, 38);
    keybed_set_debounce_ms(&s, 200);
    CHECK_EQ_INT(s.debounce_ticks, 38);
    keybed_set_debounce_ms(&s, 0);
    CHECK_EQ_INT(s.debounce_ticks, 0);

    /* T = 4 ms (5 ticks). */
    keybed_init(&s);
    keybed_set_debounce_ms(&s, 4);

    /* 1. A press: note-on at once, velocity as without debounce. */
    scan(&s, 100, k60, none);
    CHECK_EQ_INT(n_ev, 0);
    scan(&s, 112, k60, k60);
    CHECK_EQ_INT(n_ev, 1);
    CHECK_EQ_INT(ev_key[0], 60);
    CHECK_EQ_INT(ev_t[0], 12);

    /* 2. The first contact bounces open for one scan while held: nothing
     *    (stock: note-off, and the note does not restart). */
    scan(&s, 120, none, k60);
    CHECK_EQ_INT(n_ev, 0);
    scan(&s, 124, k60, k60);
    CHECK_EQ_INT(n_ev, 0);
    CHECK_EQ_INT(s.pending[2 * 7], 0);

    /* 3. A real release: note-off once the contact has read open for 5
     *    ticks, not before. */
    scan(&s, 200, none, none);
    CHECK_EQ_INT(n_ev, 0);
    scan(&s, 204, none, none);
    CHECK_EQ_INT(n_ev, 0);
    scan(&s, 205, none, none);
    CHECK_EQ_INT(n_ev, 1);
    CHECK_EQ_INT(ev_key[0], 60);
    CHECK_EQ_INT(ev_t[0], KEYBED_NOTE_OFF);
    scan(&s, 210, none, none);
    CHECK_EQ_INT(n_ev, 0);

    /* 4. A bounce of the first contact while pressing: the key stays armed
     *    with its first latch, so the elapsed time runs from the first
     *    closing (stock would re-latch at 306 and send 6). */
    scan(&s, 300, k60, none);
    scan(&s, 303, none, none);
    scan(&s, 306, k60, none);
    scan(&s, 312, k60, k60);
    CHECK_EQ_INT(n_ev, 1);
    CHECK_EQ_INT(ev_t[0], 12);

    /* 5. The second contact bounces while held: no second closing edge, so
     *    the latch slot is not recomputed and nothing is sent. */
    const uint16_t slot_before = s.slot[8 * 7 + (7 - 4)];
    scan(&s, 315, k60, none);
    scan(&s, 317, k60, k60);
    CHECK_EQ_INT(n_ev, 0);
    CHECK_EQ_INT(s.slot[8 * 7 + (7 - 4)], slot_before);
    scan(&s, 400, none, none);
    scan(&s, 405, none, none);
    CHECK_EQ_INT(n_ev, 1);
    CHECK_EQ_INT(ev_t[0], KEYBED_NOTE_OFF);

    /* 6. Two keys on one line, independent: 61 released, 60 held. */
    scan(&s, 500, k60_61, k60_61);
    CHECK_EQ_INT(n_ev, 2);
    scan(&s, 510, k60, k60);
    CHECK_EQ_INT(n_ev, 0);
    scan(&s, 515, k60, k60);
    CHECK_EQ_INT(n_ev, 1);
    CHECK_EQ_INT(ev_key[0], 61);
    CHECK_EQ_INT(ev_t[0], KEYBED_NOTE_OFF);
    scan(&s, 520, none, none);
    scan(&s, 525, none, none);
    CHECK_EQ_INT(n_ev, 1);
    CHECK_EQ_INT(ev_key[0], 60);

    /* 7. The tick wraps while an opening is pending: modular difference. */
    scan(&s, 0xFFF0, k61, none);
    scan(&s, 0xFFF4, k61, k61);
    CHECK_EQ_INT(n_ev, 1);
    scan(&s, 0xFFFE, none, none);
    CHECK_EQ_INT(n_ev, 0);
    scan(&s, 0x0002, none, none);
    CHECK_EQ_INT(n_ev, 0);
    scan(&s, 0x0003, none, none);
    CHECK_EQ_INT(n_ev, 1);
    CHECK_EQ_INT(ev_t[0], KEYBED_NOTE_OFF);

    /* 7b. The cost of debounce (to be told to the user): a real release and
     *     re-strike faster than T is swallowed whole. No note-off and no new
     *     note-on: the note just keeps sounding. */
    keybed_set_debounce_ms(&s, 12); /* 15 ticks */
    scan(&s, 3000, k60, none);
    scan(&s, 3005, k60, k60);
    CHECK_EQ_INT(n_ev, 1);
    scan(&s, 3010, none, none);  /* released ... */
    scan(&s, 3014, k60, none);   /* ... and struck again within 12 ms */
    CHECK_EQ_INT(n_ev, 0);
    scan(&s, 3018, k60, k60);
    CHECK_EQ_INT(n_ev, 0);       /* no new note-on: it never stopped */
    scan(&s, 3100, none, none);
    scan(&s, 3115, none, none);
    CHECK_EQ_INT(n_ev, 1);
    CHECK_EQ_INT(ev_t[0], KEYBED_NOTE_OFF);
    keybed_set_debounce_ms(&s, 4);

    /* 8. Switched off while an opening is pending: the next scan acts as
     *    stock would (the contact reads open against a closed one). */
    scan(&s, 1000, k60, k60);
    CHECK_EQ_INT(n_ev, 1);
    scan(&s, 1010, none, none);
    CHECK_EQ_INT(n_ev, 0);
    keybed_set_debounce_ms(&s, 0);
    scan(&s, 1011, none, none);
    CHECK_EQ_INT(n_ev, 1);
    CHECK_EQ_INT(ev_t[0], KEYBED_NOTE_OFF);

    /* 9. T = 0 after use: a one-scan bounce acts as in stock again. */
    scan(&s, 1100, k60, none);
    scan(&s, 1105, k60, k60);
    CHECK_EQ_INT(n_ev, 1);
    scan(&s, 1110, none, k60);
    CHECK_EQ_INT(n_ev, 1);
    CHECK_EQ_INT(ev_t[0], KEYBED_NOTE_OFF);
    scan(&s, 1115, k60, k60);
    CHECK_EQ_INT(n_ev, 0); /* no restart, as stock */
    scan(&s, 1120, none, none);
    CHECK_DONE();
}

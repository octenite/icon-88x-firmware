/* core/keybed: the documented stock behaviour (no stock image needed). The
 * exhaustive comparison with stock FUN_080109F8 is the private
 * tools/oracle/keybed_diff.py. */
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

/* One scan with the given closed contacts: first/second contact of a key. */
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
    keybed_init(&s);
    const int none[] = {-1}, k60[] = {60, -1}, k0_87[] = {0, 87, -1};

    /* A normal press of key 60: first contact at tick 100, second at 112:
     * note-on with 12 ticks; release of the first contact: note-off. */
    scan(&s, 100, k60, none);
    CHECK_EQ_INT(n_ev, 0);
    scan(&s, 112, k60, k60);
    CHECK_EQ_INT(n_ev, 1);
    CHECK_EQ_INT(ev_key[0], 60);
    CHECK_EQ_INT(ev_t[0], 12);
    scan(&s, 130, none, k60);          /* first contact opens: note-off */
    CHECK_EQ_INT(n_ev, 1);
    CHECK_EQ_INT(ev_t[0], KEYBED_NOTE_OFF);
    scan(&s, 131, none, none);         /* second contact opening: ignored */
    CHECK_EQ_INT(n_ev, 0);

    /* Both contacts in one scan: elapsed 0. Keys in one group are visited
     * from bit 7 down; groups from 0 up. */
    scan(&s, 500, k0_87, k0_87);
    CHECK_EQ_INT(n_ev, 2);
    CHECK_EQ_INT(ev_key[0], 0);
    CHECK_EQ_INT(ev_key[1], 87);
    CHECK_EQ_INT(ev_t[0], 0);
    scan(&s, 501, none, none);
    CHECK_EQ_INT(n_ev, 2);

    /* Fix K19 (F19): a wrap of the tick between the contacts gives the real
     * elapsed time (stock: absolute difference, 254). */
    scan(&s, 0xFFF0, k60, none);
    scan(&s, 0x0005, k60, k60);
    CHECK_EQ_INT(n_ev, 1);
    CHECK_EQ_INT(ev_t[0], 0x15);
    scan(&s, 0x0006, none, none);

    /* Fix K19: still clamped to 254 for a slow press. */
    scan(&s, 100, k60, none);
    scan(&s, 1000, k60, k60);
    CHECK_EQ_INT(ev_t[0], 254);
    scan(&s, 1001, none, none);

    /* K20, kept as stock: a second contact without the first still sends
     * note-on, from the stale slot (here the previous elapsed value, 254). */
    scan(&s, 2000, none, k60);
    CHECK_EQ_INT(n_ev, 1);
    CHECK_EQ_INT(ev_t[0], 254);
    scan(&s, 2001, none, none);
    /* K20's stuck note: the first contact never opened, so key 60 is still
     * sounding until its first contact closes and opens again. */
    CHECK_EQ_INT(n_ev, 0);

    /* K20 with the stale slot above the tick: stock's absolute difference
     * (a modular difference would give 254). Slot = 20 after this strike. */
    keybed_init(&s);
    scan(&s, 1000, k60, none);
    scan(&s, 1020, k60, k60);
    CHECK_EQ_INT(ev_t[0], 20);
    scan(&s, 1030, none, none);
    scan(&s, 5, none, k60);
    CHECK_EQ_INT(n_ev, 1);
    CHECK_EQ_INT(ev_t[0], 15);
    CHECK_DONE();
}

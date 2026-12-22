#include "panel_app.h"

#include <string.h>

#include "analog.h"
#include "analog_hw.h"
#include "buttons.h"
#include "ch423s.h"
#include "display.h"
#include "encoder.h"
#include "feedback.h"
#include "panel.h"
#include "panel_hw.h"
#include "service.h"
#include "settings.h"
#include "stock_settings_store.h"
#include "stock_tables.h"
#include "tick.h"

#define DEMCR      (*(volatile uint32_t *)0xE000EDFCu)
#define DWT_CTRL   (*(volatile uint32_t *)0xE0001000u)
#define DWT_CYCCNT (*(volatile uint32_t *)0xE0001004u)

/* Stock's stored settings (core/settings.h), read through
 * stock_settings_page() (drivers/stock_settings_store.h: in ub_app the
 * pinned window is the only code that names the pages) and, in ub_app
 * (APP_STOCK_STORE), written by stock_settings_write(): the factory reset
 * (T8), the JOG menu's save (T9, F10, F16) and iMap's save (T10, F1, F10).
 * Images without the writer write nothing (their saves stay in RAM). */
#define SETTINGS_RECORD_FLASH stock_settings_page(STOCK_PAGE_RECORD)
#define SETTINGS_PAGE_A_FLASH stock_settings_page(STOCK_PAGE_A)
#define SETTINGS_PAGE_B_FLASH stock_settings_page(STOCK_PAGE_B)
#define SETTINGS_CURVE_FLASH stock_settings_page(STOCK_PAGE_CURVE)

/* Stock counts its menu timeouts and the PROGRAM blink in passes of its own
 * loops; the rebuild's passes are not as long, so it counts the same passes
 * in time ("virtual passes"). The pass lengths, from stock's instruction
 * counts in the emulator (tools/oracle/startup_diff.py, calibration) scaled
 * by the 12.21 ms main-loop pass measured on the unit (M2-LOG) less its ADC
 * conversion waits (60 x 15.75 us = 0.945 ms, M4: time, not instructions),
 * so 11.265 ms per 1,834,450 main-loop instructions:
 *   JOG and greeting-speed menus (FUN_08012D54, FUN_0800A61C): 135,030
 *   instructions per pass: 829 us, so their 0x3CAF-pass timeout is 12.9 s;
 *   PROGRAM channel menu (FUN_08012E5C): 144,740 instructions (one more
 *   CH423S refresh per pass): 888 us, so the blink is 0.44 s on, 0.44 s off.
 * (Corrected 2026-12-21 in M4: the first calibration, 899/963 us, used the
 * whole 12.21 ms.) */
#define MENU_PASS_US 829u
#define CHANNEL_MENU_PASS_US 888u
#define TICK_US 200u
/* How long the factory-reset symbol stays: stock shows it while it writes
 * three 2 KB pages (each a read-modify-write: erase, then 1,024 halfwords;
 * datasheet typicals 50 ms + 1,024 x 50 us) and refreshes the CH423S 1,489
 * times (65 us each, from the same calibration): about 0.4 s. Estimated,
 * not measured (STOCK-DIFFERENCES T8). */
#define FACTORY_SHOW_TICKS (400000u / TICK_US)
/* The LED test's walk steps when its counter (stock 0x20000178, the 200 us
 * tick) exceeds 1,500. */
#define LED_WALK_STEP_TICKS 1500u

static panel_buttons buttons;
static panel_encoder encoder;
static buttons_ctx bctx;
static encoder_ctx enc;
static display_state display;
static analog_ctx analog;      /* stock 0x200003C0-0x200003E0, 0x20001EA6 */
static feedback_ctx feedback;  /* stock 0x20000398-0x200003A6, 0x20001E66, 0x20001044 */
static uint32_t analog_tick;   /* the tick of the last release-timer update */
static keyboard_state *keyboard;
static void (*service)(void);

/* The active tables in RAM, as stock (0x20000253, 0x87 bytes; 0x200002DA,
 * 0xA2 bytes), from stock's power-on contents; the start-up installs the
 * stored mode's table over them (core/settings). */
static uint8_t active_table[SETTINGS_ACTIVE_SIZE];
static uint8_t hui_table[SETTINGS_HUI_SIZE];

/* The pedal and wheel records (stock 0x20000391, 0x200003D8, 0x200003CE):
 * sent by core/analog (M4); loaded from the settings record at start-up; the
 * channel menu sets their channel. */
uint8_t panel_sustain_record[6];
uint8_t panel_expression_record[6];
uint8_t panel_wheel_records[10];

/* This session's settings record: stock's at 0x0803F000, or the factory
 * record (T8, which also writes it). The JOG menu changes its mode byte and
 * saves it (F10: only if it changed; F16: the loaded record, mode changed). */
static uint8_t session_record[SETTINGS_RECORD_SIZE];
static bool factory;
static bool factory_written;
/* F26 (the user's decision 2026-12-21): an automatic reset (the record not
 * valid, F27) keeps a usable stored User Defined table; the buttons' reset
 * does not (stock). */
static bool keep7;
static uint8_t kept_mode7[SETTINGS_MODE7_SIZE];
/* A save that did not read back after its retry shows 'E r S' for about
 * 2 s (the unified bootloader's 'E r n' style; the user's decision
 * 2026-12-21): sync() puts the three glyphs on the chip in place of the
 * digits until the time is up; display.r is untouched, so the display then
 * shows whatever it holds. Segments A b4, B b6, C b1, D b2, E b3, F b5, G b0. */
#define ERR_SHOW_TICKS (2000000u / TICK_US)
static const uint8_t err_glyphs[3] = {0x3D, 0x09, 0x37}; /* E (ADEFG), r (EG), S (ACDFG) */
static bool err_on;
static uint32_t err_t0;
/* The custom curve in effect (D-M6-3): the stored one at start-up, an
 * uploaded one from its F7 on, if valid; else none (curve 7 = curve 1). */
static uint8_t curve_ram[SETTINGS_CURVE_SIZE];
static uint8_t curve_uploads_seen;
/* A page image for the saves (the largest page, page A). */
static uint8_t page_image[SETTINGS_PAGE_A_SIZE];
/* The saves' results, for the emulated gates: the last result of
 * stock_settings_write (0 read back equal, -1 not; 1 until the first write)
 * and the number of writes made. */
volatile int panel_store_last = 1;
volatile uint32_t panel_store_writes;
static uint8_t greeting_speed; /* stock 0x20000217, the greeting speed 1-5 */

typedef enum {
    ST_RUN = 0,
    ST_FACTORY,      /* FUN_0800A90C writing the defaults: symbol 14 shown */
    ST_JOG_MENU,     /* FUN_08012D54 */
    ST_SPEED_MENU,   /* FUN_0800A61C's menu */
    ST_SCROLL,       /* FUN_08011DB8 */
    ST_LED_ALL,      /* FUN_08012A58: every LED and segment, never ends */
    ST_LED_WALK,     /* FUN_08012A58: the walk, never ends */
    ST_CHANNEL_MENU, /* FUN_08012E5C */
} panel_state;
static panel_state pstate;
/* False until a state's first pass: each state starts its clock there, as
 * stock's loops start theirs when they are entered (the start-up states
 * are chosen in panel_app_init, before the USB set-up). */
static bool entered;

/* Stock's start-up order (FUN_080127E4); each step looks at `held` as the
 * last button scan left it. */
typedef enum {
    AFTER_LOAD,
    AFTER_JOG_MENU,
    AFTER_SPEED_MENU,
    AFTER_SCROLL,
} startup_point;

/* Virtual passes of a stock loop: how many whole passes of pass_us fit in
 * the time since the last call. */
typedef struct {
    uint32_t last;
    uint32_t acc_us;
} vpass;
static vpass vp;

static void vpass_start(vpass *v)
{
    v->last = tick_count();
    v->acc_us = 0;
}

static uint32_t vpass_take(vpass *v, uint32_t pass_us)
{
    const uint32_t now = tick_count();
    uint32_t dt = now - v->last;
    if (dt > 1000000u) { /* over 200 s: as many passes as any counter needs */
        dt = 1000000u;
    }
    const uint32_t e = dt * TICK_US + v->acc_us;
    v->last = now;
    v->acc_us = e % pass_us;
    return e / pass_us;
}

/* The JOG and greeting-speed menus (stock's countdown sVar, 0x3CAF). */
static uint16_t menu_count;
static uint8_t *menu_value;
static uint8_t menu_max;

/* The PROGRAM channel menu (stock FUN_08012E5C). */
static uint8_t menu_channel; /* stock 0x2000023A, 1-16 */
static uint16_t menu_timer;  /* stock's local: the PROGRAM LED blink */

/* The greeting scroll and the LED test. */
static uint32_t t0;
static const uint8_t *scroll_text;
static uint8_t scroll_len;
static uint8_t walk_step;
static uint8_t walk_x; /* stock 0x200001B9: the ring walk's fifth byte, not a register */

static void enter(panel_state s)
{
    pstate = s;
    entered = false;
}

static void panel_send(const uint8_t packet[4])
{
    (void)service_queue_midi(packet);
}

/* Waits about n cycles on the cycle counter, running the USB service (stock
 * busy-waits with its USB on interrupts). Bounded by an iteration count. */
static void wait_cycles(uint32_t n)
{
    const uint32_t start = DWT_CYCCNT;
    for (uint32_t k = 0; DWT_CYCCNT - start < n && k < n; k++) {
        service();
    }
}

/* Stock FUN_08013D0C(index), with the USB service run during conversions. */
static uint8_t analog_read(uint8_t index)
{
    return analog_hw_read(index, service);
}

/* The fader's release timer counts in stock's timer interrupt; here the
 * ticks since the last update are applied before the fader looks at it. */
static void analog_catch_up(void)
{
    const uint32_t now = tick_count();
    analog_ticks(&analog, now - analog_tick);
    analog_tick = now;
}

static void on_action(buttons_action a, uint16_t arg)
{
    if (a == BUTTONS_ACTION_DELAY) {
        /* Stock FUN_080066B2(arg): arg x 227 passes of a 4-instruction loop,
         * about 1,135 cycles each (1.2 ms for 200). */
        wait_cycles((uint32_t)arg * 1135u);
    } else if (a == BUTTONS_ACTION_CHANNEL_MENU) {
        /* Stock first busy-waits 65,536 passes of a 4-instruction loop. */
        wait_cycles(65536u * 4u);
        enter(ST_CHANNEL_MENU);
        menu_timer = 500;
        vpass_start(&vp);
    }
}

static void sync(void);

/* ---- the saves (M6) ---------------------------------------------------------
 * F10: a page is written only if the bytes anyone reads differ from what it
 * holds (`used` bytes; the rest of an image is 0xFF). */
static void store(unsigned page, const uint8_t *image, unsigned used)
{
    if (memcmp(stock_settings_page(page), image, used) == 0) {
        return;
    }
#ifdef APP_STOCK_STORE
    panel_store_last = stock_settings_write(page, image);
    panel_store_writes++;
    if (panel_store_last != 0) {
        err_on = true;
        err_t0 = tick_count();
        sync();
    }
#endif
}

static void save_record(const uint8_t rec[SETTINGS_RECORD_SIZE])
{
    settings_record_image(rec, page_image);
    store(STOCK_PAGE_RECORD, page_image, SETTINGS_RECORD_SIZE);
}

/* F1: page B as mode 7 (the given table) and the factory modes 8-11. */
static void save_page_b(const uint8_t mode7[SETTINGS_MODE7_SIZE])
{
    settings_page_b_image(mode7, page_image);
    store(STOCK_PAGE_B, page_image, SETTINGS_PAGE_B_USED);
}

/* T8 (FUN_0800A90C): the factory record, then the factory tables of page A
 * and of page B, in stock's order; the curve is not touched. */
static void save_factory(void)
{
    save_record(session_record);
    settings_page_a_factory(page_image);
    store(STOCK_PAGE_A, page_image, SETTINGS_PAGE_A_USED);
    save_page_b(keep7 ? kept_mode7 : stock_mode7_table); /* F26 */
}

/* The custom curve in effect (D-M6-3). */
static void use_curve(const uint8_t *c)
{
    if (settings_curve_valid(c)) {
        memcpy(curve_ram, c, sizeof curve_ram);
        keyboard->custom_curve = curve_ram;
    } else {
        keyboard->custom_curve = NULL;
    }
}

/* The keybed, pedal and wheel records take effect (stock writes them in
 * place; the rebuild's octave and transpose live in bctx, as stock's). */
static void apply_records(const settings_records *rec)
{
    memcpy(&keyboard->set, rec->keybed, sizeof rec->keybed);
    memcpy(panel_sustain_record, rec->sustain, sizeof rec->sustain);
    memcpy(panel_expression_record, rec->expression, sizeof rec->expression);
    memcpy(panel_wheel_records, rec->wheels, sizeof rec->wheels);
    bctx.octave = keyboard->set.octave;
    bctx.transpose = keyboard->set.transpose;
}

/* iMap's mode select, after core/feedback set the mode (stock
 * FUN_080123FC): the stored record's keybed, pedal and wheel bytes, and the
 * selected mode's table (F2, F25), as at start-up. */
static void mode_select(uint8_t mode)
{
    const settings_source src = {SETTINGS_RECORD_FLASH, SETTINGS_PAGE_A_FLASH, SETTINGS_PAGE_B_FLASH, false, NULL};
    settings_records rec;
    settings_install_mode(&src, mode, &rec, active_table, hui_table);
    apply_records(&rec);
}

/* The settings stream's end (stock FUN_0800B53C): the record buffer's
 * records, and in mode 7 the streamed table over the active one. */
static void stream_end(void)
{
    settings_records rec;
    const uint8_t *b = feedback.record;
    memcpy(rec.keybed, b, 5);
    memcpy(rec.sustain, b + 5, 6);
    memcpy(rec.expression, b + 11, 6);
    memcpy(rec.wheels, b + 17, 10);
    apply_records(&rec);
    if (bctx.mode == 7u) {
        memcpy(active_table, feedback.mode7, SETTINGS_MODE7_SIZE);
    }
}

/* iMap's save (stock FUN_08012BA8): the record buffer if a stream ended
 * (F10: if it changed), page B if the mode is 7 (F1: mode 7 from the
 * stream, modes 8-11 factory; F10), the uploaded curve if one came. */
static void imap_save(void)
{
    if (feedback.record_pending == 1u) {
        feedback.record[SETTINGS_MARKER_AT] = SETTINGS_MARKER;
        save_record(feedback.record);
        if (bctx.mode == 7u) {
            save_page_b(feedback.mode7);
        }
        feedback.record_pending = 0;
    }
    if (feedback.curve_done == 1u) {
        store(STOCK_PAGE_CURVE, feedback.curve, SETTINGS_CURVE_SIZE);
        feedback.curve_done = 0;
    }
}

/* core/feedback's callees. The handshake's 5-unit waits between its packets
 * are not made (they are queued back to back; STOCK-DIFFERENCES I18); enter
 * update and the version request are core/config's (app/service.c). */
static void on_feedback_event(feedback_event e, uint8_t arg)
{
    switch (e) {
    case FEEDBACK_EV_REFRESH:
        sync();
        break;
    case FEEDBACK_EV_MODE_SELECT:
        mode_select(arg);
        break;
    case FEEDBACK_EV_STREAM_END:
        stream_end();
        break;
    case FEEDBACK_EV_SAVE:
        imap_save();
        break;
    default:
        break;
    }
}

/* Stock parses each packet in its USB interrupt; the rebuild takes the
 * received packets here, between the panel's steps (I18). */
static void feedback_drain(void)
{
    uint8_t pk[4];
    while (service_take_received(pk)) {
        feedback_packet(&feedback, &bctx, &display, analog.pickup, active_table, pk, panel_send, on_feedback_event);
        if (feedback.curve_uploads != curve_uploads_seen) {
            curve_uploads_seen = feedback.curve_uploads;
            use_curve(feedback.curve); /* D-M6-3: an upload takes effect at its F7 */
        }
    }
}

static void to_encoder(void)
{
    enc.mode = bctx.mode;
    enc.program_mode = bctx.program_mode;
    enc.program = bctx.program;
    enc.jog = bctx.jog;
    enc.jog_timeout = bctx.jog_timeout;
    enc.bank_state = bctx.bank_state;
    enc.channel = bctx.channel;
    enc.channel_alt = bctx.channel_alt;
}

static void from_encoder(void)
{
    bctx.program = enc.program;
    bctx.jog_timeout = enc.jog_timeout;
}

static void to_keyboard(void)
{
    keyboard->set.octave = bctx.octave;
    keyboard->set.transpose = bctx.transpose;
    keyboard->adj_sub = bctx.adj_sub;
    keyboard->adj_add = bctx.adj_add;
}

static void sync(void)
{
    if (err_on && tick_count() - err_t0 < ERR_SHOW_TICKS) {
        uint8_t r[DISPLAY_REGS];
        memcpy(r, display.r, sizeof r);
        memcpy(&r[2], err_glyphs, sizeof err_glyphs);
        ch423s_sync(r, DISPLAY_REGS);
        return;
    }
    err_on = false;
    ch423s_sync(display.r, DISPLAY_REGS);
}

/* Stock FUN_0801200C and FUN_08012000: the session's settings take effect,
 * then '---'. */
static void install(void)
{
    const settings_source src = {session_record, SETTINGS_PAGE_A_FLASH, SETTINGS_PAGE_B_FLASH, factory,
                                 keep7 ? kept_mode7 : NULL};
    settings_records rec;
    bctx.mode = settings_install(&src, &rec, active_table, hui_table);
    apply_records(&rec);
    display_symbol(&display, 11u);
    enter(ST_RUN);
}

static void open_menu(panel_state s, uint8_t *value, uint8_t max)
{
    pstate = s;
    menu_value = value;
    menu_max = max;
    menu_count = 0x3CAF;
    vpass_start(&vp);
}

/* The mode's greeting text in stock's .data (FUN_0800A61C's table). */
static const uint8_t name_len[11] = {6, 6, 9, 10, 4, 9, 11, 6, 10, 6, 6};

static void startup_next(startup_point p)
{
    /* Stock sets the mode from the record it has just read (FUN_0800A90C,
     * and FUN_08012D54 after its save). */
    bctx.mode = session_record[SETTINGS_MODE_AT];
    switch (p) {
    case AFTER_LOAD:
        if (buttons.held[0] & 0x04u) { /* JOG */
            open_menu(ST_JOG_MENU, &session_record[SETTINGS_MODE_AT], 11u);
            return;
        }
        /* fall through */
    case AFTER_JOG_MENU:
        if (buttons.held[0] & 0x08u) { /* PROGRAM */
            open_menu(ST_SPEED_MENU, &greeting_speed, 5u);
            return;
        }
        /* fall through */
    case AFTER_SPEED_MENU: {
        const uint8_t mode = session_record[SETTINGS_MODE_AT];
        if (mode >= 1u && mode <= 11u) {
            unsigned at = 0;
            for (unsigned m = 1; m < mode; m++) {
                at += name_len[m - 1u];
            }
            scroll_text = stock_mode_names + at;
            scroll_len = name_len[mode - 1u];
            t0 = tick_count();
            enter(ST_SCROLL);
            return;
        }
    }
        /* fall through */
    case AFTER_SCROLL:
        if ((buttons.held[1] & 0xC0u) == 0xC0u && (buttons.held[2] & 0x01u)) { /* TRANS, Octave >>, << */
            memset(display.r, 0xFF, sizeof display.r);
            enter(ST_LED_ALL);
            return;
        }
        if (buttons.held[2] & 0x80u) { /* encoder push */
            memset(display.r, 0, sizeof display.r);
            walk_x = 0;
            sync();
            walk_step = 0;
            t0 = tick_count();
            enter(ST_LED_WALK);
            return;
        }
        install();
        return;
    }
}

void panel_app_init(keyboard_state *kb, void (*idle)(void))
{
    keyboard = kb;
    service = idle;
    DEMCR |= 1u << 24;
    DWT_CTRL |= 1u;
    panel_buttons_init(&buttons);
    panel_encoder_init(&encoder);
    analog_init(&analog);
    analog_tick = tick_count();
    feedback_init(&feedback, FEEDBACK_FIXES_DEFAULT);
    service_keep_received();
    /* Stock scans the buttons three times at start-up, before its power-on
     * checks (FUN_080127E4). */
    for (int i = 0; i < 3; i++) {
        panel_hw_scan_buttons(&buttons, NULL);
    }
    memcpy(active_table, stock_active_table_init, sizeof active_table);
    memcpy(hui_table, stock_hui_table_init, sizeof hui_table);
    memcpy(panel_sustain_record, stock_sustain_record, sizeof panel_sustain_record);
    memcpy(panel_expression_record, stock_expression_record, sizeof panel_expression_record);
    memcpy(panel_wheel_records, stock_wheel_records, sizeof panel_wheel_records);
    /* Stock's power-on state (.data, emulated, M3-PLAN): the display blank
     * but ring LED 1, counters 1, TRANS 1 (0 means on), FLIP 1, menu channel
     * 1. The mode, octave and transpose come with the settings (install). */
    memset(&display, 0, sizeof display);
    display.r[5] = 0x20;
    bctx.bank_state = 1;
    bctx.trans = 1;
    bctx.track = 1;
    bctx.channel = 1;
    bctx.channel_saved = 1;
    bctx.channel_alt = 1;
    bctx.bank = 1;
    bctx.flip = 1;
    menu_channel = 1;
    greeting_speed = stock_greeting_speed[0];
    /* The custom curve (D-M6-3: used only if valid). */
    use_curve(SETTINGS_CURVE_FLASH);
    /* Stock FUN_0800A90C: the record, and the factory check. */
    memcpy(session_record, SETTINGS_RECORD_FLASH, sizeof session_record);
    const settings_reset why = settings_reset_wanted(session_record, buttons.held);
    factory = why != SETTINGS_KEEP;
    keep7 = why == SETTINGS_RESET_INVALID && settings_mode7_valid(SETTINGS_PAGE_B_FLASH);
    if (keep7) {
        memcpy(kept_mode7, SETTINGS_PAGE_B_FLASH, sizeof kept_mode7);
    }
    if (factory) {
        /* Stock fills its record buffer (0x200012B3) and its page-B buffer
         * (0x20001BBE, whose first 125 bytes are the stream's mode-7
         * buffer) with the factory settings; it writes them while symbol 14
         * shows (ST_FACTORY's first pass). */
        settings_factory_record(session_record);
        memcpy(feedback.record, session_record, sizeof feedback.record);
        memcpy(feedback.mode7, keep7 ? kept_mode7 : stock_mode7_table, SETTINGS_MODE7_SIZE);
        factory_written = false;
        display_symbol(&display, 14u);
        t0 = tick_count();
        enter(ST_FACTORY);
        return;
    }
    startup_next(AFTER_LOAD);
}

void panel_app_step(unsigned phase, const keybed_state *kbed)
{
    /* Stock's pass (FUN_080127E4): keybed scan, wheels, encoder; keybed
     * scan, buttons, sustain, expression; keybed scan, wheels, fader. */
    feedback_drain();
    switch (phase) {
    case 0:
        analog_wheels(&analog, panel_wheel_records, analog_read, panel_send);
        panel_hw_scan_encoder(&encoder, service);
        to_encoder();
        /* The 400 us count (stock 0x20000172): half the 200 us tick. */
        encoder_step(&enc, &encoder, (uint16_t)(tick_count() / 2u), active_table, hui_table, &display,
                     panel_send);
        from_encoder();
        break;
    case 1:
        panel_hw_scan_buttons(&buttons, service);
        buttons_transpose(&bctx, &buttons, kbed->armed);
        buttons_step(&bctx, &buttons, active_table, hui_table, &display, panel_send, on_action);
        to_keyboard();
        analog_sustain(panel_sustain_record, &buttons, panel_send);
        analog_expression(&analog, panel_expression_record, analog_read, panel_send);
        break;
    default:
        analog_wheels(&analog, panel_wheel_records, analog_read, panel_send);
        analog_catch_up();
        analog_fader(&analog, &bctx, active_table, hui_table, &display, analog_read, panel_send);
        sync();
        break;
    }
}

/* The readings the handlers of panel_app_step(phase) will ask for, in
 * stock's order (I17): wheels (pitch, mod) in phase 0; expression in phase
 * 1; wheels and the fader (threshold, then value if the threshold reading
 * is above 1, or 5 in mode 6) in phase 2. */
void panel_app_plan(unsigned phase)
{
    static const uint8_t wheels[2] = {ANALOG_PITCH, ANALOG_MOD};
    static const uint8_t expr[1] = {ANALOG_EXPRESSION};
    static const uint8_t last[4] = {ANALOG_PITCH, ANALOG_MOD, ANALOG_FADER, ANALOG_FADER};
    const uint8_t cond[4] = {0, 0, 0, (uint8_t)(bctx.mode == 6u ? 6u : 2u)};
    switch (phase) {
    case 0:
        analog_hw_plan(wheels, NULL, 2);
        break;
    case 1:
        analog_hw_plan(expr, NULL, 1);
        break;
    default:
        analog_hw_plan(last, cond, 4);
        break;
    }
}

bool panel_app_menu(void)
{
    return pstate != ST_RUN;
}

/* One pass of stock FUN_08012D54's or FUN_0800A61C's menu loop. */
static void menu_step(void)
{
    display_dashed(&display, *menu_value);
    if (pstate == ST_JOG_MENU && (*menu_value == 10u || *menu_value == 11u)) {
        display_two(&display, *menu_value);
    }
    sync();
    panel_hw_scan_encoder(&encoder, service);
    if (encoder.fall_a && encoder.latch_b && !encoder.fall_b) {
        menu_count = 0x3CAF;
        if (*menu_value < menu_max) {
            (*menu_value)++;
        }
    }
    if (encoder.fall_b && encoder.latch_a && !encoder.fall_a) {
        menu_count = 0x3CAF;
        if (*menu_value > 1u) {
            (*menu_value)--;
        }
    }
    const uint32_t n = vpass_take(&vp, MENU_PASS_US);
    menu_count = (uint16_t)(menu_count > n ? menu_count - n : 0u);
    panel_hw_scan_buttons(&buttons, service);
    if (buttons.held[2] & 0x80u) { /* encoder push: three more passes */
        menu_count = 3;
    }
    if (menu_count == 0u) {
        if (pstate == ST_JOG_MENU) {
            /* The JOG menu's save (stock FUN_08012D54: its record buffer
             * with the marker and the mode, to 0x0803F000, then read back).
             * F16: the loaded record with the new mode; F10: only if it
             * differs from the stored one. Stock's buffer gets its marker
             * and mode as stock's does. */
            feedback.record[SETTINGS_MARKER_AT] = SETTINGS_MARKER;
            feedback.record[SETTINGS_MODE_AT] = session_record[SETTINGS_MODE_AT];
            save_record(session_record);
        }
        startup_next(pstate == ST_JOG_MENU ? AFTER_JOG_MENU : AFTER_SPEED_MENU);
    }
}

/* One pass of stock FUN_08011DB8: the text moves one character every speed
 * x 1,000 ticks; stock leaves when the position reaches length - 2 (so the
 * last frame is the name's last three characters). */
static void scroll_step(void)
{
    const uint32_t pos = (tick_count() - t0) / ((uint32_t)greeting_speed * 1000u);
    if (pos + 2u >= scroll_len) {
        startup_next(AFTER_SCROLL);
        return;
    }
    for (unsigned i = 0; i < 3; i++) {
        display.r[2u + i] = stock_font_letters[scroll_text[pos + i] - 0x5Fu];
    }
    sync();
}

/* One pass of stock FUN_08012A58's walk: each LED bit of r0 and r1, the
 * digits 0-9 in all three places, then each bit of r5-r8 and of one more
 * byte that is no register (eight steps dark); 66 steps, then again. */
static void walk_apply(void)
{
    const unsigned s = walk_step;
    if (s < 16u) {
        const unsigned u = s / 8u;
        display.r[u] = (uint8_t)(1u << (s % 8u));
        if (u != 0u) {
            display.r[u - 1u] = 0;
        }
    } else if (s < 26u) {
        if (s == 16u) {
            display.r[1] = 0;
        }
        display_symbol(&display, (uint8_t)(s - 16u));
    } else {
        const unsigned w = s - 26u, u = w / 8u;
        if (w == 0u) {
            display.r[2] = display.r[3] = display.r[4] = 0;
        }
        uint8_t *x[5] = {&display.r[5], &display.r[6], &display.r[7], &display.r[8], &walk_x};
        *x[u] = (uint8_t)(1u << (w % 8u));
        if (u != 0u) {
            *x[u - 1u] = 0;
        }
    }
}

static void walk_step_pass(void)
{
    walk_apply();
    sync();
    if (tick_count() - t0 > LED_WALK_STEP_TICKS) {
        t0 = tick_count();
        if (++walk_step == 66u) {
            memset(display.r, 0, sizeof display.r);
            walk_x = 0;
            sync();
            walk_step = 0;
            t0 = tick_count();
        }
    }
}

/* One pass of stock FUN_08012E5C's loop. */
static void channel_menu_step(void)
{
    if (bctx.program_press != 2u) {
        enter(ST_RUN);
        return;
    }
    display_dashed(&display, menu_channel);
    if (menu_channel > 9u) {
        display_two(&display, menu_channel);
    }
    sync();
    panel_hw_scan_encoder(&encoder, service);
    if (encoder.fall_a && encoder.latch_b && !encoder.fall_b) {
        menu_timer = 500;
        if (menu_channel < 16u) {
            menu_channel++;
        }
    }
    if (encoder.fall_b && encoder.latch_a && !encoder.fall_a) {
        menu_timer = 500;
        if (menu_channel > 1u) {
            menu_channel--;
        }
    }
    /* The blink counts stock's passes (1,000 make a period). */
    uint32_t n = vpass_take(&vp, CHANNEL_MENU_PASS_US);
    if (n > 1000u) {
        n = 1000u + n % 1000u;
    }
    while (n--) {
        menu_timer--;
        if (menu_timer == 0u) {
            menu_timer = 1001;
            display.r[0] &= (uint8_t)~0x08u;
        }
        if (menu_timer == 501u) {
            menu_timer = 500;
            display.r[0] |= 0x08u;
        }
    }
    sync();
    panel_hw_scan_buttons(&buttons, service);
    if (buttons.pressed[0] & 0x08u) {
        wait_cycles(65536u * 4u);
        const uint8_t ch = (uint8_t)(menu_channel - 1u);
        keyboard->set.status = (uint8_t)(ch | (keyboard->set.status & 0xF0u));
        panel_sustain_record[1] = (uint8_t)(ch | (panel_sustain_record[1] & 0xF0u));
        panel_expression_record[1] = (uint8_t)(ch | (panel_expression_record[1] & 0xF0u));
        panel_wheel_records[1] = (uint8_t)(ch | (panel_wheel_records[1] & 0xF0u));
        panel_wheel_records[6] = (uint8_t)(ch | (panel_wheel_records[6] & 0xF0u));
        active_table[0x5B] = (uint8_t)(ch | (active_table[0x5B] & 0xF0u));
        bctx.program_press = 0;
        bctx.program_mode = (uint8_t)(bctx.program_mode == 0u);
        if (bctx.mode == 6u) {
            if (!bctx.program_mode) {
                display.r[0] &= (uint8_t)~0x08u;
                display_symbol(&display, 11u);
            } else {
                display.r[0] |= 0x08u;
                display_number(&display, bctx.program);
            }
        } else if (!bctx.program_mode) {
            display.r[0] &= (uint8_t)~0x08u;
            display_number(&display, display.logged_prev);
        } else {
            display.r[0] |= 0x08u;
            display_number(&display, bctx.program);
            bctx.jog = 0;
            display.r[0] &= (uint8_t)~0x04u;
        }
        enter(ST_RUN); /* the loop condition (program_press == 2) now fails */
    }
}

void panel_app_menu_step(void)
{
    feedback_drain();
    if (!entered) {
        entered = true;
        t0 = tick_count();
        vpass_start(&vp);
    }
    switch (pstate) {
    case ST_FACTORY:
        sync();
        if (!factory_written) {
            /* T8 (M6): stock's three writes, symbol 14 showing; F10: only
             * the pages that differ. Then symbol 14 for the estimated time. */
            factory_written = true;
            save_factory();
            t0 = tick_count();
        }
        if (tick_count() - t0 >= FACTORY_SHOW_TICKS) {
            startup_next(AFTER_LOAD);
        }
        break;
    case ST_JOG_MENU:
    case ST_SPEED_MENU:
        menu_step();
        break;
    case ST_SCROLL:
        scroll_step();
        break;
    case ST_LED_ALL:
        sync();
        break;
    case ST_LED_WALK:
        walk_step_pass();
        break;
    case ST_CHANNEL_MENU:
        channel_menu_step();
        break;
    case ST_RUN:
    default:
        break;
    }
}

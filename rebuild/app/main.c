/*
 * Rebuilt Artist 88X firmware: main loop.
 *
 * M2: clock, tick, USB with the stock identity, the iMap version reply
 * (1.07), and the keybed: stock's scan (drivers/keybed_hw), stock's contact
 * logic (core/keybed) and stock's note and velocity arithmetic
 * (core/keyboard). The keyboard starts from stock's .data keybed settings
 * (status 0x90, octave 8, transpose 8, curve 1, cable 0); the start-up then
 * installs the stored record's bytes 0-4, as stock's FUN_0801200C does
 * (M3 stage 5; corrects M2-LOG, which looked only at FUN_0800A90C).
 * M3: the panel (app/panel_app.c): buttons, encoder, CH423S, stock's
 * start-up (settings load read-only, factory check, JOG mode menu,
 * greeting-speed menu, greeting, LED test) and the PROGRAM channel menu as
 * main-loop states.
 * M4: the wheels, the touch fader, the expression and sustain pedals
 * (core/analog, drivers/analog_hw) at stock's places in the pass.
 * M5: DIN out (drivers/din_midi; T2): every USB packet's MIDI message (F24: its length from the code index).
 * Enter-update (iMap's request, or our uploader's): the update flag, through
 * drivers/update_flag.c (SAFETY 19b as relaxed by the user on 2026-12-16;
 * difference T3 done). With APP_SETTINGS_STORE (ub_app only) the image's
 * second and last flash write: the release debounce record in sector 121,
 * through drivers/settings_store.c (SAFETY 19b as changed on 2026-12-20;
 * STOCK-DIFFERENCES X2). Every other image keeps the debounce in RAM.
 * M6: iMap's mode select, settings stream, save and curve (core/feedback,
 * app/panel_app.c), the JOG menu's save and the factory reset; in ub_app
 * (APP_STOCK_STORE, its own board build) written to stock's pages through
 * the third and last flash writer, drivers/stock_settings_store.c (SAFETY
 * 19b as changed on 2026-12-21; M6-PLAN). Other images save nothing.
 *
 * One pass: one full keybed scan (22 lines x ~175 us, about 4 ms, so a key
 * is sampled about as often as stock's 4.1 ms average), with the USB service
 * run during every line's settle wait, then its events and the USB service
 * once more. Stock runs three scans per 12.2 ms pass with the panel work in
 * between (M2-LOG).
 */
#include "analog_hw.h"
#include "board.h"
#include "keybed.h"
#include "keybed_hw.h"
#include "keyboard.h"
#include "ch423s.h"
#include "din_midi.h"
#include "panel_app.h"
#include "service.h"
#ifdef APP_SETTINGS_STORE
#include "settings_store.h"
#endif
#include "stock_tables.h"
#include "tick.h"
#include "update_flag.h"
#include "usb_hw.h"
#ifdef BOOT_BEHIND_LOADER
#include "boot_layout.h"
#include "boot_request.h"
#include "wdt.h"

/* Trial start (plan 7.3): the loader started this image with the watchdog
 * running and BOOT_REQ_TRIAL in the request cell. The image feeds the
 * watchdog for at most BOOT_TRIAL_FEED_MS while it waits for a version
 * query; once it has answered one (so it enumerated and can be replaced
 * over USB), it waits APP_CONFIRM_DELAY_MS for the host to read the reply,
 * then confirms through the cell and resets. The reset stops the watchdog
 * (O9, to be confirmed on the chip). Not on trial: no watchdog code runs. */
#ifndef APP_TRIAL_FEED_MS
#define APP_TRIAL_FEED_MS BOOT_TRIAL_FEED_MS
#endif
#define APP_CONFIRM_DELAY_MS 200u
#define CRM_CTRLSTS_REG (*(volatile uint32_t *)0x40021024u)

static bool take_trial_mark(void)
{
    volatile boot_cell *c = (volatile boot_cell *)BOOT_CELL_ADDR;
    if (boot_cell_read(c, NULL) != BOOT_REQ_TRIAL) {
        return false;
    }
    boot_cell_clear(c);
    return true;
}
#endif

static keybed_state keybed;
static keyboard_state keyboard;
/* Main-loop passes, for measuring the pass length over J6 (read-only). */
volatile uint32_t main_passes;

/* The keybed scan's settle waits: the USB service, and the planned analog
 * conversions (I17: the conversions wait during the scan, not after it). */
/* The USB service, then the DIN line (drivers/din_midi: the next byte if the
 * UART is free; never waits). */
static void service(void)
{
    service_step();
    din_midi_poll();
}

static void scan_idle(void)
{
    service();
    analog_hw_poll();
}

static void on_key(uint8_t key, uint8_t ticks)
{
    uint8_t packet[4];
    if (keyboard_event(&keyboard, key, ticks, packet)) {
        (void)service_queue_midi(packet);
    }
}

/* The release debounce in effect, in ms (0 = off, stock; DEBOUNCE-DESIGN). */
static uint8_t debounce_ms;

#ifdef APP_SETTINGS_STORE
/* The stored value (0 if none or invalid), as the replies report it: what
 * the next power-on will use. Normally equal to debounce_ms; if a save
 * failed, the reply shows it by differing from the value just set. */
static uint8_t debounce_stored(void)
{
    const int v = settings_store_read(SETTINGS_TAG_DEBOUNCE);
    return (v >= 0 && v <= (int)KEYBED_DEBOUNCE_MAX_MS) ? (uint8_t)v : 0u;
}
#endif

/* The debounce messages, between scans: a set in range takes effect at once
 * and, in an image with the settings store, is saved if it differs from the
 * stored value (a value above KEYBED_DEBOUNCE_MAX_MS is refused and changes
 * nothing). Both messages are answered with the stored value (RAM only: the
 * value in effect). */
static void debounce_messages(void)
{
    uint8_t ms;
    bool answer = false;
    if (service_take_debounce_set(&ms)) {
        if (ms <= KEYBED_DEBOUNCE_MAX_MS) {
            if (ms != debounce_ms) {
                keybed_set_debounce_ms(&keybed, ms);
                debounce_ms = ms;
            }
#ifdef APP_SETTINGS_STORE
            if (ms != debounce_stored()) {
                (void)settings_store_write((uint16_t)((SETTINGS_TAG_DEBOUNCE << 8) | ms));
            }
#endif
        }
        answer = true;
    }
    if (service_take_debounce_query()) {
        answer = true;
    }
    if (answer) {
#ifdef APP_SETTINGS_STORE
        service_reply_debounce(debounce_stored());
#else
        service_reply_debounce(debounce_ms);
#endif
    }
}

int main(void)
{
#ifdef BOOT_BEHIND_LOADER
    const bool on_trial = take_trial_mark();
#endif
    board_early_init();
    service_init();
    din_midi_init(); /* stock: FUN_08013240(31250), before FUN_08006410 */
    service_set_din(din_midi_put);
    analog_hw_init(); /* stock: FUN_08006410 before the CH423S set-up */
    ch423s_init();
    tick_delay_ms(10u);
    keybed_hw_init();
    tick_delay_ms(10u);
    keybed_init(&keybed);
    const keyboard_settings factory = {
        stock_keybed_defaults[0], stock_keybed_defaults[1], stock_keybed_defaults[2],
        stock_keybed_defaults[3], stock_keybed_defaults[4],
    };
    keyboard_init(&keyboard, &factory);
    panel_app_init(&keyboard, service);
#ifdef APP_SETTINGS_STORE
    debounce_ms = debounce_stored();
    keybed_set_debounce_ms(&keybed, debounce_ms);
#endif
#if defined(BOOT_BEHIND_LOADER) && defined(APP_TEST_HANG)
    /* Test image only (firmware_slot_hang): hangs at once, never feeds. */
    for (;;) {
    }
#endif
#if !defined(APP_TEST_NO_USB)
    usb_hw_init();
#endif
#ifdef BOOT_BEHIND_LOADER
    const uint32_t trial_t0 = tick_ms();
    bool confirming = false;
    uint32_t confirm_at = 0;
#endif
    unsigned phase = 0;
    for (;;) {
        if (panel_app_menu()) {
            /* A panel menu runs instead of the keybed scans (stock runs it as
             * a loop of its own: the keys are silent meanwhile). */
            panel_app_menu_step();
        } else {
            panel_app_plan(phase);
            keybed_hw_scan(&keybed, scan_idle);
            keybed_events(&keybed, tick_velocity(), on_key);
            service();
            panel_app_step(phase, &keybed);
            phase = phase == 2u ? 0u : phase + 1u;
        }
        service();
        debounce_messages();
#ifdef BOOT_BEHIND_LOADER
        /* Behind our loader the image holds no flash write at all: both
         * requests go to the loader through the RAM cell. */
        if (service_update_requested()) {
            usb_hw_detach();
#ifdef BOOT_UB_APP
            /* Behind the unified bootloader: iMap's request writes the flag,
             * as stock does (design 7), so the image works behind either
             * bootloader. */
            update_flag_write_and_reset(); /* does not return */
#else
            boot_request_reset(BOOT_REQ_VENDOR_UPDATE); /* does not return */
#endif
        }
        if (service_loader_requested()) {
            usb_hw_detach();
            boot_request_reset(BOOT_REQ_UPDATE); /* does not return */
        }
#ifndef APP_TEST_NO_LICK_FEED /* test image firmware_slot_o9: the O9 check on the unit */
        if (!on_trial && (CRM_CTRLSTS_REG & 2u)) {
            /* Not on trial, yet the watchdog's clock runs (LICKSTBL; the
             * watchdog forces LICK on). Only if a reset did not stop the
             * watchdog (O9 false): feed it, so a confirmed image is not
             * reset every 8 s. With O9 true this never runs. */
            wdt_feed();
        }
#endif
        if (on_trial) {
            const uint32_t now = tick_ms();
            if (now - trial_t0 < APP_TRIAL_FEED_MS) {
                wdt_feed();
            }
            if (!confirming && service_version_replies() != 0) {
                confirming = true;
                confirm_at = now;
            }
            if (confirming && now - confirm_at >= APP_CONFIRM_DELAY_MS) {
                usb_hw_detach();
                boot_request_reset(BOOT_REQ_CONFIRM); /* does not return */
            }
        }
#else
        if (service_update_requested()) {
            usb_hw_detach();
            update_flag_write_and_reset(); /* does not return */
        }
#endif
        main_passes++;
    }
}

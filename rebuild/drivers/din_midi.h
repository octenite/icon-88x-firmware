#ifndef DRIVERS_DIN_MIDI_H
#define DRIVERS_DIN_MIDI_H

#include <stdbool.h>
#include <stdint.h>

/* DIN MIDI out on USART1 TX (PA9), as stock 1.06 sends it (M5; FINDINGS
 * "DIN MIDI out"; stock set-up FUN_08013240(31250), send FUN_08014878 ->
 * FUN_08008C58).
 *
 * Stock copies the three data bytes of every USB-MIDI packet it sends to
 * USART1, always three (no running status, no CIN length), in the order of
 * the USB packets, busy-waiting on TDBE after each byte (about 320 us each,
 * so about 0.96 ms per packet in whatever context sent it).
 *
 * din_midi_init: as stock's set-up, register for register: GPIOA and USART1
 * clocks (APB2EN bits 2, 14), PA9 nibble 0x9 (multiplexed push-pull, 10
 * MHz), BAUDR 0x0C00 (96 MHz / 3072 = 31,250 baud), 8 data bits, no parity,
 * one stop bit (CTRL2 STOPBN 0), TEN and UEN. Not built (STOCK-DIFFERENCES
 * I19): REN, RDBFIEN, NVIC IRQ 37 and PA10 (stock: input with pull-up, and a
 * receive interrupt whose handler never reads DT). IOMUX is never written.
 *
 * Stock sends three bytes for every packet; the rebuild sends each message's
 * MIDI length (F24, the user's decision 2026-12-21; app/service.c takes it
 * from the code index number, core/config).
 *
 * din_midi_put: queues one message's n bytes (1-3) whole, or drops them whole
 * and counts it when the ring has no room for all of them (I20).
 * din_midi_poll: moves the next byte to DT when TDBE is set; never waits.
 * The main loop calls it from the USB service, which runs in every keybed
 * settle wait (about every 175 us; a byte takes 320 us), so the line stays
 * busy without the scan ever waiting for the UART (I20). Polled, not
 * interrupt-driven as FIRMWARE-PLAN 5.2 first planned. */
#define DIN_MIDI_RING 1024u

void din_midi_init(void);
void din_midi_put(const uint8_t *bytes, uint8_t n);
void din_midi_poll(void);
uint32_t din_midi_dropped(void);

#endif

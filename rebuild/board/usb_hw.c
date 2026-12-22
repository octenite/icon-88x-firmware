/* USB hardware for the AT32F403A: unique ID, D+ pull-up, interrupts, time. */
#include "usb_hw.h"

#include "at32f403a_407.h"
#include "tick.h"
#include "tusb.h"
#include "device/dcd.h"
#include "usb_midi.h"

#define UID_BASE 0x1FFFF7E8u
#define USB_BASE_ADDR 0x40005C00u

void usb_hw_init(void)
{
    const volatile uint32_t *u = (const volatile uint32_t *)UID_BASE;
    const uint32_t uid[3] = {u[0], u[1], u[2]};

    /* Detach so the host re-enumerates. The USB clock is already on
     * (clock_init). dcd_init calls dcd_connect at the end of tusb_init. */
    dcd_disconnect(0);
    tick_delay_ms(USB_HW_DETACH_MS);
    usb_midi_start(uid);
}

void usb_hw_detach(void)
{
    dcd_disconnect(0);
    tick_delay_ms(USB_HW_DETACH_MS);
}

/* --- D+ pull-up ------------------------------------------------------------
 * TinyUSB's fsdev driver compiles dcd_connect/dcd_disconnect only for parts
 * with an STM32-style pull-up macro, so on the AT32 they are the weak no-op
 * defaults of usbd.c and the pull-up is never driven (found by booting the
 * image in the emulator, 2026-12-15). These are Artery's usb_connect /
 * usb_disconnect (at32f403a_407_usb.c), the same two bits stock's
 * FUN_08014030 clears: CTRL.disusb (bit 1) and CFG.puo (bit 1). */
void dcd_connect(uint8_t rhport)
{
    (void)rhport;
    *(volatile uint32_t *)(USB_BASE_ADDR + 0x40) &= ~(1u << 1);
    *(volatile uint32_t *)(USB_BASE_ADDR + 0x60) &= ~(1u << 1);
}

void dcd_disconnect(uint8_t rhport)
{
    (void)rhport;
    *(volatile uint32_t *)(USB_BASE_ADDR + 0x40) |= (1u << 1);
    *(volatile uint32_t *)(USB_BASE_ADDR + 0x60) |= (1u << 1);
}

/* --- interrupts: every line the AT32 port may enable (fsdev_at32.h) ------- */

void USBFS_H_CAN1_TX_IRQHandler(void) { tud_int_handler(0); }
void USBFS_L_CAN1_RX0_IRQHandler(void) { tud_int_handler(0); }
void USBFSWakeUp_IRQHandler(void) { tud_int_handler(0); }
void USBFS_MAPH_IRQHandler(void) { tud_int_handler(0); }
void USBFS_MAPL_IRQHandler(void) { tud_int_handler(0); }

uint32_t tusb_time_millis_api(void)
{
    return tick_ms();
}

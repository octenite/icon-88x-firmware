/*
 * Vector table and reset handler for the application at 0x08006000.
 *
 * Written in C instead of using Artery's startup_at32f403a_407.s because the
 * reset path differs: the vendor bootloader jumps here with the PLL running
 * and VTOR still pointing at its own table, so VTOR is moved first, before
 * anything else can fault or take an interrupt. Interrupt positions follow
 * Artery's GCC startup file for the AT32F403A/407 (16 core entries + 81 IRQs).
 */
#include <stdint.h>

#include "board.h"

extern uint32_t _estack;
extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss;

int main(void);
void Reset_Handler(void);

void Default_Handler(void)
{
    for (;;) {
    }
}

#define WEAK_ALIAS __attribute__((weak, alias("Default_Handler")))

void NMI_Handler(void) WEAK_ALIAS;
void HardFault_Handler(void) WEAK_ALIAS;
void MemManage_Handler(void) WEAK_ALIAS;
void BusFault_Handler(void) WEAK_ALIAS;
void UsageFault_Handler(void) WEAK_ALIAS;
void SVC_Handler(void) WEAK_ALIAS;
void DebugMon_Handler(void) WEAK_ALIAS;
void PendSV_Handler(void) WEAK_ALIAS;
void SysTick_Handler(void) WEAK_ALIAS;

/* The three interrupt lines stock 1.06 uses (FINDINGS "The stock firmware
 * image"): 20 USB low priority, 25 timer 1 overflow, 37 USART1. */
void USBFS_L_CAN1_RX0_IRQHandler(void) WEAK_ALIAS;
void TMR1_OVF_TMR10_IRQHandler(void) WEAK_ALIAS;
void USART1_IRQHandler(void) WEAK_ALIAS;
/* The other USB lines TinyUSB's AT32 port may enable (fsdev_at32.h):
 * 19 high priority, 42 wake-up, 73/74 when the USB interrupts are remapped. */
void USBFS_H_CAN1_TX_IRQHandler(void) WEAK_ALIAS;
void USBFSWakeUp_IRQHandler(void) WEAK_ALIAS;
void USBFS_MAPH_IRQHandler(void) WEAK_ALIAS;
void USBFS_MAPL_IRQHandler(void) WEAK_ALIAS;

#define IRQ_COUNT 81u

typedef void (*vector_t)(void);

__attribute__((section(".isr_vector"), used))
const vector_t g_vectors[16u + IRQ_COUNT] = {
    [0] = (vector_t)(uintptr_t)&_estack,
    [1] = Reset_Handler,
    [2] = NMI_Handler,
    [3] = HardFault_Handler,
    [4] = MemManage_Handler,
    [5] = BusFault_Handler,
    [6] = UsageFault_Handler,
    [11] = SVC_Handler,
    [12] = DebugMon_Handler,
    [14] = PendSV_Handler,
    [15] = SysTick_Handler,
    [16 + 0 ... 16 + IRQ_COUNT - 1] = Default_Handler,
    [16 + 20] = USBFS_L_CAN1_RX0_IRQHandler,
    [16 + 25] = TMR1_OVF_TMR10_IRQHandler,
    [16 + 37] = USART1_IRQHandler,
    [16 + 19] = USBFS_H_CAN1_TX_IRQHandler,
    [16 + 42] = USBFSWakeUp_IRQHandler,
    [16 + 73] = USBFS_MAPH_IRQHandler,
    [16 + 74] = USBFS_MAPL_IRQHandler,
};

#define SCB_VTOR  (*(volatile uint32_t *)0xE000ED08u)
#define SCB_CPACR (*(volatile uint32_t *)0xE000ED88u)
#define SYST_CSR  (*(volatile uint32_t *)0xE000E010u)
#define SCB_ICSR  (*(volatile uint32_t *)0xE000ED04u)
#define NVIC_ICER ((volatile uint32_t *)0xE000E180u)
#define NVIC_ICPR ((volatile uint32_t *)0xE000E280u)

void Reset_Handler(void)
{
    /* First statement, as in stock (FIRMWARE-PLAN 3.5). */
    SCB_VTOR = BOARD_APP_BASE;
    /* The build uses the hard-float ABI: give CP10/CP11 full access before
     * any compiled code could touch an FPU register. */
    SCB_CPACR |= (3u << 20) | (3u << 22);
    /* Whatever the bootloader left running: stop SysTick, disable and clear
     * every interrupt line, so nothing lands in Default_Handler. (Read: the
     * bootloader enables none on the normal path and disables IRQ 20 before
     * jumping; this does not rely on that.) */
    SYST_CSR = 0u;
    SCB_ICSR = (1u << 25) | (1u << 27); /* PENDSTCLR, PENDSVCLR */
    for (unsigned i = 0; i < 8u; i++) {
        NVIC_ICER[i] = 0xFFFFFFFFu;
        NVIC_ICPR[i] = 0xFFFFFFFFu;
    }
    __asm volatile("dsb\n\tisb" ::: "memory");

    const uint32_t *src = &_sidata;
    for (uint32_t *dst = &_sdata; dst < &_edata;) {
        *dst++ = *src++;
    }
    for (uint32_t *dst = &_sbss; dst < &_ebss;) {
        *dst++ = 0u;
    }

    (void)main();
    for (;;) {
    }
}

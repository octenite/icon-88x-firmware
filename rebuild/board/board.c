#include "board.h"

#include "at32f403a_407.h"
#include "clock.h"
#include "tick.h"

void board_early_init(void)
{
    /* Artery's SystemInit switches the system clock back to HICK, turns off
     * HEXT and the PLL and clears CRM->cfg, which undoes the bootloader's
     * clock set-up (FIRMWARE-PLAN 3.5). It also sets VTOR to FLASH_BASE,
     * the bootloader's table, so VTOR is put back immediately afterwards;
     * interrupts are all disabled at this point (Reset_Handler). */
    SystemInit();
    SCB->VTOR = BOARD_APP_BASE;
    __DSB();
    __ISB();

    /* Stock FUN_08012A1C(3): AIRCR priority grouping 3. */
    NVIC_SetPriorityGrouping(3);

    clock_init();
    tick_init();
    __enable_irq();

    /* No GPIO pin is configured and no other peripheral is reset in M1b:
     * the pins stay as the bootloader configured them (FIRMWARE-PLAN 9).
     * clock_init only opens the GPIOA clock gate, as stock has it. */
}

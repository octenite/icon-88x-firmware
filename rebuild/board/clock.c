#include "clock.h"

#include "at32f403a_407.h"

/* Stock FUN_080133A0, call by call (research/evidence/
 * fw-88X-1.06-clock-usart-setup.txt); the arguments are the stock
 * constants, named by Artery's enum values:
 *   crm_reset; HEXT on, wait; pll_config(2, 0x2F, 1); hext_div(0); PLL on,
 *   wait flag 0x19; ahb_div(0); apb2_div(4); apb1_div(4); auto_step(1);
 *   sysclk_switch(2), wait; auto_step(0); core clock update.
 * Then the USB clock as FUN_08013F70(1): PLL source, divider for 192 MHz. */
void clock_init(void)
{
    crm_reset();

    crm_clock_source_enable(CRM_CLOCK_SOURCE_HEXT, TRUE);
    while (crm_flag_get(CRM_HEXT_STABLE_FLAG) != SET) {
    }

    crm_pll_config(CRM_PLL_SOURCE_HEXT_DIV, CRM_PLL_MULT_48, CRM_PLL_OUTPUT_RANGE_GT72MHZ);
    crm_hext_clock_div_set(CRM_HEXT_DIV_2);

    crm_clock_source_enable(CRM_CLOCK_SOURCE_PLL, TRUE);
    while (crm_flag_get(CRM_PLL_STABLE_FLAG) != SET) {
    }

    crm_ahb_div_set(CRM_AHB_DIV_1);
    crm_apb2_div_set(CRM_APB2_DIV_2);
    crm_apb1_div_set(CRM_APB1_DIV_2);

    crm_auto_step_mode_enable(TRUE);
    crm_sysclk_switch(CRM_SCLK_PLL);
    while (crm_sysclk_switch_status_get() != CRM_SCLK_PLL) {
    }
    crm_auto_step_mode_enable(FALSE);

    system_core_clock_update();

    /* GPIOA clock on, no pin configured: the bootloader gates it off before
     * jumping (FIRMWARE-PLAN 3.5) and stock has it on when it starts USB
     * (PA11/PA12). Whether the USB pins need it is not settled (Artery's USB
     * examples enable GPIOA for their button anyway), so match stock. */
    crm_periph_clock_enable(CRM_GPIOA_PERIPH_CLOCK, TRUE);

    crm_usb_clock_source_select(CRM_USB_CLOCK_SOURCE_PLL);
    crm_usb_clock_div_set(CRM_USB_DIV_4);
    crm_periph_clock_enable(CRM_USB_PERIPH_CLOCK, TRUE);
}

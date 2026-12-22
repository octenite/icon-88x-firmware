#include "ub_hw.h"

#include "at32f403a_407.h"

/* --- clock ------------------------------------------------------------------ */

/* Bounded wait for a CRM flag; about 400 k polls, far over 50 ms at the
 * internal 8 MHz clock. */
static bool wait_flag(uint32_t flag)
{
    for (uint32_t n = 400000u; n; n--) {
        if (crm_flag_get(flag) == SET) {
            return true;
        }
    }
    return false;
}

bool ub_clock_init(void)
{
    /* As board/clock.c (stock FUN_080133A0), with bounded waits, and without
     * its last part (GPIOA clock, USB clock source and divider): the vendor
     * bootloader leaves those at reset on a normal start (UB-L1 reference,
     * design section 4). The update mode sets them for itself. */
    crm_reset();
    crm_clock_source_enable(CRM_CLOCK_SOURCE_HEXT, TRUE);
    if (!wait_flag(CRM_HEXT_STABLE_FLAG)) {
        crm_clock_source_enable(CRM_CLOCK_SOURCE_HEXT, FALSE);
        return false;
    }
    crm_pll_config(CRM_PLL_SOURCE_HEXT_DIV, CRM_PLL_MULT_48, CRM_PLL_OUTPUT_RANGE_GT72MHZ);
    crm_hext_clock_div_set(CRM_HEXT_DIV_2);
    crm_clock_source_enable(CRM_CLOCK_SOURCE_PLL, TRUE);
    if (!wait_flag(CRM_PLL_STABLE_FLAG)) {
        return false;
    }
    crm_ahb_div_set(CRM_AHB_DIV_1);
    crm_apb2_div_set(CRM_APB2_DIV_2);
    crm_apb1_div_set(CRM_APB1_DIV_2);
    crm_auto_step_mode_enable(TRUE);
    crm_sysclk_switch(CRM_SCLK_PLL);
    for (uint32_t n = 400000u; n && crm_sysclk_switch_status_get() != CRM_SCLK_PLL; n--) {
    }
    crm_auto_step_mode_enable(FALSE);
    system_core_clock_update();
    return crm_sysclk_switch_status_get() == CRM_SCLK_PLL;
}

/* --- pins ------------------------------------------------------------------- */

#define IOMUX_REMAP_REG (*(volatile uint32_t *)0x40010004u)
#define IOMUX_REMAP7_REG (*(volatile uint32_t *)0x40010030u)

/* The vendor's hand-off state, captured at UB-L1 (research/evidence/
 * ub1-2026-12-17/l1/handoff-decoded.txt). */
#define REF_REMAP 0x02000000u  /* SWJ_CFG 010: JTAG off, SWD on */
#define REF_REMAP7 0x00020000u /* SWJTAG_GMUX 010: the same */
#define REF_B_CFGL 0x11111411u
#define REF_B_CFGH 0x11111155u
#define REF_B_ODT 0x0000FF1Bu
#define REF_C_CFGL 0x88888888u
#define REF_C_CFGH 0x44411111u
#define REF_C_ODT 0x00001FFFu
#define REF_D_CFGL 0x44444144u
#define REF_D_CFGH 0x44444444u
#define REF_D_ODT 0x00000004u
/* GPIOA: its clock is off at the hand-off, so the bench could not read it;
 * the vendor's start-up (run in the emulator) configures PA4-PA7 and PA8
 * (keybed drive lines) and PA15 (74HC138 address) as outputs, all driven
 * high (it sets them through the set register: levels 0x81F0). Only those
 * pins' fields are written (UB5): the others, PA9-PA14 with the SWD pins
 * among them, keep whatever the chip's reset left there, as with the
 * vendor. */
#define REF_A_CFGL_MASK 0xFFFF0000u /* PA4-PA7 */
#define REF_A_CFGL 0x11110000u
#define REF_A_CFGH_MASK 0xF000000Fu /* PA8, PA15 */
#define REF_A_CFGH 0x10000001u
#define REF_A_ODT 0x000081F0u

void ub_pins_reference(void)
{
    crm_periph_clock_enable(CRM_IOMUX_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_GPIOA_PERIPH_CLOCK, TRUE); /* off again at the hand-off */
    crm_periph_clock_enable(CRM_GPIOB_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_GPIOC_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_GPIOD_PERIPH_CLOCK, TRUE);
    IOMUX_REMAP_REG = REF_REMAP;
    IOMUX_REMAP7_REG = REF_REMAP7;
    /* levels first, then the modes, so every output starts at its level */
    GPIOB->odt = REF_B_ODT;
    GPIOB->cfglr = REF_B_CFGL;
    GPIOB->cfghr = REF_B_CFGH;
    GPIOC->odt = REF_C_ODT;
    GPIOC->cfglr = REF_C_CFGL;
    GPIOC->cfghr = REF_C_CFGH;
    GPIOD->odt = REF_D_ODT;
    GPIOD->cfglr = REF_D_CFGL;
    GPIOD->cfghr = REF_D_CFGH;
    GPIOA->odt = REF_A_ODT;
    GPIOA->cfglr = (GPIOA->cfglr & ~REF_A_CFGL_MASK) | REF_A_CFGL;
    GPIOA->cfghr = (GPIOA->cfghr & ~REF_A_CFGH_MASK) | REF_A_CFGH;
}

static void settle(void)
{
    for (volatile uint32_t i = 0; i < 2000u; i++) { /* > 10 us at 192 MHz */
    }
}

bool ub_buttons_update(void)
{
    /* Every keybed drive line high (inactive) during the scan, so a piano
     * key held at power-on cannot pull a return line low and look like a
     * button (SAFETY 15e). The reference leaves PB5-PB7 low; they are set
     * back to it after the scan. The other drive lines (PA4-PA8, PB0, PB1,
     * PB10-PB15, PC8-PC12, PD2) are high in the reference already. */
    GPIOB->scr = (1u << 5) | (1u << 6) | (1u << 7);
    uint32_t hits = 0;
    for (uint32_t pass = 0; pass < 4u; pass++) {
        GPIOB->scr = 1u << 3; /* row 1: PB3 high, PB4 low, PA15 low */
        GPIOB->clr = 1u << 4;
        GPIOA->clr = 1u << 15;
        settle();
        const uint32_t pressed = ~GPIOC->idt & 0xFFu;
        if ((pressed & 0x14u) == 0x14u) {
            hits++;
        }
    }
    GPIOB->odt = REF_B_ODT; /* address lines back to the reference levels */
    GPIOA->odt = REF_A_ODT;
    return hits == 4u;
}

/* --- panel: CH423S on PB8 (SCL) / PB9 (SDA), open drain ---------------------- */

static void bus_delay(void)
{
    for (volatile uint32_t i = 0; i < 40u; i++) {
    }
}

static void scl(uint32_t h)
{
    if (h) {
        GPIOB->scr = 1u << 8;
    } else {
        GPIOB->clr = 1u << 8;
    }
    bus_delay();
}

static void sda(uint32_t h)
{
    if (h) {
        GPIOB->scr = 1u << 9;
    } else {
        GPIOB->clr = 1u << 9;
    }
    bus_delay();
}

/* One frame: start, command byte, data byte (each with a ninth clock, SDA
 * released; the CH423 answer is not read), stop. FINDINGS "LED and display
 * driver". */
static void ch423(uint8_t cmd, uint8_t data)
{
    const uint8_t b[2] = {cmd, data};
    sda(1);
    scl(1);
    sda(0);
    scl(0);
    for (uint32_t k = 0; k < 2u; k++) {
        for (int i = 7; i >= 0; i--) {
            sda((b[k] >> i) & 1u);
            scl(1);
            scl(0);
        }
        sda(1);
        scl(1);
        scl(0);
    }
    sda(0);
    scl(1);
    sda(1);
}

static void ch423_reg(uint8_t n, uint8_t v)
{
    ch423((uint8_t)(0x60u + 2u * n), v);
}

void ub_panel_init(void)
{
    for (uint8_t n = 0; n < 16u; n++) {
        ch423_reg(n, 0);
    }
    ch423(0x48, 0x17); /* 16 dynamic commons, open drain, as the vendor */
    for (uint8_t n = 0; n < 16u; n++) {
        ch423_reg(n, 0);
    }
}

/* Segments: A bit 4, B 6, C 1, D 2, E 3, F 5, G 0 (FINDINGS "Display font"). */
enum { SA = 0x10, SB = 0x40, SC = 0x02, SD = 0x04, SE = 0x08, SF = 0x20, SG = 0x01 };
static const uint8_t digit_font[10] = {
    SA | SB | SC | SD | SE | SF, SB | SC, SA | SB | SD | SE | SG, SA | SB | SC | SD | SG, SB | SC | SF | SG,
    SA | SC | SD | SF | SG, SA | SC | SD | SE | SF | SG, SA | SB | SC, SA | SB | SC | SD | SE | SF | SG,
    SA | SB | SC | SD | SF | SG,
};

void ub_panel_digits(uint8_t d0, uint8_t d1, uint8_t d2)
{
    ch423_reg(2, d0);
    ch423_reg(3, d1);
    ch423_reg(4, d2);
}

void ub_panel_update_mode(void)
{
    ub_panel_digits(SA | SB | SE | SF | SG, SB | SC | SD | SE | SF, SG); /* P U - */
}

void ub_panel_number(uint32_t n)
{
    if (n > 999u) {
        n = 999u;
    }
    ub_panel_digits(digit_font[n / 100u], digit_font[n / 10u % 10u], digit_font[n % 10u]);
}

void ub_panel_error(uint8_t code)
{
    ub_panel_digits(SA | SD | SE | SF | SG, SE | SG, digit_font[code % 10u]); /* E r n */
}

/* --- hand-off ---------------------------------------------------------------- */

void ub_handoff_jump(uint32_t base)
{
    __disable_irq();
    /* Peripherals the bootloader may have used, back to the reference: USB
     * (update mode always ends in a reset, so normally untouched), GPIOA,
     * the USB clock divider, SysTick, the NVIC. */
    crm_periph_clock_enable(CRM_USB_PERIPH_CLOCK, FALSE);
    crm_periph_clock_enable(CRM_GPIOA_PERIPH_CLOCK, FALSE);
    crm_usb_clock_div_set(CRM_USB_DIV_1_5);
    SysTick->CTRL = 4u;
    SysTick->LOAD = 0;
    SysTick->VAL = 0;
    for (uint32_t i = 0; i < 8u; i++) {
        NVIC->ICER[i] = 0xFFFFFFFFu;
        NVIC->ICPR[i] = 0xFFFFFFFFu;
    }
    SCB->VTOR = 0x08000000u;           /* as the vendor (UB-L1: VTOR 0x08000000) */
    SCB->AIRCR = 0x05FA0300u;          /* priority grouping 3, as the vendor */
    SCB->CPACR |= 0xFu << 20;          /* FPU full access, as the vendor */
    __DSB();
    __ISB();
    const uint32_t sp = ((const volatile uint32_t *)base)[0];
    const uint32_t pc = ((const volatile uint32_t *)base)[1];
    __enable_irq();
    __asm__ __volatile__("msr msp, %0\n\tbx %1" : : "r"(sp), "r"(pc) : "memory");
    __builtin_unreachable();
}

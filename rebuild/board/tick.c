#include "tick.h"

#include "at32f403a_407.h"

static volatile uint32_t ticks;
static volatile uint16_t velocity_ticks; /* stock 0x20000170 */

void tick_init(void)
{
    crm_clocks_freq_type f;
    crm_clocks_freq_get(&f);
    crm_periph_clock_enable(CRM_TMR1_PERIPH_CLOCK, TRUE);
    /* Stock FUN_08013530: period 0x13, prescaler (APB2 * 2) / 100000 - 1
     * (1919 with APB2 = 96 MHz): 100 kHz count, overflow every 200 us. */
    tmr_base_init(TMR1, 0x13, (f.apb2_freq * 2u) / 100000u - 1u);
    tmr_cnt_dir_set(TMR1, TMR_COUNT_UP);
    tmr_interrupt_enable(TMR1, TMR_OVF_INT, TRUE);
    NVIC_SetPriority(TMR1_OVF_TMR10_IRQn, 1);
    NVIC_EnableIRQ(TMR1_OVF_TMR10_IRQn);
    tmr_counter_enable(TMR1, TRUE);
}

void TMR1_OVF_TMR10_IRQHandler(void)
{
    if (tmr_interrupt_flag_get(TMR1, TMR_OVF_FLAG) != RESET) {
        tmr_flag_clear(TMR1, TMR_OVF_FLAG);
        ticks++;
        if ((ticks & 3u) == 0) { /* every 4th update: 800 us (stock IRQ25_Handler) */
            velocity_ticks++;
        }
    }
}

uint32_t tick_count(void)
{
    return ticks;
}

const volatile uint16_t *tick_velocity(void)
{
    return &velocity_ticks;
}

uint32_t tick_ms(void)
{
    return ticks / 5u;
}

void tick_delay_ms(uint32_t ms)
{
    uint32_t start = ticks;
    while (ticks - start < ms * 5u) {
    }
}

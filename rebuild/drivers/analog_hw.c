#include "analog_hw.h"

#include <stdbool.h>

#include "analog.h"
#include "at32f403a_407.h"

#define APB2EN_GPIOA (1u << 2)
#define APB2EN_ADC1 (1u << 9)
#define APB2EN_ADC3 (1u << 15)

#define CTRL1_SQEN (1u << 8)
#define CTRL1_CMODE_MASK (0xFu << 16)
#define CTRL2_ADCEN (1u << 0)
#define CTRL2_RPEN (1u << 1)
#define CTRL2_ADCALINIT (1u << 3)
#define CTRL2_ADCAL (1u << 2)
#define CTRL2_DTALIGN (1u << 11)
#define CTRL2_OCTESEL_MASK (7u << 17)
#define CTRL2_OCTESEL_SOFTWARE (7u << 17)
#define CTRL2_OCTEN (1u << 20)
#define CTRL2_OCSWTRG (1u << 22)
#define CTRL2_OCTESEL_H (1u << 25)
#define OSQ1_OCLEN_SHIFT 20u
#define STS_OCCE (1u << 1)
#define SAMPLE_TIME 7u

/* Stock FUN_08006320 / FUN_08006398, call by call. */
static void adc_setup(adc_type *adc, uint32_t clock_bit, uint32_t seq_len)
{
    CRM->apb2en |= clock_bit;
    CRM->cfg = (CRM->cfg & ~(3u << 14)) | (2u << 14); /* ADCDIV[1:0] = 2 */
    CRM->cfg &= ~(1u << 28);                          /* ADCDIV[2] = 0: PCLK2 / 6 */
    ADC1->ctrl1 &= ~CTRL1_CMODE_MASK;                 /* independent (stock writes ADC1's for both) */
    adc->ctrl1 &= ~CTRL1_SQEN;
    adc->ctrl2 &= ~CTRL2_RPEN;
    adc->ctrl2 &= ~CTRL2_DTALIGN;
    adc->osq1 = (adc->osq1 & ~(0xFu << OSQ1_OCLEN_SHIFT)) | ((seq_len - 1u) & 0xFu) << OSQ1_OCLEN_SHIFT;
    adc->ctrl2 &= ~CTRL2_OCTESEL_H;
    adc->ctrl2 = (adc->ctrl2 & ~CTRL2_OCTESEL_MASK) | CTRL2_OCTESEL_SOFTWARE;
    adc->ctrl2 |= CTRL2_OCTEN;
    adc->ctrl2 |= CTRL2_ADCEN;
    adc->ctrl2 |= CTRL2_ADCALINIT;
    while (adc->ctrl2 & CTRL2_ADCALINIT) {
    }
    adc->ctrl2 |= CTRL2_ADCAL;
    while (adc->ctrl2 & CTRL2_ADCAL) {
    }
}

void analog_hw_init(void)
{
    /* Stock FUN_0800B3E4: GPIOA clock, PA0-PA3 analog (nibbles 0). */
    CRM->apb2en |= APB2EN_GPIOA;
    GPIOA->cfglr &= ~0xFFFFu;
    adc_setup(ADC1, APB2EN_ADC1, 1u);
    adc_setup(ADC3, APB2EN_ADC3, 3u);
}

static const struct {
    adc_type *adc;
    uint8_t ch;
} input[4] = {{ADC3, 2}, {ADC3, 3}, {ADC1, 0}, {ADC3, 1}};

/* Stock FUN_0800B254 / FUN_0800B288's first half: channel ch first in the
 * ordinary sequence with sample time 7, software trigger. */
static void start(uint8_t index)
{
    adc_type *adc = input[index].adc;
    const uint32_t ch = input[index].ch;
    adc->spt2 = (adc->spt2 & ~(7u << (3u * ch))) | SAMPLE_TIME << (3u * ch);
    adc->osq3 = (adc->osq3 & ~0x1Fu) | ch;
    adc->ctrl2 |= CTRL2_OCSWTRG;
}

/* The readings planned for the coming handlers, in stock's order. */
typedef struct {
    uint8_t index;
    uint8_t cond_above; /* 0: always; else only if the entry before read at least this */
    uint8_t n;          /* conversions collected */
    uint8_t state;      /* PLAN_* */
    uint8_t value;
    uint16_t s[ANALOG_CONVERSIONS];
} planned;

enum { PLAN_WAIT = 0, PLAN_DONE, PLAN_SKIPPED, PLAN_TAKEN };

static planned plan[ANALOG_HW_PLAN_MAX];
static uint8_t plan_len;
static int8_t busy = -1; /* the plan entry whose conversion is in progress */

/* Ends the conversion in progress, if any, and starts no other: whatever is
 * left of a plan is dropped. */
static void drain(void)
{
    if (busy >= 0) {
        adc_type *adc = input[plan[busy].index].adc;
        while (!(adc->sts & STS_OCCE)) {
        }
        (void)adc->odt;
        busy = -1;
    }
}

void analog_hw_plan(const uint8_t *index, const uint8_t *cond_above, unsigned n)
{
    drain();
    plan_len = 0;
    for (unsigned i = 0; i < n && i < ANALOG_HW_PLAN_MAX; i++) {
        plan[i].index = index[i];
        plan[i].cond_above = cond_above ? cond_above[i] : 0u;
        plan[i].n = 0;
        plan[i].state = PLAN_WAIT;
        plan_len++;
    }
}

/* One step: collect a finished conversion, start the next one. Returns true
 * while planned work is left. */
static bool step(void)
{
    if (busy >= 0) {
        planned *p = &plan[busy];
        adc_type *adc = input[p->index].adc;
        if (!(adc->sts & STS_OCCE)) {
            return true;
        }
        p->s[p->n++] = (uint16_t)adc->odt;
        if (p->n == ANALOG_CONVERSIONS) {
            p->value = analog_reduce(p->s);
            p->state = PLAN_DONE;
        }
        busy = -1;
    }
    for (unsigned i = 0; i < plan_len; i++) {
        planned *p = &plan[i];
        if (p->state != PLAN_WAIT) {
            continue;
        }
        if (p->n == 0u && p->cond_above) {
            /* The fader's value reading: only if its threshold reading (the
             * entry before) is above the handler's threshold, as stock's
             * handler asks for it. */
            const planned *q = &plan[i - 1u];
            if (q->state == PLAN_WAIT) {
                return true; /* not decided yet: the entry before is still running */
            }
            if (q->value < p->cond_above) {
                p->state = PLAN_SKIPPED;
                continue;
            }
        }
        start(p->index);
        busy = (int8_t)i;
        return true;
    }
    return false;
}

void analog_hw_poll(void)
{
    (void)step();
}

void analog_hw_finish(void)
{
    while (step()) {
    }
}

/* Stock FUN_0800B254 / FUN_0800B288 whole: start, wait, the data. */
static uint16_t convert(uint8_t index, void (*idle)(void))
{
    adc_type *adc = input[index].adc;
    start(index);
    while (!(adc->sts & STS_OCCE)) {
        if (idle) {
            idle();
        }
    }
    return (uint16_t)adc->odt;
}

uint8_t analog_hw_read(uint8_t index, void (*idle)(void))
{
    if (index > 3u) {
        return 0;
    }
    /* The next planned reading of this input, finished if need be (the
     * entries before it finish first, in order). */
    for (unsigned i = 0; i < plan_len; i++) {
        planned *p = &plan[i];
        if (p->index != index || p->state == PLAN_TAKEN || p->state == PLAN_SKIPPED) {
            continue;
        }
        while (p->state == PLAN_WAIT && step()) {
            if (idle) {
                idle();
            }
        }
        if (p->state == PLAN_DONE) {
            p->state = PLAN_TAKEN;
            return p->value;
        }
        break;
    }
    /* Not planned (or skipped against the handler's own decision): read it
     * now, as stock does. */
    analog_hw_finish();
    uint16_t s[ANALOG_CONVERSIONS];
    for (unsigned i = 0; i < ANALOG_CONVERSIONS; i++) {
        s[i] = convert(index, idle);
    }
    return analog_reduce(s);
}

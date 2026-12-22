#include "din_midi.h"

#include "at32f403a_407.h"

#define APB2EN_GPIOA (1u << 2)
#define APB2EN_USART1 (1u << 14)
#define PA9_NIBBLE_SHIFT 4u       /* CFGHR: pin 9 */
#define PA9_MUX_PUSH_PULL 0x9u    /* stock's nibble: CNF 10 (multiplexed push-pull), MODE 01 */
#define BAUDR_31250 0x0C00u       /* stock's value: PCLK2 96 MHz / 3072 */
#define CTRL1_TEN (1u << 3)
#define CTRL1_PEN (1u << 10)
#define CTRL1_PSEL (1u << 9)
#define CTRL1_DBN (1u << 12)
#define CTRL1_UEN (1u << 13)
#define CTRL2_STOPBN_MASK (3u << 12)
#define STS_TDBE (1u << 7)

static uint8_t ring[DIN_MIDI_RING];
static uint32_t head, tail; /* free-running; count = head - tail */
static uint32_t dropped;

void din_midi_init(void)
{
    head = tail = 0;
    dropped = 0;
    CRM->apb2en |= APB2EN_GPIOA | APB2EN_USART1;
    GPIOA->cfghr = (GPIOA->cfghr & ~(0xFu << PA9_NIBBLE_SHIFT)) | PA9_MUX_PUSH_PULL << PA9_NIBBLE_SHIFT;
    USART1->baudr = BAUDR_31250;
    USART1->ctrl1 &= ~(CTRL1_DBN | CTRL1_PEN | CTRL1_PSEL);
    USART1->ctrl2 &= ~CTRL2_STOPBN_MASK;
    USART1->ctrl1 |= CTRL1_TEN;
    USART1->ctrl1 |= CTRL1_UEN;
}

void din_midi_put(const uint8_t *bytes, uint8_t n)
{
    if (DIN_MIDI_RING - (head - tail) < n) {
        dropped++;
        return;
    }
    for (uint8_t i = 0; i < n; i++) {
        ring[head++ % DIN_MIDI_RING] = bytes[i];
    }
}

void din_midi_poll(void)
{
    if (tail != head && (USART1->sts & STS_TDBE)) {
        USART1->dt = ring[tail++ % DIN_MIDI_RING];
    }
}

uint32_t din_midi_dropped(void)
{
    return dropped;
}

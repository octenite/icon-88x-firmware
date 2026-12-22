#include "panel_hw.h"

#include "at32f403a_407.h"
#include "keybed_hw.h"

#define PB3 (1u << 3)
#define PB4 (1u << 4)
#define PA15 (1u << 15)

/* Selects '138 output sel (0-7: A = PB3, B = PB4, C = PA15). */
static void select(unsigned sel)
{
    const uint32_t b_hi = ((sel & 1u) ? PB3 : 0u) | ((sel & 2u) ? PB4 : 0u);
    GPIOB->scr = b_hi | ((PB3 | PB4) & ~b_hi) << 16; /* set the ones, reset the others */
    if (sel & 4u) {
        GPIOA->scr = PA15;
    } else {
        GPIOA->clr = PA15;
    }
}

static void deselect(void)
{
    GPIOB->scr = PB3 | PB4;
    GPIOA->scr = PA15;
}

void panel_hw_scan_buttons(panel_buttons *s, void (*idle)(void))
{
    uint8_t rows[PANEL_ROWS];
    for (unsigned r = 0; r < PANEL_ROWS; r++) {
        select(r);
        keybed_hw_settle(idle);
        rows[r] = (uint8_t)(GPIOC->idt & 0xFFu);
        deselect();
    }
    panel_buttons_update(s, rows);
}

void panel_hw_scan_encoder(panel_encoder *e, void (*idle)(void))
{
    select(4);
    keybed_hw_settle(idle);
    const uint32_t v = GPIOC->idt;
    deselect();
    panel_encoder_update(e, (uint8_t)(v & 1u), (uint8_t)(v >> 1 & 1u));
}

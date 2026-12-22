/* Guard probe: an image in ub_app's layout with the real, pinned
 * stock-settings window (linked through stock_settings_page), and ordinary
 * code that names the settings record's page outside it. In an image whose
 * stock-settings window is pinned only the window may name the pages
 * (drivers/stock_settings_store.h); the build must fail. Never run. */
#include <stdint.h>

#include "stock_settings_store.h"

static volatile uint8_t sink;

int main(void)
{
    sink = *stock_settings_page(STOCK_PAGE_RECORD);
    sink = *(volatile const uint8_t *)0x0803F000u;
    for (;;) {
    }
}

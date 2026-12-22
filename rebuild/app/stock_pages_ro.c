/* Stock's settings pages for reading, in images without the stock-settings
 * writer (every image but ub_app; drivers/stock_settings_store.h). Ordinary
 * code: these images hold no unlock key outside the flag writer's window, so
 * naming the pages cannot write them (flash_guard.py allows the addresses
 * here only because no stock-settings window is pinned in such an image). */
#include <stddef.h>

#include "stock_settings_store.h"

const uint8_t *stock_settings_page(unsigned page)
{
    switch (page) {
    case STOCK_PAGE_CURVE:
        return (const uint8_t *)0x0803D000u;
    case STOCK_PAGE_A:
        return (const uint8_t *)0x0803D800u;
    case STOCK_PAGE_B:
        return (const uint8_t *)0x0803E000u;
    case STOCK_PAGE_RECORD:
        return (const uint8_t *)0x0803F000u;
    default:
        return NULL;
    }
}

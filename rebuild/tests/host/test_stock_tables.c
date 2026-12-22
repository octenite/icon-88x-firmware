/* Consistency checks on the generated stock tables that need no stock image:
 * the descriptors must agree with the facts the plan fixes (3.2). The byte
 * check against the image itself is the separate stock_tables.bytecheck test. */
#include "check.h"
#include "stock_tables.h"

int main(void)
{
    const uint8_t *dev = stock_usb_device_desc;
    CHECK_EQ_INT(dev[0], 18);
    CHECK_EQ_INT(dev[1], 1);
    CHECK_EQ_INT(dev[8] | dev[9] << 8, 0x1D03);   /* VID */
    CHECK_EQ_INT(dev[10] | dev[11] << 8, 0x1029); /* PID */
    CHECK_EQ_INT(dev[12] | dev[13] << 8, 0x0200); /* bcdDevice */

    const uint8_t *cfg = stock_usb_config_desc;
    CHECK_EQ_INT(cfg[1], 2);
    CHECK_EQ_INT(cfg[2] | cfg[3] << 8, STOCK_USB_CONFIG_DESC_SIZE);

    /* Walk the configuration: descriptor lengths must tile it exactly, and
     * both endpoints must be 8-byte bulk on 0x02 / 0x82. */
    size_t p = 0;
    int endpoints = 0;
    while (p < STOCK_USB_CONFIG_DESC_SIZE) {
        CHECK(cfg[p] >= 2);
        if (cfg[p] < 2) {
            break;
        }
        if (cfg[p + 1] == 5) {
            CHECK(cfg[p + 2] == 0x02 || cfg[p + 2] == 0x82);
            CHECK_EQ_INT(cfg[p + 3], 2);
            CHECK_EQ_INT(cfg[p + 4] | cfg[p + 5] << 8, 8);
            endpoints++;
        }
        p += cfg[p];
    }
    CHECK_EQ_INT(p, STOCK_USB_CONFIG_DESC_SIZE);
    CHECK_EQ_INT(endpoints, 2);

    CHECK(strcmp(stock_usb_str_product, "iCON Artist 88X") == 0);
    CHECK(strcmp(stock_usb_str_manufacturer, "iCON") == 0);

    /* Mode tables are whole records. */
    CHECK_EQ_INT(STOCK_MODE6_TABLE_SIZE % 6, 0);
    CHECK_EQ_INT(STOCK_MODE1_TABLE_SIZE % 5, 0);
    CHECK_EQ_INT(STOCK_MODE11_TABLE_SIZE % 5, 0);
    CHECK_DONE();
}

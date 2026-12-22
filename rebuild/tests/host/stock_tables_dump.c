/* Prints every compiled stock table as "name hex" on one line each, so the
 * private checker can compare what the firmware actually contains with the
 * stock image. */
#include <stdio.h>

#include "stock_tables.h"

int main(void)
{
    for (size_t i = 0; i < stock_table_count; i++) {
        const unsigned char *p = stock_table_index[i].data;
        printf("%s ", stock_table_index[i].name);
        for (size_t k = 0; k < stock_table_index[i].size; k++) {
            printf("%02x", p[k]);
        }
        printf("\n");
    }
    return 0;
}

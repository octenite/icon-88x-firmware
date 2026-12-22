/* Guard probe: references the flash driver's sector erase; with
 * --no-flash-write the symbol check must fail the build. Never run. */
#include "at32f403a_407.h"

int main(void)
{
    (void)flash_sector_erase(0x08030000u);
    for (;;) {
    }
}

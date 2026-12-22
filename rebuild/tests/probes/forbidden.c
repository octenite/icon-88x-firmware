/* Guard probe: references flash_fap_enable so that it survives
 * --gc-sections; the symbol check must then fail the build. Never run,
 * never part of the firmware. */
#include "at32f403a_407.h"

int main(void)
{
    (void)flash_fap_enable(FALSE);
    for (;;) {
    }
}

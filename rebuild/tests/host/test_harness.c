/* Proves the host harness runs and reports. Real core/ tests replace it. */
#include "check.h"

int main(void)
{
    CHECK_EQ_INT(1 + 1, 2);
    CHECK(sizeof(int) >= 4);
    CHECK_DONE();
}

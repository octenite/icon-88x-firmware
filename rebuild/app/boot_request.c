#include "boot_request.h"

#include <stdint.h>

#define SCB_AIRCR (*(volatile uint32_t *)0xE000ED0Cu)

void boot_request_reset(boot_request r)
{
    __asm__ __volatile__("cpsid i" ::: "memory");
    boot_cell_write((volatile boot_cell *)BOOT_CELL_ADDR, r, 0);
    __asm__ __volatile__("dsb" ::: "memory");
    SCB_AIRCR = 0x05FA0004u; /* VECTKEY | SYSRESETREQ */
    __asm__ __volatile__("dsb" ::: "memory");
    for (;;) {
    }
}

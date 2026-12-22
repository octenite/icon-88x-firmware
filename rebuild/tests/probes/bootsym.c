/* Guard probe: calls the vendor bootloader's flash-unlock routine
 * (FUN_080019b8) through a symbol the link defines with --defsym. The linker
 * resolves the call as a relative branch, so the image holds no constant
 * for it; only the symbol-address rule can see it. Never run. */
extern void boot_flash_unlock(void);

int main(void)
{
    boot_flash_unlock();
    for (;;) {
    }
}

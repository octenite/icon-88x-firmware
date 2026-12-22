# Third-party inventory

Every outside component the rebuilt firmware or its build uses, with its
licence and how it enters the image. Checked 2026-12-15 against the pinned
commits. Update this file whenever a pin or a used file changes.

| Component | Pin | Licence | Used for | In the image? |
|---|---|---|---|---|
| ArteryTek `AT32F403A_407_Firmware_Library` | submodule `third_party/at32f403a_407`, `ff2e35b` (v2.2.3, 2026-12-08) | Peripheral drivers: BSD-3-Clause (`LICENSE.md`). CMSIS core and CMSIS device files: Apache-2.0 (`OSS_MANIFEST.md`, SPDX header of `core_cm4.h`). The submodule also has FreeRTOS (MIT), FatFS, LwIP (BSD-3-Clause) and MCUboot (Apache-2.0), none of them used | Device header, CMSIS core, `system_at32f403a_407.c` (SystemInit), the CRM and timer drivers. `at32f403a_407_flash.c` only in the guard probes (keyboard images link no flash driver, SAFETY 19b) | Yes: SystemInit and the referenced CRM/timer functions |
| TinyUSB | submodule `third_party/tinyusb`, `b33303a` (master, 2026-12-13; `0.21.0-1421`) | MIT (`LICENSE`) | USB device stack: `tusb.c`, `tusb_fifo.c`, `usbd.c`, `midi_device.c`, the `stm32_fsdev` driver. Its own nested submodules are not fetched | Yes, since M1a |
| Arm GNU Toolchain | 15.2.Rel1 (`arm-15.86`), enforced by `cmake/arm-none-eabi.cmake` | GCC: GPL-3.0 with the GCC Runtime Library Exception for libgcc; newlib-nano: BSD-style licences | Compiler, linker | M1a image links four newlib-nano members (`memcmp`, `memcpy` stub, `memset`, `strlen`) and nothing from libgcc. Check the map at each release |
| CMake, Ninja, Python 3 | CMake ≥ 3.25, Python ≥ 3.10 | BSD-3-Clause, Apache-2.0, PSF | Build and tools only | No |
| Host compiler (GCC/MinGW) | any C11 compiler | GPL-3.0 (tool) | Host tests only | No |

Not used, by decision: Unity (ThrowTheSwitch). Host tests use
`tests/host/check.h` instead, so no test framework licence is involved.

The vendor bootloader and the stock 1.06 image are not part of this tree.
`core/tables/stock_*.c` holds data tables taken from stock 1.06.

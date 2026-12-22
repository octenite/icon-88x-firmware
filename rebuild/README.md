# Rebuilt Artist 88X firmware

Source of the replacement application firmware for the iCON Artist 88X.
It holds no vendor binaries or backups. It reproduces stock 1.06's behaviour,
worked out by analysing that firmware; `core/tables/stock_*.c` holds data
tables taken from it.

## Layout

| Path | Content |
|---|---|
| `app/` | Main loop, start-up order |
| `core/` | Pure C logic, no hardware headers; unit-tested on the PC |
| `drivers/` | Keybed, panel, analog, CH423S, DIN, USB MIDI, settings store |
| `board/` | Start-up code, clocks, linker scripts, chip configuration |
| `boot/` | Our chained loader at `0x08006000` (`../research/BOOTLOADER-PLAN.md`): self-check, slot check, L1 install, upload protocol v2, the pinned flash driver |
| `tests/host/` | Unit tests for `core/` (assertions in `check.h`) |
| `tests/probes/` | Images that must fail the build guards |
| `tools/` | Pack step, symbol check, reproducibility check |
| `third_party/` | Pinned submodules (see `THIRD_PARTY.md`) |

## Building

Needs Arm GNU Toolchain **15.2.Rel1** exactly, CMake ≥ 3.25, Ninja and
Python ≥ 3.10. Fetch the submodules without recursion:

```
git submodule update --init rebuild/third_party/at32f403a_407 rebuild/third_party/tinyusb
```

On Windows, clone into a short path or set `git config core.longpaths true`
first: the Artery library has some documentation paths over 260
characters.

Then, from `rebuild/`:

```
cmake --preset device && cmake --build --preset device && ctest --preset device
cmake --preset host   && cmake --build --preset host   && ctest --preset host
python -I tools/repro_check.py
```

The device build writes `build/device/rebuild_artist_88x_dev.bin` (and its
`.sha256`). Set `ARM_GCC_DIR` if the compiler is not on `PATH`.

It also builds the loader (`loader.bin`), the same application linked for
slot A behind it (`firmware_slot.bin`, at `0x0800B000`, no flash write), a
copy with header build byte 1 for live update tests (`firmware_slot_b1.bin`,
same code), and the combined image for the vendor bootloader's upload path
(`rebuild_artist_88x_boot.bin`). None of these goes to a unit without the
gates in `../research/BOOTLOADER-PLAN.md` section 18 and the user's go.

## Guards (plan 3.1)

- The linker region is 128 KiB at `0x08006000`; an oversize image fails to
  link.
- `tools/check_symbols.py` fails the build if any flash function that can
  touch protection, user system data or more than one sector is linked.
- `tools/pack.py` checks the ELF segments, the vector table, the size, the
  512-byte padding and iMap's file-name pattern before writing the image.
- `ctest --preset device` proves each guard fails on a probe built to trip
  it.

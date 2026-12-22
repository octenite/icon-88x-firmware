# iCON Artist 88X firmware and flash tool

Replacement firmware for the iCON Artist 88X MIDI keyboard (AT32F403A), a
unified bootloader, and `a88`, a Windows tool that updates, backs up and
restores the keyboard.

**Installing firmware can make a keyboard unusable.** Read
[the user guide](tools/a88/USER-GUIDE.md) first, and make a backup before
any write over the J6 debug header.

## Contents

| Path | Content |
|---|---|
| `rebuild/` | Firmware, bootloader, host tests and build checks ([README](rebuild/README.md)) |
| `tools/a88/` | The flash tool's engine and command line |
| `tools/a88gui/` | Its window |
| `tools/usbflash/` | The USB update protocol |
| `tools/swd/` | OpenOCD scripts for the J6 debug header |

## Not included

Development continues in a private repository, and this one is exported from
it. Comments that name `research/...`, `firmware/...`, `tools/oracle/...`,
plan sections, or `FUN_...` addresses refer to material that stays there.
In particular, this repository does not have:

- iCON's stock firmware or bootloader, or any keyboard's backup;
- the flash tool's tests and the emulator, which need those files;
- OpenOCD and the ESP32 probe firmware (see below).

## Building

See [rebuild/README.md](rebuild/README.md).

## Releases

Every push to `main` builds and tests the firmware
([workflow](.github/workflows/release.yml)). If the firmware image differs
from the last release, it is published under
[Releases](../../releases) with the next number, `1.0.7.<n>`; a push that
does not change the image makes no release.

- **Pre-release:** built and tested automatically, not tried on a keyboard.
- **Release:** the image pinned in `tools/a88/pins.json`, which was checked
  on a keyboard.

The image is for keyboards that already run this project's unified
bootloader. The keyboard itself always reports 1.07; `a88 loader info` shows
the full number.

## Running the tool from source

Windows, Python 3.10 or later:

```
python tools/a88/a88.py --help
```

- **USB actions** need nothing else. `flash_guard` checks an image before it
  is sent; stock 1.06 is accepted only by its exact hash.
- **J6 actions** need an ESP32 running
  [wireless-esp8266-dap](https://github.com/windowsair/wireless-esp8266-dap)
  v0.5.0 (unpacked to `debug-probe/firmware_esp32/`) and
  [openocd-elaphurelink](https://github.com/windowsair/openocd-elaphurelink)
  (unpacked to `debug-probe/openocd-elaphurelink/`). `esptool` is needed to
  flash the ESP32.
- Every one of those files is checked against `tools/a88/pins.json` and
  refused if it differs.
- **The J6 `install` action does not work from this repository alone.** It
  accepts only one reviewed bootloader build, which is not included here.

## Licence

No licence has been chosen yet, so no permission to use, copy or
redistribute this code is given. Third-party parts keep their own licences:
[rebuild/THIRD_PARTY.md](rebuild/THIRD_PARTY.md) and `tools/a88/licenses/`.

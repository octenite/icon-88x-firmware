"""Fail the build if the final image can touch flash in a forbidden way.

Always: no function from Artery's at32f403a_407_flash.h (library v2.2.3, the
pinned submodule) that can set or remove access protection, change
erase/program protection, rewrite user system data, enable the security
library, or erase more than one sector. Any of them could destroy or lock
the vendor bootloader (SAFETY-RULES rules 3, 7 and 20).

Always: no symbol, of any kind, at an address inside the vendor bootloader
(0x08000000-0x08005FFF). A symbol there (linker script, --defsym) would let a
direct branch reach the bootloader's own unlock and erase routines with no
constant in the image.

With --bin, the raw image goes through flash_guard.py (the same scan the
flashing tools run before a write; its docstring has the rules and limits):
  - always: no 32-bit constant pointing into the vendor bootloader;
  - with --no-flash-write: no flash or security-library unlock key, no
    flash-controller register address (0x40022000-0x400223FF) and no
    update-flag-page address, anywhere;
  - with --flag-writer: the same, except inside the flag-writer window
    0x08006200-0x080062FF, whose bytes must be blank or a pinned, reviewed
    version (SAFETY 19b as relaxed by the user on 2026-12-16).
  Constants are found as literal words and as movw/movt pairs.

With --no-flash-write or --flag-writer: no symbol of Artery's flash driver at
all (every name starting "flash_").

With --flag-writer: no symbol other than update_flag_write_and_reset inside
the window; with --require-flag-writer it must be there, at 0x08006200.

The symbol check runs on the final, garbage-collected ELF, so a function that
is compiled but never referenced does not trip it. Name-based: it would go
blind under LTO, which this build does not use.

With --require-settings-writer (ub_app; DEBOUNCE-DESIGN DB5): the settings
writer and reader (drivers/settings_store.c) must be linked inside the
settings-writer window 0x08006300-0x080064FF, with no other symbol there, and
flash_guard must find that window pinned.

With --require-stock-settings-writer (ub_app; M6-PLAN D-M6-1): the
stock-settings writer and page reader (drivers/stock_settings_store.c) must
be linked inside the window 0x08006500-0x080067FF, with no other symbol
there, and flash_guard must find that window pinned (then it also refuses
stock's settings pages anywhere outside the window).

With --require-usb: the functions in REQUIRED_USB must be linked; their
absence means TinyUSB's event dispatch was compiled out (see below).

usage: check_symbols.py --nm arm-none-eabi-nm --elf app.elf [--no-flash-write | --flag-writer
       [--require-flag-writer]] [--bin app.raw.bin] [--require-usb]
"""
import argparse
import os
import subprocess
import sys

# Run with python -I, which leaves this directory off sys.path.
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import flash_guard  # noqa: E402

FORBIDDEN = {
    "flash_fap_enable",               # set/remove FAP; removal mass-erases (rule 3)
    "flash_user_system_data_erase",   # erases user system data (rule 20)
    "flash_user_system_data_program",
    "flash_epp_set",                  # erase/program protection lives in user system data
    "flash_ssb_set",                  # system setting byte, also user system data
    "flash_slib_enable",              # security library: locks code regions
    "flash_slib_disable",             # disabling it erases the protected range
    "flash_internal_all_erase",       # mass erase, bootloader included (rule 7)
    "flash_bank1_erase",
    "flash_bank2_erase",
    "flash_spim_all_erase",
}

# With --require-usb: functions that only stay linked while TinyUSB's event
# dispatch (usbd_process_event, inlined into tud_task_ext) is compiled in.
# On 2026-12-16 the M1b image eb6924c3 was built without -fno-strict-aliasing,
# which TinyUSB requires: GCC at -Os assumed the queued event's type was
# never written, deleted every case of the dispatch, and --gc-sections then
# dropped all of these. The image could never enumerate (M1-LOG, step 4).
REQUIRED_USB = {
    "dcd_set_address",                  # SET_ADDRESS
    "tud_control_xfer",                 # every control data stage
    "tud_descriptor_device_cb",         # GET_DESCRIPTOR (device)
    "tud_descriptor_configuration_cb",  # GET_DESCRIPTOR (configuration)
    "tud_descriptor_string_cb",         # GET_DESCRIPTOR (string)
}


WRITER = "update_flag_write_and_reset"
SETTINGS_FUNCS = {"settings_store_write", "settings_store_read"}
STOCK_FUNCS = {"stock_settings_write", "stock_settings_page"}


def symbols(nm, elf):
    out = subprocess.run([nm, "--defined-only", elf], check=True,
                         capture_output=True, text=True).stdout
    for line in out.splitlines():
        parts = line.split()
        if len(parts) >= 3:
            yield parts[2], int(parts[0], 16)


DRIVER_FUNCS = {"bflash_arm", "bflash_disarm", "bflash_erase", "bflash_program"}


def check_loader(a, table):
    """--loader (research/BOOTLOADER-PLAN.md gate G5, layer 2, and G1):
    no Artery flash driver; inside the driver window only the driver's four
    functions; the flag writer at 0x08006200 and nothing else in its window;
    no floating-point instruction anywhere (the loader must leave CONTROL.FPCA
    and the FPU registers as the vendor bootloader left them)."""
    bad = 0
    names = {n for n, _ in table}
    for n in sorted(n for n in names if n.startswith("flash_") or n in FORBIDDEN):
        print(f"check_symbols.py: FORBIDDEN SYMBOL linked: {n}", file=sys.stderr)
        bad += 1
    dlo, dhi = flash_guard.DRIVER_WINDOW
    wlo, whi = flash_guard.WINDOW
    for n, v in sorted(table, key=lambda t: t[1]):
        if n.startswith("$"):
            continue
        if dlo <= v < dhi and n not in DRIVER_FUNCS:
            print(f"check_symbols.py: FORBIDDEN SYMBOL in the flash-driver window: {n} = {v:#010x}", file=sys.stderr)
            bad += 1
        if wlo <= v < whi and n != WRITER:
            print(f"check_symbols.py: FORBIDDEN SYMBOL in the flag-writer window: {n} = {v:#010x}", file=sys.stderr)
            bad += 1
    at = dict(table)
    if at.get(WRITER) != wlo:
        print(f"check_symbols.py: MISSING FLAG WRITER at {wlo:#010x}", file=sys.stderr)
        bad += 1
    for f in sorted(DRIVER_FUNCS):
        if not (f in at and dlo <= at[f] < dhi):
            print(f"check_symbols.py: DRIVER FUNCTION {f} not in the driver window", file=sys.stderr)
            bad += 1
    if not a.objdump:
        print("check_symbols.py: --loader needs --objdump for the floating-point check", file=sys.stderr)
        return bad + 1
    dis = subprocess.run([a.objdump, "-d", a.elf], check=True, capture_output=True, text=True).stdout
    fp = [ln.strip() for ln in dis.splitlines() if ln.count("\t") >= 2 and ln.split("\t")[2].startswith("v")]
    for ln in fp[:5]:
        print(f"check_symbols.py: FLOATING-POINT INSTRUCTION in the loader: {ln}", file=sys.stderr)
    bad += len(fp)
    return bad


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--loader", action="store_true")
    ap.add_argument("--objdump")
    ap.add_argument("--nm", required=True)
    ap.add_argument("--elf", required=True)
    ap.add_argument("--no-flash-write", action="store_true")
    ap.add_argument("--flag-writer", action="store_true")
    ap.add_argument("--require-flag-writer", action="store_true")
    ap.add_argument("--require-settings-writer", action="store_true")
    ap.add_argument("--require-stock-settings-writer", action="store_true")
    ap.add_argument("--bin")
    ap.add_argument("--require-usb", action="store_true")
    a = ap.parse_args(argv)
    table = list(symbols(a.nm, a.elf))
    names = {n for n, _ in table}
    found = sorted(names & FORBIDDEN)
    if a.no_flash_write or a.flag_writer:
        found = sorted(set(found) | {n for n in names if n.startswith("flash_")})
    bad = 0
    for name in found:
        print(f"check_symbols.py: FORBIDDEN SYMBOL linked: {name}", file=sys.stderr)
        bad += 1
    if a.flag_writer:
        wlo, whi = flash_guard.WINDOW
        inside = sorted((v, n) for n, v in table if wlo <= v < whi and not n.startswith("$"))
        for v, n in inside:
            if n != WRITER:
                print(f"check_symbols.py: FORBIDDEN SYMBOL in the flag-writer window: {n} = {v:#010x}",
                      file=sys.stderr)
                bad += 1
        at = dict((n, v) for n, v in table).get(WRITER)
        if a.require_flag_writer and at != wlo:
            print(f"check_symbols.py: MISSING FLAG WRITER: {WRITER} is "
                  f"{'not linked' if at is None else f'at {at:#010x}'}, expected {wlo:#010x}", file=sys.stderr)
            bad += 1
    if a.require_settings_writer:
        slo, shi = flash_guard.SETTINGS_WINDOW
        at = dict(table)
        for f in sorted(SETTINGS_FUNCS):
            if not (f in at and slo <= at[f] < shi):
                print(f"check_symbols.py: MISSING SETTINGS WRITER: {f} is "
                      f"{'not linked' if f not in at else f'at {at[f]:#010x}'}, expected in "
                      f"{slo:#010x}-{shi - 1:#010x}", file=sys.stderr)
                bad += 1
        for n, v in sorted(table, key=lambda t: t[1]):
            if slo <= v < shi and not n.startswith("$") and n not in SETTINGS_FUNCS:
                print(f"check_symbols.py: FORBIDDEN SYMBOL in the settings-writer window: {n} = {v:#010x}",
                      file=sys.stderr)
                bad += 1
        if a.bin and flash_guard.settings_window_state(open(a.bin, "rb").read())[0] != "pinned":
            sha = flash_guard.settings_window_state(open(a.bin, "rb").read())[1]
            print(f"check_symbols.py: SETTINGS WRITER window {slo:#010x}-{shi - 1:#010x} does not match the "
                  f"reviewed bytes (sha256 {sha}); review settings_store_write/settings_store_read and pin it "
                  f"in flash_guard.py", file=sys.stderr)
            bad += 1
    if a.require_stock_settings_writer:
        klo, khi = flash_guard.STOCK_WINDOW
        at = dict(table)
        for f in sorted(STOCK_FUNCS):
            if not (f in at and klo <= at[f] < khi):
                print(f"check_symbols.py: MISSING STOCK SETTINGS WRITER: {f} is "
                      f"{'not linked' if f not in at else f'at {at[f]:#010x}'}, expected in "
                      f"{klo:#010x}-{khi - 1:#010x}", file=sys.stderr)
                bad += 1
        for n, v in sorted(table, key=lambda t: t[1]):
            if klo <= v < khi and not n.startswith("$") and n not in STOCK_FUNCS:
                print(f"check_symbols.py: FORBIDDEN SYMBOL in the stock-settings-writer window: {n} = {v:#010x}",
                      file=sys.stderr)
                bad += 1
        if a.bin:
            # Every flash address the window holds is its own or a page's: no
            # table it reads from outside the pinned bytes (the first build had
            # the pages in a .rodata switch table, unpinned).
            data = open(a.bin, "rb").read()
            for off in range(klo - flash_guard.APP_BASE, min(khi - flash_guard.APP_BASE, len(data) - 3), 4):
                v = int.from_bytes(data[off:off + 4], "little")
                if 0x08000000 <= v < 0x08040000 and not klo <= v < khi \
                        and not any(lo <= v < hi for lo, hi in flash_guard.STOCK_PAGES):
                    print(f"check_symbols.py: STOCK SETTINGS WRITER window refers outside itself: {v:#010x} at "
                          f"{flash_guard.APP_BASE + off:#010x}", file=sys.stderr)
                    bad += 1
        if a.bin and flash_guard.stock_window_state(open(a.bin, "rb").read())[0] != "pinned":
            sha = flash_guard.stock_window_state(open(a.bin, "rb").read())[1]
            print(f"check_symbols.py: STOCK SETTINGS WRITER window {klo:#010x}-{khi - 1:#010x} does not match the "
                  f"reviewed bytes (sha256 {sha}); review stock_settings_write/stock_settings_page and pin it "
                  f"in flash_guard.py", file=sys.stderr)
            bad += 1
    if a.require_usb:
        for name in sorted(REQUIRED_USB - names):
            print(f"check_symbols.py: MISSING SYMBOL (USB event dispatch compiled out?): {name}",
                  file=sys.stderr)
            bad += 1
    lo, hi = flash_guard.BOOTLOADER
    for name, value in sorted(table, key=lambda t: t[1]):
        if lo <= value < hi:
            print(f"check_symbols.py: FORBIDDEN SYMBOL address: {name} = {value:#010x} "
                  f"(inside the vendor bootloader)", file=sys.stderr)
            bad += 1
    if a.loader:
        bad += check_loader(a, table)
    if a.bin:
        data = open(a.bin, "rb").read()
        if a.loader:
            lines = flash_guard.scan_loader(data)
        else:
            gmode = "flag-writer" if a.flag_writer else ("no-flash-write" if a.no_flash_write else "allow-flash-write")
            lines = flash_guard.scan(data, gmode)
        for line in lines:
            print(f"check_symbols.py: {line}", file=sys.stderr)
            bad += 1
    if bad:
        return 1
    if a.loader:
        print(f"check_symbols.py: {a.elf}: loader: no Artery flash driver; only bflash_* in the driver window "
              f"and the writer at {flash_guard.WINDOW[0]:#010x}; flash_guard loader mode (both windows pinned); "
              f"no floating-point instruction; USB dispatch present")
        return 0
    if a.flag_writer:
        state = flash_guard.window_state(open(a.bin, "rb").read())[0] if a.bin else "not scanned"
        mode = ("no flash driver; unlock keys, flash-controller and flag-page addresses only in the "
                f"flag-writer window ({state}); no bootloader references")
        if a.require_settings_writer:
            mode += ("; settings writer and reader alone in the pinned window "
                     f"{flash_guard.SETTINGS_WINDOW[0]:#010x}-{flash_guard.SETTINGS_WINDOW[1] - 1:#010x}")
        if a.require_stock_settings_writer:
            mode += ("; stock-settings writer and page reader alone in the pinned window "
                     f"{flash_guard.STOCK_WINDOW[0]:#010x}-{flash_guard.STOCK_WINDOW[1] - 1:#010x}, "
                     "stock's settings pages named nowhere else")
    elif a.no_flash_write:
        mode = "no flash driver, no unlock keys, no flash-controller or bootloader references"
    else:
        mode = f"none of {len(FORBIDDEN)} forbidden, no bootloader references"
    if a.require_usb:
        mode += f", USB dispatch present ({len(REQUIRED_USB)} required symbols)"
    print(f"check_symbols.py: {a.elf}: {mode}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

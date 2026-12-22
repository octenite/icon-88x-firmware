"""Scan an application image for anything that could reach the flash
controller or the vendor bootloader (SAFETY-RULES 19b and 20).

Used in three places, on the same rules:
  - the build: check_symbols.py runs it on every image after linking, before
    pack.py, so a refused image never gets an installable file;
  - before a flash: tools/appflash.py prep image (J6) and the USB uploader
    (tools/usbflash) run check_image() on the exact file that will be sent,
    so a .bin that did not come out of this build is checked too.
Stock 1.06 is never scanned: it saves settings, so it holds the keys by
design. The uploader accepts stock only by exact SHA-256.

Why the rules are enough for our images (not for arbitrary code):
  - After reset the flash controller is locked. Erase, program and user
    system data writes all need FLASH_UNLOCK_KEY1/2 written to an unlock
    register first, and the security library needs SLIB_UNLOCK_KEY. The
    vendor bootloader starts the application only from its normal boot path,
    which never touches the controller (emulated, tools/oracle/handoff.py);
    after an update it resets through AIRCR first.
  - So an image whose only unlock code is the reviewed flag writer, and that
    cannot reach the bootloader's own unlock and erase routines (below
    0x08006000), can change nothing in flash but the update flag; one that
    also holds the reviewed settings writer (ub_app, from 2026-12-20) can
    change the update flag and sector 121 (0x0803C800-0x0803CFFF) only; and
    with the reviewed stock-settings writer (ub_app, from 2026-12-21, M6)
    also stock's four settings pages, sectors 122, 123, 124 and 126.

Modes:
  "no-flash-write"  (images before the enter-update decision, e.g. M2
                    c0df1ab9): no unlock key, no flash-controller address, no
                    flag-page address anywhere.
  "flag-writer"     (from 2026-12-16, SAFETY 19b as relaxed by the user):
                    the same rules everywhere EXCEPT inside the flag-writer
                    window 0x08006200-0x080062FF (drivers/update_flag.c, placed
                    there by the linker script). The window must be either
                    blank (all 0xFF or all 0x00: no writer linked) or
                    byte-identical to a reviewed version pinned in
                    FLAG_WRITER_SHA256.
                    From 2026-12-20 (the user's DEBOUNCE-DESIGN DB5): also
                    the settings-writer window 0x08006300-0x080064FF
                    (drivers/settings_store.c), exempt ONLY when its bytes
                    equal a reviewed version pinned in SETTINGS_WRITER_SHA256.
                    Inside a pinned settings window the two flash keys,
                    flash-controller registers and the settings sector
                    0x0803C800-0x0803CFFF may appear; nowhere else may the
                    settings sector. An image without the writer has ordinary
                    code (or 0xFF) there, which is scanned like the rest.
                    From 2026-12-21 (the user's M6-PLAN D-M6-1): also the
                    stock-settings window 0x08006500-0x080067FF
                    (drivers/stock_settings_store.c, ub_app only), exempt
                    ONLY when its bytes equal a reviewed version pinned in
                    STOCK_WRITER_SHA256. Inside it the two flash keys,
                    flash-controller registers and stock's settings pages
                    (0x0803D000-0x0803E7FF, 0x0803F000-0x0803F7FF; not the
                    flag page between them) may appear. In an image whose
                    stock window is pinned, those pages may appear nowhere
                    else (the window's reader is the only way to name them).
                    In an image without a pinned stock window the pages are
                    NOT a finding: such images read them (app/stock_pages_ro.c)
                    and hold no unlock key outside the flag window, so they
                    cannot write them. A changed window is "other": ordinary
                    code, scanned like the rest, so its keys are refused.
  In both: no 32-bit constant pointing into the vendor bootloader,
  0x08000000-0x08005FFF, anywhere.

"Constant" means either a 32-bit word in the file (keys at any byte offset;
addresses on 4-byte-aligned offsets, where literal pools and pointer tables
live; unaligned windows over Thumb code often look like 0x0800xxxx: 8 false
hits in image c0df1ab9) or a value built by a Thumb-2 movw/movt pair on the
same register (pairs matched within MOVT_WINDOW bytes after the movw).

Limits: it finds constants, not values computed by arithmetic or loaded at
run time, and the compiler does compute constants: the flag writer's own
code derives key 2 as key 1 + 0x88888888 (add.w). Code that unlocks flash
still has to hold at least one key or base value as a literal or movw/movt,
which this scan sees, but a sufficiently indirect construction would not be
seen. So this is a strong check against accidents and ordinary compiler
output, not a proof. The emulator gates are the second line: the ordinary
ones map no flash controller at all (any access stops the run), and
tools/oracle/update_gate.py checks what the flag writer actually does.

Re-pinning the flag writer (only after reviewing its disassembly:
arm-none-eabi-objdump -d --disassemble=update_flag_write_and_reset
firmware.elf): add the SHA-256 the build prints to FLAG_WRITER_SHA256, with
the date and the reviewer, in the same commit as the code change.

  "loader"          the chained loader (research/BOOTLOADER-PLAN.md, gate G5):
                    see scan_loader() below.

  "unified"         the unified bootloader at 0x08000000: see scan_unified().

usage: flash_guard.py <image.bin> [--mode no-flash-write|flag-writer|loader|unified|any]
       (default "any": passes if no-flash-write or flag-writer passes, as the
       uploader does; a loader must be checked with --mode loader)
"""
import hashlib
import struct
import sys

APP_BASE = 0x08006000
BOOTLOADER = (0x08000000, 0x08006000)        # [start, end)
FLASH_CTRL = (0x40022000, 0x40022400)        # [start, end), FLASH_REG_BASE
FLAG_PAGE = (0x0803E800, 0x0803F000)         # [start, end), the update flag's page
WINDOW = (0x08006200, 0x08006300)            # [start, end), .flag_writer
SETTINGS_WINDOW = (0x08006300, 0x08006500)   # [start, end), .settings_writer
SETTINGS_SECTOR = (0x0803C800, 0x0803D000)   # [start, end), the rebuild's settings sector
STOCK_WINDOW = (0x08006500, 0x08006800)      # [start, end), .stock_settings_writer (ub_app, M6)
# Stock's settings pages: the curve (sector 122), the mode tables (123, 124)
# and the record (126); not the flag page (125) between them.
STOCK_PAGES = ((0x0803D000, 0x0803E800), (0x0803F000, 0x0803F800))
KEYS = {
    0x45670123: "flash unlock key 1",
    0xCDEF89AB: "flash unlock key 2",
    0xA35F6D24: "security-library unlock key",
}
MOVT_WINDOW = 32

# Reviewed flag-writer windows (256 bytes at 0x08006200), by SHA-256.
FLAG_WRITER_SHA256 = {
    # 2026-12-16, first version (GCC 15.2.Rel1 -Os), reviewed from objdump
    # (M2-LOG "Enter-update"): cpsid i; KEY1, KEY2 (= KEY1 + 0x88888888) to
    # 0x40022004; skip to the reset if OPLK stays set; bounded busy waits;
    # STS = 0x34; SECERS, ADDR = 0x0803E800, ERSTR; clear SECERS; only if the
    # flag reads 0xFFFF: FPRGM, the single flash store strh #2 -> 0x0803E800,
    # clear FPRGM; OPLK; ~2 ms loop; AIRCR = 0x05FA0004; no calls out of the
    # window; literal pool ends at 0x080062CC, the rest 0xFF.
    "2b528a04199fa45b6303bb9d4e6387ee015d4ed8dbe5137c6dde7328c2913c7d",
}

# Reviewed settings-writer windows (512 bytes at 0x08006300), by SHA-256.
# Re-pin only after reviewing the disassembly of settings_store_write and
# settings_store_read (arm-none-eabi-objdump -d -j .settings_writer ub_app.elf).
SETTINGS_WRITER_SHA256 = {
    # 2026-12-20, first version (GCC 15.2.Rel1 -Os), reviewed from objdump
    # (research/DEBOUNCE-DESIGN.md, build log): settings_store_write at
    # 0x08006300: PRIMASK saved, cpsid i; KEY1, KEY2 (= KEY1 + 0x88888888)
    # to 0x40022004; if OPLK stays set: PRIMASK restored, return -1. Scan for
    # the first slot k < 512 whose two halfwords read 0xFFFF; if none: bounded
    # wait, STS = 0x34, SECERS, ADDR = 0x0803C800, ERSTR, bounded wait, clear
    # SECERS, k = 0. Then bounded wait, STS = 0x34, FPRGM, strh record ->
    # 0x0803C800 + 4k, bounded wait, strh ~record -> +2, bounded wait, clear
    # FPRGM, both read back; on a mismatch and no erase yet: erase as above
    # and retry in slot 0 once. OPLK set and PRIMASK restored on every path
    # after the unlock; returns 0 or -1. Only UNLOCK, STS, CTRL, ADDR of
    # 0x40022000; the only flash stores are the two strh inside the sector.
    # settings_store_read at 0x08006424: loads only, over 0x0803C800 to
    # 0x0803CFFF, stops at the first blank slot. No call leaves the window;
    # literal pools end at 0x08006467, the rest 0xFF.
    "6259e11d1048b3da87779d2553a880981b6a80c660be6b2e8d4240e76645d0c1",
}
# The findings a pinned settings window may hold (and nothing else).
SETTINGS_WINDOW_MAY_HOLD = {"flash unlock key 1", "flash unlock key 2", "flash controller register",
                            "rebuild settings sector"}

# Reviewed stock-settings-writer windows (0x300 bytes at 0x08006500), by
# SHA-256. Re-pin only after reviewing the disassembly of
# stock_settings_write and stock_settings_page
# (arm-none-eabi-objdump -d -j .stock_settings_writer ub_app.elf).
STOCK_WRITER_SHA256 = {
    # 2026-12-21, first version (GCC 15.2.Rel1 -Os, with -fno-tree-switch-
    # conversion -fno-jump-tables -fno-if-conversion), reviewed from objdump
    # (M6): stock_settings_write at 0x08006500: the page number compared
    # first, any other than 0-3 returns -2 before anything is touched; page
    # 0 -> 0x0803D000, 0x80 halfwords; 1 -> 0x0803D800, 0x190; 2 ->
    # 0x0803E000, 0x154; 3 -> 0x0803F000, 0x12 with halfword 0x10 (the
    # marker) programmed last. PRIMASK saved, cpsid i; KEY1, KEY2 (= KEY1 +
    # 0x88888888) to 0x40022004; if OPLK stays set: PRIMASK restored, return
    # -1. Up to two passes: bounded wait, STS = 0x34, SECERS, ADDR = the
    # page's base, ERSTR, bounded wait, clear SECERS; then per halfword
    # bounded wait, STS = 0x34, FPRGM, the only flash store strh at base +
    # 2k (k < n), bounded wait, clear FPRGM; every halfword read back; a
    # second pass only on a mismatch. OPLK set and PRIMASK restored on every
    # path after the unlock; returns 0 or -1. Only UNLOCK, STS, CTRL, ADDR
    # of 0x40022000. stock_settings_page at 0x08006668: the four base
    # addresses, else 0. No call leaves the window, no reference outside it
    # but the four pages and the controller; literal pools end at
    # 0x08006697, the rest 0xFF.
    "6241bf1e383626d475b7ae6991dbce174efb953094a252919f8e63cabc36f1f6",
}
STOCK_WINDOW_MAY_HOLD = {"flash unlock key 1", "flash unlock key 2", "flash controller register",
                         "stock settings page"}


def _words_any_offset(data):
    for off in range(len(data) - 3):
        yield off, struct.unpack_from("<I", data, off)[0]


def _movw_movt_pairs(data):
    """(offset of movw, register, 32-bit value) for each movw followed
    within MOVT_WINDOW bytes by a movt to the same register. Decoded at every
    halfword offset, so data that happens to decode is included (harmless:
    it can only add findings)."""
    movw = []
    movt = []
    for off in range(0, len(data) - 3, 2):
        hw1, hw2 = struct.unpack_from("<HH", data, off)
        if hw2 & 0x8000:
            continue
        kind = hw1 & 0xFBF0
        if kind not in (0xF240, 0xF2C0):
            continue
        imm16 = ((hw1 & 0xF) << 12) | (((hw1 >> 10) & 1) << 11) | (((hw2 >> 12) & 7) << 8) | (hw2 & 0xFF)
        rd = (hw2 >> 8) & 0xF
        (movw if kind == 0xF240 else movt).append((off, rd, imm16))
    for woff, wrd, lo in movw:
        for toff, trd, hi in movt:
            if trd == wrd and woff < toff <= woff + MOVT_WINDOW:
                yield woff, wrd, (hi << 16) | lo


def _classify(value, flash_rules, stock_rules=False):
    if BOOTLOADER[0] <= value < BOOTLOADER[1]:
        return "points into the vendor bootloader", True
    if flash_rules:
        if value in KEYS:
            return KEYS[value], False
        if FLASH_CTRL[0] <= value < FLASH_CTRL[1]:
            return "flash controller register", False
        if FLAG_PAGE[0] <= value < FLAG_PAGE[1]:
            return "update flag page", False
        if SETTINGS_SECTOR[0] <= value < SETTINGS_SECTOR[1]:
            return "rebuild settings sector", False
        if stock_rules and any(lo <= value < hi for lo, hi in STOCK_PAGES):
            return "stock settings page", False
    return None, False


def window_state(data):
    """("absent" | "blank" | "pinned" | "unknown", sha256 of the window)."""
    lo, hi = WINDOW[0] - APP_BASE, WINDOW[1] - APP_BASE
    if len(data) < hi:
        return "absent", None
    w = data[lo:hi]
    sha = hashlib.sha256(w).hexdigest()
    # No writer linked: the empty section is all 0xFF, or all 0x00 when the
    # linker leaves it without contents and objcopy fills the gap with zeros.
    if w in (b"\xff" * len(w), b"\x00" * len(w)):
        return "blank", sha
    return ("pinned" if sha in FLAG_WRITER_SHA256 else "unknown"), sha


def settings_window_state(data):
    """("absent" | "blank" | "pinned" | "other", sha256 of the window).
    "other" is not an error by itself: images without the writer hold
    ordinary code there (the vendor layout's .text starts at 0x08006300)."""
    lo, hi = SETTINGS_WINDOW[0] - APP_BASE, SETTINGS_WINDOW[1] - APP_BASE
    if len(data) < hi:
        return "absent", None
    w = data[lo:hi]
    sha = hashlib.sha256(w).hexdigest()
    if w in (b"\xff" * len(w), b"\x00" * len(w)):
        return "blank", sha
    return ("pinned" if sha in SETTINGS_WRITER_SHA256 else "other"), sha


def stock_window_state(data):
    """("absent" | "blank" | "pinned" | "other", sha256 of the window), as
    settings_window_state for the stock-settings window (M6)."""
    lo, hi = STOCK_WINDOW[0] - APP_BASE, STOCK_WINDOW[1] - APP_BASE
    if len(data) < hi:
        return "absent", None
    w = data[lo:hi]
    sha = hashlib.sha256(w).hexdigest()
    if w in (b"\xff" * len(w), b"\x00" * len(w)):
        return "blank", sha
    return ("pinned" if sha in STOCK_WRITER_SHA256 else "other"), sha


def _tbb_tail(data, off):
    """True if the aligned word at off begins with the second halfword of a
    TBB/TBH instruction (e8df f00m / f01m), so it is that instruction's end
    and the start of its branch table, not a literal. Found 2026-12-21 (M6):
    usb_string_descriptor's `tbb [pc, r6]` followed by the offsets 03 08 reads
    as the word 0x0803f006, inside the record's page. Applied to the stock
    settings pages only (a 8 KB range, where offset tables starting 03 08 land
    in the record's page)."""
    if off < 2:
        return False
    hw0 = struct.unpack_from("<H", data, off - 2)[0]
    hw1 = struct.unpack_from("<H", data, off)[0]
    return hw0 == 0xE8DF and hw1 & 0xFFE0 == 0xF000


def scan(data, mode="no-flash-write"):
    """Return a list of finding strings; empty means the image passes."""
    if mode == "allow-flash-write":
        flash_rules, allow_window = False, False
    elif mode == "flag-writer":
        flash_rules, allow_window = True, True
    else:
        flash_rules, allow_window = True, False
    found = []
    seen = set()
    settings_pinned = allow_window and settings_window_state(data)[0] == "pinned"
    stock_pinned = allow_window and stock_window_state(data)[0] == "pinned"

    def exempt(off, why, always, value):
        if always:
            return False
        a = APP_BASE + off
        if allow_window and WINDOW[0] <= a < WINDOW[1]:
            return why not in ("rebuild settings sector", "stock settings page")
        if settings_pinned and SETTINGS_WINDOW[0] <= a < SETTINGS_WINDOW[1]:
            # The debounce reader's loop bound is the end of sector 121,
            # 0x0803D000, which is also the curve page's base (reviewed: a
            # bound, never dereferenced).
            return why in SETTINGS_WINDOW_MAY_HOLD or (why == "stock settings page"
                                                       and value == SETTINGS_SECTOR[1])
        if stock_pinned and STOCK_WINDOW[0] <= a < STOCK_WINDOW[1]:
            return why in STOCK_WINDOW_MAY_HOLD
        return False

    for off, value in _words_any_offset(data):
        why, always = _classify(value, flash_rules, stock_pinned)
        if not why:
            continue
        if off % 4 and value not in KEYS:
            continue
        if exempt(off, why, always, value):
            continue
        if why == "stock settings page" and _tbb_tail(data, off):
            continue
        if (value, "lit") not in seen:
            seen.add((value, "lit"))
            found.append(f"FORBIDDEN CONSTANT in image: {value:#010x} ({why}), "
                         f"first at {APP_BASE + off:#010x}")
    for off, rd, value in _movw_movt_pairs(data):
        why, always = _classify(value, flash_rules, stock_pinned)
        if not why or exempt(off, why, always, value):
            continue
        if (value, "movw") not in seen:
            seen.add((value, "movw"))
            found.append(f"FORBIDDEN CONSTANT built by movw/movt: {value:#010x} ({why}), "
                         f"r{rd} at {APP_BASE + off:#010x}")
    if mode == "flag-writer":
        state, sha = window_state(data)
        if state == "unknown":
            found.append(f"FLAG WRITER window 0x08006200-0x080062FF does not match the reviewed bytes "
                         f"(sha256 {sha}); review update_flag_write_and_reset and pin it in flash_guard.py")
    return found


# --- loader mode (research/BOOTLOADER-PLAN.md gate G5, layer 2; BD3) -------
# The chained loader at 0x08006000 holds two pieces of code that can unlock
# flash: the flag writer (same window and pins as above) and its own flash
# driver (rebuild/boot/flash_drv.c) in the window below. Rules:
#   - everywhere: no constant into the vendor bootloader, none into the user
#     system data (0x1FFFF800-0x1FFFF8FF), no security-library key; no
#     flash-controller register but the five the driver uses (no USD unlock,
#     USD, EPPS, bank-2, SPIM or sLib register anywhere: constraint C1);
#   - flash keys and those five registers only inside the two windows; the
#     flag page only inside the flag-writer window;
#   - both windows present and byte-identical to reviewed, pinned versions.
LOADER_BASE = 0x08006000
LOADER_SIZE = 0x5000
DRIVER_WINDOW = (0x08006300, 0x08006600)     # [start, end), .boot_flash
USD_AREA = (0x1FFFF800, 0x1FFFF900)
DRIVER_REGS = {0x40022000, 0x40022004, 0x4002200C, 0x40022010, 0x40022014}

# Reviewed flash-driver windows (0x300 bytes at 0x08006300), by SHA-256.
DRIVER_SHA256 = {
    # 2026-12-16, first version (GCC 15.2.Rel1 -Os), reviewed from objdump
    # (research/BOOTLOADER-PLAN.md BL3 log): bflash_arm/disarm store the arm
    # word at 0x20000000; bflash_erase: armed check, (addr - 0x0800B000) <
    # 0x2D000 and 2 KB aligned, KEY1/KEY2 (= KEY1 + 0x88888888) to
    # 0x40022004, return if OPLK stays set, bounded wait, STS = 0x34, then
    # armed, range and alignment re-checked on a volatile copy of addr right
    # before SECERS / ADDR / ERSTR, bounded wait, clear SECERS, OPLK on every
    # path after the unlock, PRGMERR/EPPERR checked, sector read back as all
    # ones; bflash_program: armed, (addr | n) & 3 == 0, 0 < n <= 2048, addr in
    # range and addr <= 0x08038000 - n, unlock as above, FPRGM, per word the
    # armed word and (addr + i) range re-checked, one 32-bit store, bounded
    # wait and error check, then FPRGM cleared, OPLK, bytes read back. Only
    # UNLOCK, STS, CTRL, ADDR of 0x40022000 are touched; no call leaves the
    # window; the rest of the window is 0xFF.
    "776316d1610fb9a11989a0f298c6ae5ab586ebd47260c9e3c274b9732e2590f3",
}


def driver_state(data):
    lo, hi = DRIVER_WINDOW[0] - LOADER_BASE, DRIVER_WINDOW[1] - LOADER_BASE
    if len(data) < hi:
        return "absent", None
    sha = hashlib.sha256(data[lo:hi]).hexdigest()
    return ("pinned" if sha in DRIVER_SHA256 else "unknown"), sha


def scan_loader(data):
    """Findings for a loader image (loader.bin, or the first LOADER_SIZE
    bytes of a combined image). Empty means it passes."""
    found = []
    seen = set()

    def where(off):
        a = LOADER_BASE + off
        if WINDOW[0] <= a < WINDOW[1]:
            return "flag"
        if DRIVER_WINDOW[0] <= a < DRIVER_WINDOW[1]:
            return "driver"
        return None

    def judge(value, off):
        w = where(off)
        if BOOTLOADER[0] <= value < BOOTLOADER[1]:
            return "points into the vendor bootloader"
        if USD_AREA[0] <= value < USD_AREA[1]:
            return "user system data"
        if value == 0xA35F6D24:
            return KEYS[value]
        if FLASH_CTRL[0] <= value < FLASH_CTRL[1]:
            if value not in DRIVER_REGS:
                return "flash controller register outside the driver's five (USD/EPP/sLib/bank 2/SPIM)"
            return None if w in ("flag", "driver") else "flash controller register outside the windows"
        if value in KEYS:
            return None if w in ("flag", "driver") else f"{KEYS[value]} outside the windows"
        if FLAG_PAGE[0] <= value < FLAG_PAGE[1]:
            return None if w == "flag" else "update flag page outside the flag-writer window"
        return None

    for off, value in _words_any_offset(data):
        if off % 4 and value not in KEYS:
            continue
        why = judge(value, off)
        if why and (value, "lit") not in seen:
            seen.add((value, "lit"))
            found.append(f"FORBIDDEN CONSTANT in image: {value:#010x} ({why}), first at {LOADER_BASE + off:#010x}")
    for off, rd, value in _movw_movt_pairs(data):
        why = judge(value, off)
        if why and (value, "movw") not in seen:
            seen.add((value, "movw"))
            found.append(f"FORBIDDEN CONSTANT built by movw/movt: {value:#010x} ({why}), "
                         f"r{rd} at {LOADER_BASE + off:#010x}")
    fstate, fsha = window_state(data)
    if fstate != "pinned":
        found.append(f"FLAG WRITER window 0x08006200-0x080062FF is {fstate} (sha256 {fsha}); the loader needs "
                     f"the reviewed writer")
    dstate, dsha = driver_state(data)
    if dstate != "pinned":
        found.append(f"FLASH DRIVER window {DRIVER_WINDOW[0]:#010x}-{DRIVER_WINDOW[1] - 1:#010x} does not match "
                     f"the reviewed bytes (sha256 {dsha}); review boot/flash_drv.c and pin it in flash_guard.py")
    return found


# --- unified mode (research/UNIFIED-BOOTLOADER-DESIGN.md sections 1, 2) ------
# The unified bootloader at 0x08000000. Two pieces of code may unlock flash:
# its own flag writer (boot/ub_flag.c, writes 0x0001 only) and the flash
# driver (boot/flash_drv.c built with BOOT_UNIFIED: slots and journal,
# 0x08006000-0x08037FFF). Rules, as the loader mode plus the hard limits of
# the plan's section 2:
#   - everywhere: no user-system-data address, no security-library key, no
#     flash-controller register but the driver's five (no USD unlock, USD,
#     EPPS, bank-2, SPIM or sLib register);
#   - flash keys and those registers only inside the two windows; the flag
#     page only inside the flag-writer window;
#   - both windows byte-identical to reviewed, pinned versions.
# Constants pointing into 0x08000000-0x08005FFF are the bootloader's own and
# allowed here (it is the bootloader).
UB_BASE = 0x08000000
UB_SIZE = 0x6000
UB_FLAG_WINDOW = (0x08000200, 0x08000300)
UB_DRIVER_WINDOW = (0x08000300, 0x08000600)
UB_FLAG_SHA256 = {
    # 2026-12-17 (GCC 15.2.Rel1 -Os), reviewed from objdump (UB4):
    # ub_flag_set_run: return at once if the flag reads 0x0001; KEY1, KEY2
    # (= KEY1 + 0x88888888) to 0x40022004; if OPLK stays set, skip to the
    # final read; bounded wait; STS = 0x34; SECERS, ADDR = 0x0803E800, ERSTR;
    # bounded wait; clear SECERS; only if the flag reads 0xFFFF: FPRGM, the
    # single flash store strh #1 -> 0x0803E800, bounded wait, clear FPRGM;
    # OPLK on every path after the unlock; returns flag == 1. Only UNLOCK,
    # STS, CTRL, ADDR of 0x40022000; no call leaves the window; rest 0xFF.
    # Same day, re-pinned with ub_flag_read added at 0x080002B0: ldr of
    # 0x0803E800, ldrh, uxth, bx lr (a read, no store), so the flag page's
    # address appears only in this window.
    "d4a73a5e1c4f9ad52abc86a4c78f10f3cc00cb5472561fb09acabb3b5fdc3cd8",
}
UB_DRIVER_SHA256 = {
    # 2026-12-17 (GCC 15.2.Rel1 -Os), reviewed from objdump (UB4): the same
    # code as the loader's pinned driver (776316d1...), with its range now
    # (addr - 0x08006000) < 0x32000, i.e. 0x08006000-0x08037FFF, and
    # program also addr <= 0x08038000 - n; armed word and range re-checked
    # on a volatile copy before SECERS/ADDR/ERSTR and per programmed word;
    # OPLK on every path after the unlock; erase read back as all ones,
    # program read back byte by byte. Only UNLOCK, STS, CTRL, ADDR of
    # 0x40022000; no call leaves the window.
    "851f61e39f1577be758866fbaf756d5e62e3df0ad3a111ab0a46110abca38d25",
}


def scan_unified(data):
    """Findings for the unified bootloader image (ub_boot.bin). Empty means
    it passes."""
    found = []
    seen = set()
    if len(data) > UB_SIZE:
        found.append(f"unified bootloader is {len(data)} bytes, over {UB_SIZE}")

    def where(off):
        a = UB_BASE + off
        if UB_FLAG_WINDOW[0] <= a < UB_FLAG_WINDOW[1]:
            return "flag"
        if UB_DRIVER_WINDOW[0] <= a < UB_DRIVER_WINDOW[1]:
            return "driver"
        return None

    def judge(value, off):
        w = where(off)
        if USD_AREA[0] <= value < USD_AREA[1]:
            return "user system data"
        if value == 0xA35F6D24:
            return KEYS[value]
        if FLASH_CTRL[0] <= value < FLASH_CTRL[1]:
            if value not in DRIVER_REGS:
                return "flash controller register outside the driver's five (USD/EPP/sLib/bank 2/SPIM)"
            return None if w in ("flag", "driver") else "flash controller register outside the windows"
        if value in KEYS:
            return None if w in ("flag", "driver") else f"{KEYS[value]} outside the windows"
        if FLAG_PAGE[0] <= value < FLAG_PAGE[1]:
            return None if w == "flag" else "update flag page outside the flag-writer window"
        return None

    for off, value in _words_any_offset(data):
        if off % 4 and value not in KEYS:
            continue
        why = judge(value, off)
        if why and (value, "lit") not in seen:
            seen.add((value, "lit"))
            found.append(f"FORBIDDEN CONSTANT in image: {value:#010x} ({why}), first at {UB_BASE + off:#010x}")
    for off, rd, value in _movw_movt_pairs(data):
        why = judge(value, off)
        if why and (value, "movw") not in seen:
            seen.add((value, "movw"))
            found.append(f"FORBIDDEN CONSTANT built by movw/movt: {value:#010x} ({why}), "
                         f"r{rd} at {UB_BASE + off:#010x}")
    for name, (lo, hi), pins in (("FLAG WRITER", UB_FLAG_WINDOW, UB_FLAG_SHA256),
                                 ("FLASH DRIVER", UB_DRIVER_WINDOW, UB_DRIVER_SHA256)):
        w = data[lo - UB_BASE:hi - UB_BASE]
        sha = hashlib.sha256(w).hexdigest()
        if len(w) != hi - lo or sha not in pins:
            found.append(f"{name} window {lo:#010x}-{hi - 1:#010x} does not match the reviewed bytes "
                         f"(sha256 {sha}); review it and pin it in flash_guard.py")
    return found


def is_combined(data):
    """True if data starts with our loader (its header kind 2 at 0x1C0):
    a combined image, loader + application, for the vendor upload path."""
    return (len(data) > LOADER_SIZE and struct.unpack_from("<II", data, 0x1C0) == (0x31484D49, 0x00400001)
            and struct.unpack_from("<I", data, 0x1C8)[0] == 2)


def check_image(data):
    """For the flashing tools: (ok, mode, findings). Passes if the image
    has no flash capability at all, or only the pinned flag writer, or is a
    combined image whose loader passes the loader mode and whose
    application (from 0x0800B000) has no flash capability at all."""
    if is_combined(data):
        found = scan_loader(data[:LOADER_SIZE]) + scan(data[LOADER_SIZE:], "no-flash-write")
        return not found, "combined (loader pinned; application without flash write)", found
    first = scan(data, "no-flash-write")
    if not first:
        return True, "no-flash-write", []
    second = scan(data, "flag-writer")
    if not second and window_state(data)[0] == "pinned":
        used = "flag-writer (pinned)"
        if settings_window_state(data)[0] == "pinned":
            used += " + settings writer (pinned)"
        if stock_window_state(data)[0] == "pinned":
            used += " + stock-settings writer (pinned)"
        return True, used, []
    return False, "flag-writer", second


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if not argv or argv[0].startswith("-"):
        sys.exit(__doc__)
    data = open(argv[0], "rb").read()
    mode = argv[argv.index("--mode") + 1] if "--mode" in argv else "any"
    if mode == "any":
        ok, used, found = check_image(data)
    elif mode == "loader":
        found = scan_loader(data)
        ok, used = not found, "loader (flag writer and flash driver pinned)"
    elif mode == "unified":
        found = scan_unified(data)
        ok, used = not found, "unified bootloader (flag writer and flash driver pinned, no USD/EPP/sLib)"
    else:
        found = scan(data, mode)
        ok, used = not found, mode
    for line in found:
        print(f"flash_guard.py: {line}", file=sys.stderr)
    if not ok:
        print(f"flash_guard.py: {argv[0]}: REFUSED ({len(found)} findings)", file=sys.stderr)
        return 1
    win = f"; window {window_state(data)[0]}" if used.startswith("flag-writer") else ""
    print(f"flash_guard.py: {argv[0]}: PASS ({used}{win}; {len(data)} bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())

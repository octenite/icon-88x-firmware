"""usbflash: update the Artist 88X over USB through its vendor bootloader,
with the safety rules of session.py built in. Windows (WinMM).

  python -I tools/usbflash/usbflash.py ports
      list the unit's MIDI ports (sends nothing)
  python -I tools/usbflash/usbflash.py watch [seconds]
      log every change of the Windows MIDI port list (sends nothing)
  python -I tools/usbflash/usbflash.py check <image.bin>
      check an image as the flash command would (sends nothing)
  python -I tools/usbflash/usbflash.py probe --go
      the version query only (iMap sends it whenever it opens)
  python -I tools/usbflash/usbflash.py debounce [MS] --go
      our application 1.07 (1.0.7.2 on): read the stored release debounce, or
      set it, 0 (off, as stock) to 30 ms, and read back what was stored
      (research/DEBOUNCE-DESIGN.md); refused for stock or update mode
  python -I tools/usbflash/usbflash.py enter --go
      application -> update mode (the unit writes its update flag); nothing erased
  python -I tools/usbflash/usbflash.py leave --expect 1.06 --go
      update mode -> application with the end packet; refused if the journal
      records an erase since the last verified boot
  python -I tools/usbflash/usbflash.py soak 2000 --go
      hellos only (update mode); no flash effect
  python -I tools/usbflash/usbflash.py flash <image.bin> --go [--soak 256] [--allow-no-writer]
      enter update mode if needed, soak, erase, every block, end, verify.
      A rebuild image without the enter-update handler (no pinned flag
      writer, e.g. M2 c0df1ab9) is refused unless --allow-no-writer: once it
      runs, only Channel < + Channel > at power-on gets back to update mode.
      A combined image (our loader + an application, rebuild_artist_88x_boot.bin)
      installs the loader by this same vendor path.

Our loader (research/BOOTLOADER-PLAN.md; protocol v2, tools/usbflash/v2.py):
  python -I tools/usbflash/usbflash.py loader-enter --go
      application -> the loader's update mode (RAM request, no flash write)
  python -I tools/usbflash/usbflash.py loader-info --go
      the loader's identify block: versions, both slots, reset cause
  python -I tools/usbflash/usbflash.py loader-flash <app.bin> --go
      a slot-A application (firmware_slot.bin) to slot B, checked, installed;
      resumes an interrupted download; the running application is not
      touched until the image in slot B is complete and checked.
      --stop-after N stops on purpose after N bytes, before COMMIT
  python -I tools/usbflash/usbflash.py loader-verify <app.bin> --go
      compares the CRC of slot A with the file (reads only)
  python -I tools/usbflash/usbflash.py loader-reset --go
      leaves the loader's update mode (starts the application if slot A is good)

Options: --journal PATH (default debug-probe/usbflash/journal-88x.json),
         --pace MS between messages (default 0.5, iMap's slow mode).
Everything is logged to debug-probe/usbflash/<time>-<command>.log.

Images: stock 1.06 only by exact SHA-256 (protocol.STOCK_SHA256); a rebuild
image only if rebuild/tools/flash_guard.py check_image() passes (no flash
capability, or only the pinned flag writer) and its vectors are sane.
"""
import argparse
import hashlib
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "rebuild", "tools"))
import flash_guard  # noqa: E402
import boot_pack  # noqa: E402
import v2  # noqa: E402
from protocol import Image, ImageError, STOCK_SHA256  # noqa: E402
from session import Session, Journal, Aborted  # noqa: E402

LOG_DIR = os.path.join(ROOT, "debug-probe", "usbflash")


class Log:
    def __init__(self, cmd):
        os.makedirs(LOG_DIR, exist_ok=True)
        self.path = os.path.join(LOG_DIR, time.strftime("%Y%m%d-%H%M%S") + f"-{cmd}.log")
        self.f = open(self.path, "a", encoding="utf-8")

    def __call__(self, s):
        line = f"{time.strftime('%H:%M:%S')} {s}"
        print(line, flush=True)
        self.f.write(line + "\n")
        self.f.flush()


def load_image(path, log, allow_no_writer=False):
    raw = open(path, "rb").read()
    sha = hashlib.sha256(raw).hexdigest()
    if sha in STOCK_SHA256:
        img = Image(raw, "stock", STOCK_SHA256[sha])
        log(f"image: {img.label}; sha256 {sha}; {len(img.blocks)} blocks")
        return img
    ok, mode, found = flash_guard.check_image(raw)
    for f in found:
        log(f"flash_guard: {f}")
    if not ok:
        raise ImageError("the image fails flash_guard; refused")
    if flash_guard.window_state(raw)[0] != "pinned" and not allow_no_writer:
        raise ImageError("the image has no enter-update handler (no pinned flag writer): once it runs, "
                         "only Channel < + Channel > at power-on returns to update mode. "
                         "Refused unless --allow-no-writer")
    img = Image(raw, "rebuild", os.path.basename(path))
    log(f"image: rebuild {img.label}; flash_guard PASS ({mode}); sha256 {sha}; {len(img.blocks)} blocks")
    return img


class SlotImage(bytes):
    """Image bytes plus the layout they were linked for: "loader" (loader
    0.902, slot A 0x0800B000) or "unified" (slot A 0x08006000)."""
    layout = "loader"


def load_slot_image(path, log):
    """An application for slot A, with our header and CRC:
    - behind loader 0.902: linked at 0x0800B000, no flash capability at all;
    - behind the unified bootloader: linked at 0x08006000, at most the pinned
      flag writer (flash_guard check_image, as regionflash's ub-install).
    loader_command refuses an image of one layout for a bootloader of the
    other."""
    raw = open(path, "rb").read()
    ok, h = boot_pack.check_packed(raw, boot_pack.KIND_APP, boot_pack.SLOT_A, boot_pack.SLOT_SIZE)
    layout = "loader"
    if not ok:
        ok, h = boot_pack.check_packed(raw, boot_pack.KIND_APP, boot_pack.UB_SLOT_A, boot_pack.UB_SLOT_SIZE)
        layout = "unified"
    if not ok or len(raw) != h["length"]:
        raise ImageError("not a packed slot-A application (header, link address, length or CRC)")
    if layout == "loader":
        found = flash_guard.scan(raw, "no-flash-write")
        what = "no-flash-write"
    else:
        good, what, found = flash_guard.check_image(raw)
        found = [] if good else (found or ["refused"])
    for f in found:
        log(f"flash_guard: {f}")
    if found:
        raise ImageError(f"the image fails flash_guard ({what}); refused")
    log(f"image: slot-A application for the {layout} layout {os.path.basename(path)}, version "
        f"{tuple(h['version'])}, {len(raw)} bytes, sha256 {hashlib.sha256(raw).hexdigest()}")
    img = SlotImage(raw)
    img.layout = layout
    return img


def parse_version(s):
    a, b = s.split(".")
    b = b.ljust(3, "0")
    return (int(a), int(b[0]), int(b[1]), int(b[2]))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=["ports", "watch", "check", "probe", "debounce", "enter", "leave", "soak",
                                        "flash",
                                        "loader-enter", "loader-info", "loader-flash", "loader-verify",
                                        "loader-reset", "loader-swap-back", "loader-forget"])
    ap.add_argument("arg", nargs="?")
    ap.add_argument("--go", action="store_true", help="required for every command that sends MIDI")
    ap.add_argument("--raw", action="store_true", help="loader-flash, unified bootloader only: a headerless "
                    "image (stock, third-party); padded to 512-byte blocks and recorded by the bootloader")
    ap.add_argument("--expect", help="for leave: the version the application must report (1.06 or 1.07)")
    ap.add_argument("--soak", type=int, default=256, help="hellos before the erase (each must be acknowledged)")
    ap.add_argument("--allow-no-writer", action="store_true")
    ap.add_argument("--journal", default=os.path.join(LOG_DIR, "journal-88x.json"))
    ap.add_argument("--pace", type=float, default=0.5, help="ms between messages")
    ap.add_argument("--stop-after", type=int, help="loader-flash: stop on purpose after this many bytes, "
                                                   "before COMMIT (interrupted-download rehearsal)")
    a = ap.parse_args(argv)
    log = Log(a.command)
    log(f"usbflash {a.command} {a.arg or ''} (log {log.path})")

    if a.command == "check":
        try:
            load_image(a.arg, log, a.allow_no_writer)
        except (ImageError, OSError) as e:
            log(f"REFUSED: {e}")
            return 1
        log("image accepted")
        return 0

    from winmm_transport import WinmmTransport, TransportError, find_unit, watch, port_names
    if a.command == "ports":
        outs, ins = port_names()
        log(f"all WinMM outputs: {outs}")
        log(f"all WinMM inputs:  {ins}")
        try:
            log(f"unit ports: {find_unit()}")
        except TransportError as e:
            log(f"ERROR: {e}")
            return 1
        return 0
    if a.command == "watch":
        watch(float(a.arg or 60), log)
        return 0

    if not a.go:
        log("REFUSED: this command sends MIDI to the keyboard; add --go only with the user's go for it")
        return 2
    image = None
    if a.command in ("loader-flash", "loader-verify"):
        try:
            image = load_raw_image(a.arg, log) if a.raw else load_slot_image(a.arg, log)
        except (ImageError, OSError) as e:
            log(f"REFUSED: {e}")
            return 1
    if a.command == "flash":
        try:
            image = load_image(a.arg, log, a.allow_no_writer)
        except (ImageError, OSError) as e:
            log(f"REFUSED: {e}")
            return 1
    j = Journal(a.journal)
    try:
        t = WinmmTransport(log=log)
    except TransportError as e:
        log(f"ERROR: {e}")
        log(f"Nothing was sent. Journal: erased since the application last ran = "
            f"{j.state.get('erased_since_verified')}")
        return 1
    s = Session(t, j, log=log, pace=a.pace / 1000.0)
    try:
        if a.command.startswith("loader-"):
            return loader_command(a, t, s, log, image)
        if a.command == "probe":
            v = s.probe()
            return 0 if v is not None else 1
        if a.command == "debounce":
            return debounce_command(a, t, s, log)
        if a.command == "enter":
            s.enter_update()
            return 0
        if a.command == "leave":
            if not a.expect:
                log("REFUSED: leave needs --expect 1.06 or 1.07 (what the application must report)")
                return 2
            s.leave_update(parse_version(a.expect))
            return 0
        if a.command == "soak":
            if s.query_version() != (0, 0, 0, 0):
                log("REFUSED: the unit is not in update mode")
                return 1
            s.soak(int(a.arg or 64))
            return 0
        if a.command == "flash":
            s.enter_update()
            t0 = time.time()
            s.upload(image, soak=a.soak,
                     progress=lambda n, total: log(f"block {n}/{total}") if n % 16 == 0 or n == total else None)
            log(f"DONE in {time.time() - t0:.0f} s")
            return 0
    except Aborted as e:
        log(f"STOPPED at {e.stage}: {e.detail}")
        guidance(log, e.erased)
        return 1
    except (TransportError, OSError) as e:
        log(f"STOPPED: transport error: {e}")
        if a.command.startswith("loader-"):
            loader_guidance(log, a.command)
        else:
            guidance(log, j.state.get("erased_since_verified") is not False)
        return 1
    finally:
        t.close()
    return 0


DEBOUNCE_HEAD = bytes([0xF0, 0x1D, 0x03, 0x20, 0x29, 0x10])
DEBOUNCE_MAX_MS = 30


def parse_debounce(m):
    """The stored value from the application's debounce reply
    (F0 1D 03 20 29 10 02 tt F7), or None."""
    m = bytes(m)
    if len(m) == 9 and m[:6] == DEBOUNCE_HEAD and m[6] == 0x02 and m[8] == 0xF7 and m[7] < 0x80:
        return m[7]
    return None


def debounce_command(a, t, s, log):
    """debounce [MS] --go (research/DEBOUNCE-DESIGN.md DB3): read the stored
    release debounce, or set it (0 = off, stock; 1-30 ms) and read back what
    was stored. Only to our application 1.07: stock and update mode ignore
    the message, and are refused here first."""
    if a.arg is not None:
        try:
            ms = int(a.arg)
        except ValueError:
            ms = -1
        if not 0 <= ms <= DEBOUNCE_MAX_MS:
            log(f"REFUSED: the debounce is 0 (off) to {DEBOUNCE_MAX_MS} ms")
            return 2
    v = s.query_version()
    if v is None or v[:3] != (1, 0, 7):
        log(f"REFUSED: the unit reports {s.vstr(v)}; the debounce setting is in our application 1.07 only")
        return 1
    msg = DEBOUNCE_HEAD + (bytes([0x02, 0x00, 0xF7]) if a.arg is None else bytes([0x03, ms, 0xF7]))
    t.drain()
    t.send([msg], s.pace, port="last")
    got = [parse_debounce(m) for m in t.recv(2.0, until=lambda m: parse_debounce(m) is not None)]
    got = [g for g in got if g is not None]
    if not got:
        log("no debounce reply: this 1.07 image predates the setting (1.0.7.0), or the reply was lost")
        return 1
    stored = got[-1]
    if a.arg is None:
        log(f"stored release debounce: {stored} ms{' (off, as stock)' if stored == 0 else ''}")
        return 0
    if stored != ms:
        log(f"STORED VALUE DIFFERS: asked for {ms} ms, the unit has {stored} ms stored (the save did not take)")
        return 1
    log(f"release debounce set and stored: {ms} ms{' (off, as stock)' if ms == 0 else ''}. "
        "If you take J6 backups: the settings area changed, so take a new one before any J6 write.")
    return 0


def load_raw_image(path, log):
    """A headerless image for the unified bootloader (--raw): any firmware
    linked at 0x08006000 (stock 1.06, third-party). No allow-list (openness,
    research/UNIFIED-BOOTLOADER-DESIGN.md section 6); only a sanity check of
    its vector table and size, so an obviously wrong file is not sent."""
    import hashlib
    import struct as _st
    data = open(path, "rb").read()
    if len(data) < 512 or len(data) > 48 * 2048:
        raise ImageError(f"{len(data)} bytes: a headerless image must be 512 .. 98,304 bytes")
    sp, reset = _st.unpack_from("<II", data, 0)
    if not (0x20000000 < sp <= 0x20018000) or not (reset & 1) or not (0x08006008 <= reset & ~1 < 0x08006000 + len(data)):
        raise ImageError(f"vector table SP {sp:#x}, reset {reset:#x}: not an image linked at 0x08006000")
    log(f"image: headerless {os.path.basename(path)}, {len(data)} bytes, sha256 {hashlib.sha256(data).hexdigest()}")
    return data


def loader_command(a, t, s, log, image):
    ld = v2.Loader(t, log=log)
    try:
        if a.command == "loader-enter":
            t.drain()
            t.send([v2.ENTER_FRAME], port="last")
            if not t.wait_reenumerated(s.REAPPEAR_TIMEOUT):
                log("the unit was not seen leaving USB; asking the loader anyway")
        info = ld.identify()
        log(f"loader {info['loader_version']}, protocol {info['proto']}; slot A {info['slot_a']}; "
            f"slot B {info['slot_b']}; reset flags {info['reset_cause']:#010x} (sticky, diagnostic only)")
        if "journal" in info:
            log(f"journal: {info['journal']}")
        if "unified" in info:
            log(f"unified bootloader: {info['unified']}")
        if isinstance(image, SlotImage):
            unified = info["proto"] >= 3 and "unified" in info
            if (image.layout == "unified") != unified:
                log(f"REFUSED: the image is linked for the {image.layout} layout, but the unit runs "
                    f"{'the unified bootloader' if unified else 'loader ' + str(info['loader_version'])}")
                return 1
        if a.command in ("loader-swap-back", "loader-forget") or (a.command == "loader-flash" and a.raw):
            if info["proto"] < 3:
                log("REFUSED: this needs the unified bootloader (protocol 3)")
                return 1
        if a.command == "loader-forget":
            ld.forget()
            log(f"image records retired; now: {ld.identify().get('unified')}")
            return 0
        if a.command == "loader-swap-back":
            ld.swap_back()
            log("swap back recorded; the bootloader resets, swaps and starts slot B's image")
            t.wait_reenumerated(s.REAPPEAR_TIMEOUT)
            log(f"the unit reports {s.vstr(s.query_version())}")
            return 0
        if a.command == "loader-flash":
            t0 = time.time()
            done = ld.upload(image, progress=lambda n, total: log(f"{n}/{total} bytes")
                             if n % 8192 == 0 or n == total else None, stop_after=a.stop_after, raw=a.raw)
            if done is None:
                log("STOPPED ON PURPOSE (--stop-after): slot B incomplete, slot A untouched; "
                    "the unit stays in the loader's update mode")
                return 0
            log("installed; the loader resets, moves the image into slot A and starts it")
            v, confirmed = v2.after_install(t, s.query_version, t.wait_reenumerated, log=log,
                                            timeout=s.REAPPEAR_TIMEOUT)
            state = {True: "confirmed (trial start passed)",
                     False: "no confirming reset seen: either the image asked for no trial, or its trial "
                            "ended and the bootloader returned to the previous image (loader-enter shows the "
                            "journal's outcome)",
                     None: "no answer"}[confirmed]
            log(f"DONE in {time.time() - t0:.0f} s; the unit reports {s.vstr(v)}; {state}")
            return 0 if v is not None and v[:2] != (0, 9) else 1
        if a.command == "loader-verify":
            import zlib
            got = ld.read_crc(v2.SLOT_A, 0, len(image))
            want = zlib.crc32(image) & 0xFFFFFFFF
            log(f"slot A CRC {got:#010x}, file {want:#010x}: {'MATCH' if got == want else 'DIFFERENT'}")
            return 0 if got == want else 1
        if a.command == "loader-reset":
            ld.call(v2.RESET)
            t.wait_reenumerated(s.REAPPEAR_TIMEOUT)
            log(f"the unit reports {s.vstr(s.query_version())}")
        return 0
    except v2.V2Error as e:
        log(f"STOPPED: {e}")
        log("Slot A is written only by COMMIT, after the whole image in slot B checked out: "
            "the application that was running is intact unless COMMIT was acknowledged.")
        return 1


def loader_guidance(log, command):
    """After a transport error in a v2 (loader-*) command. The vendor-path
    text of guidance() does not apply: v2 downloads into slot B, so slot B
    may be partly erased or written, and slot A changes only at COMMIT."""
    if command == "loader-flash":
        log("Slot B may be partly erased or written; slot A (the running image) is untouched unless")
        log("the install's COMMIT was acknowledged (then the bootloader finishes the swap at the next start).")
    elif command in ("loader-swap-back",):
        log("If the swap-back request was acknowledged, the bootloader finishes the swap at the next start;")
        log("otherwise nothing changed.")
    else:
        log("This command does not erase or write; nothing changed in the slots.")
    log("Recovery: power-cycle the keyboard (no keys held): the bootloader starts slot A (or finishes a")
    log("recorded swap). Then 'probe --go', and 'loader-enter --go' to see both slots and the journal.")
    log("If it still reports 0.00 (update mode requested by the flag), 'loader-reset --go' starts slot A.")


def guidance(log, erased):
    if erased:
        log("The unit may be in update mode with its application area erased or incomplete")
        log("(journal: erased since the application last ran, or unknown).")
        log("Recovery: power-cycle the keyboard (no keys held), then run the flash command again")
        log("with a complete image (stock 1.06 is safest). Do NOT open or close iMap's upgrade window.")
    else:
        log("Nothing was erased; the old firmware is intact.")
        log("If the unit is in update mode (it reports 0.00), the bootloader may hold stray bytes after")
        log("a failed exchange: power-cycle the keyboard first (it stays in update mode), then run")
        log("'leave --expect <version> --go' to return to the application.")


if __name__ == "__main__":
    sys.exit(main())

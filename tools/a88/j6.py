"""J6 actions of the a88 engine, read-only part (T1): the chip's status
(identity and protection), the backup, and the comparison of a fresh read
with the unit's backup. research/FLASH-TOOL-PLAN.md sections 2.1, 4, 5.

Every run:
- uses only the vetted read-only configuration and scripts, whose hashes
  are pinned (resources.py) and which pass check_readonly in this process
  right before OpenOCD starts;
- goes to the real probe or to the OpenOCD mock target as hw.MODE says,
  never both;
- runs OpenOCD with exactly the fixed command line of the procedure.
"""
import os
import re
import shutil
import subprocess
import tempfile

import hw
import resources
import units

ROOT = hw.ROOT
SWD = os.path.join(ROOT, "tools", "swd")
OPENOCD_DIR = os.path.join(ROOT, "debug-probe", "openocd-elaphurelink")
READONLY_CFG = os.path.join(SWD, "at32-readonly.cfg")
STATUS_TCL = os.path.join(SWD, "a88-status.tcl")
DUMP_TCL = os.path.join(SWD, "step2-dump.tcl")
IDCODE_AT32F403A_256K = 0x70050241


def mock_args():
    """OpenOCD arguments for the mock target (PC model). Its files come from
    the developer checkout (hw.dev_root): the end-user bundle has none."""
    d = hw.dev_root()
    t = lambda s: s.replace("\\", "/")  # noqa: E731
    return ["-c", "adapter driver dummy", "-c", "transport select jtag",
            "-c", f"set MOCK_STATE {{{t(hw.MODE['mock_state'])}}}",
            "-c", f"set MOCK_PY {{{t(hw.dev_python())}}}",
            "-c", f"set MOCK_TOOL {{{t(os.path.join(d, 'tools', 'swd', 'mock', 'mockflash.py'))}}}",
            "-c", "set MOCK_SECTORS {%s}" % t(os.path.join(d, "research", "evidence", "flashtest-2026-12-15",
                                                           "step2a-sectors-output.txt")),
            "-f", os.path.join(d, "tools", "swd", "mock", "mock-target.tcl")]

FLAG_OFF, WRITE_HI_OFF, BOOT_END = 0x3E800, 0x38000, 0x6000


class J6Error(Exception):
    pass


def _check_readonly(*files):
    import check_readonly
    for f in files:
        bad = check_readonly.check_file(f)
        if bad:
            raise J6Error(f"{os.path.basename(f)} fails the read-only allow-list: {bad[0]}")


def run_readonly(script, folder, addr=None, timeout=300):
    """Runs one read-only script in `folder`; returns OpenOCD's output."""
    resources.verify([READONLY_CFG, script] + [os.path.join(ROOT, f) for f in resources.OPENOCD_FILES])
    _check_readonly(READONLY_CFG, script)
    t = lambda s: s.replace("\\", "/")  # noqa: E731
    if hw.MODE["j6"] == "mock":
        if addr:
            raise J6Error("a probe address was given in a mock run")
        args = [os.path.join(OPENOCD_DIR, "bin", "openocd.exe")] + mock_args() + ["-f", script]
    elif hw.MODE["j6"] == "real":
        if not addr or not re.fullmatch(r"[0-9]{1,3}(\.[0-9]{1,3}){3}|[A-Za-z0-9.-]+", addr):
            raise J6Error("the probe's address is needed (a88 probe find)")
        args = [os.path.join(OPENOCD_DIR, "bin", "openocd.exe"), "-s",
                os.path.join(OPENOCD_DIR, "share", "openocd", "scripts"), "-f", "interface/elaphurelink.cfg",
                "-c", f"cmsis-dap elaphurelink addr {addr}", "-f", READONLY_CFG, "-f", script]
    else:
        hw._blocked()
    r = subprocess.run(args, cwd=folder, capture_output=True, text=True, timeout=timeout, creationflags=hw.NOWIN)
    out = r.stdout + r.stderr
    open(os.path.join(folder, f"openocd-{os.path.splitext(os.path.basename(script))[0]}.txt"), "w",
         encoding="utf-8").write(out)
    if r.returncode != 0:
        raise J6Error(f"OpenOCD exited with {r.returncode}: " + " | ".join(out.strip().splitlines()[-3:]))
    return out


ADDR = {"DEBUG_IDCODE": 0xE0042000, "FLASH_USD": 0x4002201C, "FLASH_EPPS": 0x40022020,
        "SLIB_STS0": 0x400220CC, "SLIB_STS1": 0x400220D0, "SYSAREA": 0x1FFFF7E0}


def _sections(out):
    """{label: text} for each '=== A88 <label>' section, each ending at the
    next header: a failed read cannot borrow the next register's value."""
    parts = re.split(r"^=== A88 (\w+)\s*$", out, flags=re.M)
    return {parts[i]: parts[i + 1] for i in range(1, len(parts) - 1, 2)}


def _words(section, addr, count):
    """The `count` words printed for `addr` inside its own section, or None
    (a FAILED read, a missing line or another address all read as unread)."""
    if section is None or "FAILED" in section:
        return None
    m = re.search(rf"^\s*0x0*{addr:x}:((?:\s+[0-9a-f]{{8}}){{{count}}})\s*$", section, re.M | re.I)
    return [int(w, 16) for w in m.group(1).split()] if m else None


def parse_status(out):
    sec = _sections(out)
    words = {}
    for k in ("DEBUG_IDCODE", "FLASH_USD", "FLASH_EPPS", "SLIB_STS0", "SLIB_STS1"):
        w = _words(sec.get(k), ADDR[k], 1)
        words[k] = w[0] if w else None
    sa = _words(sec.get("SYSAREA"), ADDR["SYSAREA"], 8)
    sysarea = b"".join(w.to_bytes(4, "little") for w in sa) if sa else None
    usd, epps, s0 = words["FLASH_USD"], words["FLASH_EPPS"], words["SLIB_STS0"]
    prot = {
        "fap": None if usd is None else bool(usd & 0x2),
        "usd_error": None if usd is None else bool(usd & 0x1),
        "epp": None if epps is None else epps != 0xFFFFFFFF,
        "slib": None if s0 is None else bool(s0 & 0x8),
    }
    st = {k.lower(): v for k, v in words.items()}
    st["protection"] = prot
    st["protection_off"] = all(v is False for v in prot.values())
    st["chip_ok"] = words["DEBUG_IDCODE"] == IDCODE_AT32F403A_256K
    if sysarea:
        st["sysarea"] = sysarea.hex()
        st["flash_kb"] = int.from_bytes(sysarea[0:2], "little")          # 0x1FFFF7E0: flash size in KB
        st["chip_ok"] = st["chip_ok"] and st["flash_kb"] == 256
        st["serial"] = units.serial_from_sysarea(sysarea)
    return st


def status(out_ev, addr=None):
    with tempfile.TemporaryDirectory(prefix="a88-status-") as d:
        st = parse_status(run_readonly(STATUS_TCL, d, addr))
    out_ev.info(f"chip ID {st['debug_idcode']:#010x}" if st["debug_idcode"] is not None else "chip ID unread",
                chip_ok=st["chip_ok"])
    p = st["protection"]
    out_ev.info("protection: " + ", ".join(f"{k} {'ON' if v else 'off' if v is False else 'UNREAD'}"
                                           for k, v in p.items()))
    if st.get("serial"):
        out_ev.info(f"unit serial (from the chip's UID): {st['serial']}")
    return st


def read_full(out_ev, addr=None, folder=None):
    """step2-dump: two full reads and the user system data. Returns (flash, usd).
    Refuses unless both reads are equal."""
    own = folder is None
    folder = folder or tempfile.mkdtemp(prefix="a88-read-")
    try:
        run_readonly(DUMP_TCL, folder, addr, timeout=600)
        a = open(os.path.join(folder, "at32-flash-A.bin"), "rb").read()
        b = open(os.path.join(folder, "at32-flash-B.bin"), "rb").read()
        usd = open(os.path.join(folder, "at32-usd.bin"), "rb").read()
        if len(a) != units.FLASH_SIZE or a != b:
            raise J6Error("the two full reads differ (or are short): check the wiring and read again")
        out_ev.info(f"two full reads equal, sha256 {units.sha(a)[:16]}")
        return a, usd
    finally:
        if own:
            shutil.rmtree(folder, ignore_errors=True)


def backup(out_ev, store, addr=None):
    out_ev.step("J6 backup (reads only)")
    st = status(out_ev, addr)
    if not st["chip_ok"]:
        return out_ev.error("not the AT32F403A (256 KB) of an Artist 88X: nothing saved", idcode=st["debug_idcode"])
    if not st.get("serial"):
        return out_ev.error("the chip's UID could not be read: nothing saved")
    if not st["protection_off"]:
        out_ev.warn("protection is not off on this chip (see above); the backup is taken, but the tool will "
                    "refuse every J6 write on it")
    flash, usd = read_full(out_ev, addr)
    state = units.boot_state(flash, resources.known_bootloaders())
    folder, man = store.add_backup(st["serial"], flash, usd, st, extra={"state": state})
    out_ev.info(f"the unit shows state {state}")
    return out_ev.result(True, f"backup saved for unit {st['serial']}", folder=folder, state=state,
                         flash_sha256=man["flash_sha256"][:16], usd_sha256=man["usd_sha256"][:16])


def classify_boot(region, backup_flash, known, older=()):
    """`older`: (name, flash) of this unit's other backups, so a bootloader
    that was on the unit at an earlier backup (the vendor's, before our
    install) is still named."""
    named = next((name for name, img in known.items()
                  if region[:len(img)] == img and region[len(img):] == b"\xff" * (BOOT_END - len(img))), None)
    if region == backup_flash[:BOOT_END]:
        return "this unit's backed-up bootloader" + (f" ({named})" if named else "")
    if named:
        return named
    for name, fl in older:
        if region == fl[:BOOT_END]:
            return f"the bootloader of this unit's backup {name}"
    if region == b"\xff" * BOOT_END:
        return "BLANK"
    return "UNKNOWN"


def compare(out_ev, store, addr=None, known=None):
    """A fresh read against the unit's newest verified backup, region by
    region. Reads only."""
    out_ev.step("J6 compare with the backup (reads only)")
    st = status(out_ev, addr)
    serial = st.get("serial")
    got = store.verified_backup(serial) if serial else None
    if not got:
        return out_ev.error(f"no verified backup of unit {serial}: run 'a88 j6 backup' first")
    folder, man, bflash, busd = got
    flash, usd = read_full(out_ev, addr)
    known = known or resources.known_bootloaders()
    older = [(os.path.basename(f), open(os.path.join(f, "flash.bin"), "rb").read())
             for f, _ in store.backups(serial) if f != folder]
    flag = int.from_bytes(flash[FLAG_OFF:FLAG_OFF + 2], "little")
    rows = {
        "bootloader": classify_boot(flash[:BOOT_END], bflash, known, older),
        "application and slots 0x08006000-0x08037FFF": "equal to the backup"
        if flash[BOOT_END:WRITE_HI_OFF] == bflash[BOOT_END:WRITE_HI_OFF] else "differs from the backup",
        "settings 0x08038000-0x0803E7FF": "equal" if flash[WRITE_HI_OFF:FLAG_OFF] == bflash[WRITE_HI_OFF:FLAG_OFF]
        else "DIFFERS",
        "flag page apart from the flag": "equal" if flash[FLAG_OFF + 2:] == bflash[FLAG_OFF + 2:] else "DIFFERS",
        "update flag": f"{flag:#06x}",
        "user system data": "equal" if usd == busd else "DIFFERS",
    }
    for k, v in rows.items():
        out_ev.info(f"{k}: {v}")
    ok = rows["settings 0x08038000-0x0803E7FF"] == "equal" and rows["flag page apart from the flag"] == "equal" \
        and rows["user system data"] == "equal" and rows["bootloader"] not in ("UNKNOWN",)
    return out_ev.result(ok, "compare done" if ok else "compare found differences outside the firmware areas",
                         backup=os.path.basename(folder), **{"regions": rows})

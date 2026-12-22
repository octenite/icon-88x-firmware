"""Prepare and check a UB2 J6 region write (research/UNIFIED-BOOTLOADER-PLAN.md
10.3). PRIVATE: reads the flash backup. Never talks to the device; the J6
run itself is tools/swd/region-write.tcl.

  regionflash.py prep l3 <outdir>          UB-L3: the vendor bootloader
                                           (0x08000000..0x08005FFF) from the
                                           2026-12-15 backup, over itself
  regionflash.py prep l4-erase <outdir>    UB-L4 part 1: erase sector 0 only
  regionflash.py prep l4-restore <outdir>  UB-L4 part 2: sector 0 from the
                                           backup, onto a blank sector 0,
                                           halting wherever the core stops
  regionflash.py prep l3-recover <outdir>  after an interrupted l3: the whole
                                           vendor region again, whatever it
                                           holds, halting wherever the core stops
  regionflash.py prep restore-full <outdir> <full.bin>  the way back: everything
                                           below 0x08038000 from a 256 KB read
                                           (its vendor area must equal the backup);
                                           any sector 0, any flag
  regionflash.py prep ub-install <outdir> <ub_boot.bin>,<ub_firmware.bin>  UB-L5: the unified
                                           bootloader and the application; the rest below
                                           0x08038000 erased; from the vendor's state
  regionflash.py precheck <outdir> [--mock | --speed100]  after the DRY RUN (log in
                                           <outdir>/openocd-dry.txt), before the write:
                                           checks full-before.bin and
                                           usd-before.bin, then writes
                                           expected-full.bin (full-before with
                                           the region replaced)
  regionflash.py check <outdir>            after the run: full-after.bin and
                                           usd-after.bin against the expectation

precheck requires, in full-before.bin:
  - the vendor bootloader equal to the backup, except sector 0 when the job
    expects it blank (l4-restore), where sector 0 must be all 0xFF;
  - the settings, the unused area and the flag page equal to the backup,
    apart from the flag halfword, which must be 0x0001;
and usd-before.bin equal to the backup's user system data.
"""
import hashlib
import json
import os
import struct
import sys

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
BACKUP = os.path.join(ROOT, "firmware", "backup", "2026-12-15", "at32-flash-A.bin")
BACKUP_USD = os.path.join(ROOT, "firmware", "backup", "2026-12-15", "at32-usd-1k.bin")
BACKUP_SHA = "f74a6703"
FLASH, SECTOR, VENDOR_END, WRITE_HI, FLAG = 0x08000000, 0x800, 0x08006000, 0x08038000, 0x0803E800

JOBS = {
    "l3": dict(MODE="write", START=FLASH, END=VENDOR_END, S0="vendor", HALT="vendor"),
    "l4-erase": dict(MODE="erase", START=FLASH, END=FLASH + SECTOR, S0="vendor", HALT="vendor"),
    "l4-restore": dict(MODE="write", START=FLASH, END=FLASH + SECTOR, S0="blank", HALT="any"),
    # recovery after an interrupted l3: the vendor region may be partly
    # erased or written; it is rewritten whole from the backup
    "l3-recover": dict(MODE="write", START=FLASH, END=VENDOR_END, S0="any", HALT="any"),
    # the way back / recovery after the unified bootloader (UNIFIED-BOOTLOADER-DESIGN 9):
    # everything below 0x08038000 from a full image read earlier (any flag accepted)
    "restore-full": dict(MODE="write", START=FLASH, END=WRITE_HI, S0="any", HALT="any"),
    # UB-L5 (UNIFIED-BOOTLOADER-DESIGN 9): the unified bootloader at 0x08000000
    # and the application at 0x08006000, everything else below 0x08038000
    # erased (both slots and the journal): from the vendor bootloader's state
    "ub-install": dict(MODE="write", START=FLASH, END=WRITE_HI, S0="vendor", HALT="vendor"),
}
UB_SIZE, UB_APP = 0x6000, 0x08006000


def off(a):
    return a - FLASH


def backup():
    b = open(BACKUP, "rb").read()
    if len(b) != 0x40000 or not hashlib.sha256(b).hexdigest().startswith(BACKUP_SHA):
        sys.exit("backup is not the verified 2026-12-15 image")
    return b


def prep(job, outdir, source=None, bk=None):
    """bk: the reference flash (default: the verified 2026-12-15 backup).
    The a88 engine passes the unit's own backup (FLASH-TOOL-PLAN H3)."""
    p = JOBS[job]
    os.makedirs(outdir, exist_ok=True)
    if any(os.path.exists(os.path.join(outdir, f)) for f in ("full-before.bin", "full-after.bin")):
        sys.exit("outdir already holds a run; use a fresh folder")
    bk = backup() if bk is None else bk
    if len(bk) != 0x40000:
        sys.exit("the reference flash is not 256 KB")
    src = bk
    if job == "ub-install":
        if not source or len(source.split(",")) != 2:
            sys.exit("ub-install needs <ub_boot.bin>,<ub_firmware.bin>")
        ub_path, app_path = source.split(",")
        sys.path.insert(0, os.path.join(ROOT, "rebuild", "tools"))
        import flash_guard  # noqa: E402
        ub, app = open(ub_path, "rb").read(), open(app_path, "rb").read()
        found = flash_guard.scan_unified(ub)
        if found:
            sys.exit("ub-install: the bootloader does not pass flash_guard unified mode: " + "; ".join(found[:3]))
        ok, mode, found = flash_guard.check_image(app)
        if not ok:
            sys.exit("ub-install: the application does not pass flash_guard: " + "; ".join(found[:3]))
        if len(ub) > UB_SIZE or len(app) > (0x0801E000 - UB_APP):
            sys.exit("ub-install: an image is too large")
        src = bytearray(b"\xff" * 0x40000)
        src[:len(ub)] = ub
        src[off(UB_APP):off(UB_APP) + len(app)] = app
        src = bytes(src)
        open(os.path.join(outdir, "source.sha256"), "w").write(
            f"{hashlib.sha256(ub).hexdigest()}  ub_boot.bin\n{hashlib.sha256(app).hexdigest()}  app\n")
    elif job == "restore-full":
        if not source:
            sys.exit("restore-full needs the full image to restore (a 256 KB J6 read)")
        src = open(source, "rb").read()
        if len(src) != 0x40000 or src[:off(VENDOR_END)] != bk[:off(VENDOR_END)]:
            sys.exit("restore-full source must be a 256 KB read whose vendor bootloader equals the backup")
        open(os.path.join(outdir, "source.sha256"), "w").write(hashlib.sha256(src).hexdigest() + "\n")
    region = src[off(p["START"]):off(p["END"])]
    tail_len = 0
    if p["MODE"] == "write":
        head, tail = region[:SECTOR], region[SECTOR:]
        tail = tail.rstrip(b"\xff")
        tail += b"\xff" * (-len(tail) % 4)
        tail_len = len(tail)
        open(os.path.join(outdir, "payload-head.bin"), "wb").write(head)
        open(os.path.join(outdir, "payload-tail.bin"), "wb").write(tail)
    with open(os.path.join(outdir, "params.tcl"), "w", newline="\n") as f:
        f.write(f"set MODE {p['MODE']}\nset START 0x{p['START']:08X}\nset END 0x{p['END']:08X}\n"
                f"set TAIL_LEN {tail_len}\nset S0 {p['S0']}\nset HALT {p['HALT']}\n")
    json.dump({"job": job, **p}, open(os.path.join(outdir, "job.json"), "w"))
    print(f"prepared {job}: {p['MODE']} 0x{p['START']:08X}..0x{p['END']:08X}, tail {tail_len} bytes, "
          f"region sha256 {hashlib.sha256(region).hexdigest()[:16]}")


def precheck(outdir, mock=False, speed=200, ref=None, ref_usd=None):
    """ref, ref_usd: the reference flash and user system data (default: the
    verified 2026-12-15 backup); the a88 engine passes the unit's own."""
    job = json.load(open(os.path.join(outdir, "job.json")))
    # The dry run's own log must show this job's region and, on the real probe,
    # 200 kHz: check_write_script.py cannot see the OpenOCD command line.
    dry = open(os.path.join(outdir, "openocd-dry.txt"), encoding="utf-8", errors="replace").read()
    want = f"MODE {job['MODE']}, region 0x{job['START']:08X}..0x{job['END']:08X}"
    if want not in dry or "DRY RUN: guards passed" not in dry:
        print(f"FAIL dry-run log does not show '{want}' and a passed dry run")
        return 1
    if speed not in (100, 200):
        print("FAIL speed must be 200, or 100 for the UB-L4 fallback")
        return 1
    if not mock and f"clock speed {speed} kHz" not in dry:
        print(f"FAIL dry-run log does not show 'clock speed {speed} kHz' (wrong configuration?)")
        return 1
    print(f"PASS dry-run log: {want}" + ("" if mock else f", {speed} kHz"))
    bk = backup() if ref is None else ref
    ref_usd = open(BACKUP_USD, "rb").read() if ref_usd is None else ref_usd
    before = open(os.path.join(outdir, "full-before.bin"), "rb").read()
    if len(bk) != 0x40000 or len(before) != 0x40000:
        print("FAIL the reference or the read before is not 256 KB")
        return 1
    usd = open(os.path.join(outdir, "usd-before.bin"), "rb").read()
    ok = True

    def check(name, cond):
        nonlocal ok
        ok &= bool(cond)
        print(("PASS " if cond else "FAIL ") + name)

    lo, hi = off(job["START"]), off(job["END"])
    if job["S0"] == "vendor":
        check("vendor bootloader equals the backup", before[:off(VENDOR_END)] == bk[:off(VENDOR_END)])
    else:
        if job["S0"] == "blank":
            check("sector 0 blank", before[:SECTOR] == b"\xff" * SECTOR)
        check("vendor area outside the region equals the backup",
              before[:lo] == bk[:lo] and before[hi:off(VENDOR_END)] == bk[hi:off(VENDOR_END)])
    check("0x08038000.. equals the backup apart from the flag halfword",
          before[off(WRITE_HI):off(FLAG)] == bk[off(WRITE_HI):off(FLAG)] and before[off(FLAG) + 2:] == bk[off(FLAG) + 2:])
    flag = struct.unpack_from("<H", before, off(FLAG))[0]
    if job["S0"] == "any":
        print(f"note update flag 0x{flag:04X} (a recovery accepts any flag)")
    else:
        check("update flag 0x0001", flag == 1)
    check("user system data equals the backup", usd == ref_usd)
    if not ok:
        print("PRECHECK FAILED: do not run the write")
        return 1
    exp = bytearray(before)
    if job["MODE"] == "erase":
        exp[off(job["START"]):off(job["END"])] = b"\xff" * (job["END"] - job["START"])
    else:
        payload = open(os.path.join(outdir, "payload-head.bin"), "rb").read() + \
            open(os.path.join(outdir, "payload-tail.bin"), "rb").read()
        region = bytearray(b"\xff" * (job["END"] - job["START"]))
        region[:len(payload)] = payload
        exp[off(job["START"]):off(job["END"])] = region
    open(os.path.join(outdir, "expected-full.bin"), "wb").write(exp)
    print(f"PRECHECK PASS; expected-full.bin sha256 {hashlib.sha256(exp).hexdigest()[:16]}")
    return 0


def check_after(outdir, ref_usd=None):
    ref_usd = open(BACKUP_USD, "rb").read() if ref_usd is None else ref_usd
    exp = open(os.path.join(outdir, "expected-full.bin"), "rb").read()
    after = open(os.path.join(outdir, "full-after.bin"), "rb").read()
    usd_b = open(os.path.join(outdir, "usd-before.bin"), "rb").read()
    usd_a = open(os.path.join(outdir, "usd-after.bin"), "rb").read()
    diff = [i for i in range(0, len(exp), SECTOR) if exp[i:i + SECTOR] != after[i:i + SECTOR]]
    ok = after == exp and usd_a == usd_b == ref_usd
    print(("PASS" if after == exp else "FAIL") + " full flash equals the expectation"
          + ("" if not diff else f" (sectors differing: {[hex(FLASH + i) for i in diff[:8]]})"))
    print(("PASS" if usd_a == usd_b else "FAIL") + " user system data unchanged")
    print(f"after sha256 {hashlib.sha256(after).hexdigest()[:16]}")
    return 0 if ok else 1


def main(a):
    if len(a) >= 3 and a[0] == "prep" and a[1] in JOBS:
        prep(a[1], a[2], a[3] if len(a) > 3 else None)
        return 0
    if len(a) in (2, 3) and a[0] == "precheck":
        extra = a[2:]
        return precheck(a[1], mock=extra == ["--mock"], speed=100 if extra == ["--speed100"] else 200)
    if len(a) == 2 and a[0] == "check":
        return check_after(a[1])
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

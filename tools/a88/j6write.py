"""J6 writes of the a88 engine (T3): install our bootloader, restore stock.
research/FLASH-TOOL-PLAN.md sections 4, 5, 7.5.

The writes are the proven pair, used unchanged: tools/swd/regionflash.py
(prep, precheck, check) and tools/swd/region-write.tcl with
tools/swd/at32-regionwrite.cfg (UB-L5, UB-L9a, UB-L9b). What the engine adds
is the binding to one unit:

  a88 j6 plan install|restore-stock [--from BACKUP] --go
      protection read (separate session, fail closed) -> the unit's backups:
      the newest must equal the unit as read now; the move must be allowed
      from the state it shows (V: install; U or X: restore-stock) -> prep in
      units/<serial>/jobs/<id>/ -> payload equals the intended image -> dry
      run (connects under reset, halts, reads; writes nothing) -> precheck
      against the unit's own backup -> plan.json with every file's hash
  a88 j6 write PLAN --go [--wired]
      the plan's files unchanged -> pins and check_write_script again ->
      protection read again -> a second dry run whose read must equal the
      plan's -> the write -> check -> the read after joins the store

Hard rules: the job names are fixed (ub-install, restore-full); no script,
configuration or image path comes from the command line; the protection
configuration is never written (the scripts cannot, check_write_script
refuses it); OpenOCD is never killed by a timeout (a kill mid-erase leaves
the unit unbootable); a plan is used once.
"""
import contextlib
import datetime
import hashlib
import io
import json
import os
import re
import subprocess

import hw
import j6
import resources
import units

ROOT = hw.ROOT
SWD = os.path.join(ROOT, "tools", "swd")
WRITE_CFG = os.path.join(ROOT, resources.WRITE_FILES[0])
REGION_TCL = os.path.join(ROOT, resources.WRITE_FILES[1])
OPENOCD_EXE = os.path.join(j6.OPENOCD_DIR, "bin", "openocd.exe")

# engine job -> regionflash job; the states it may start from (plan section 4)
JOBS = {"install": "ub-install", "restore-stock": "restore-full"}
ALLOWED_FROM = {"install": {"V"}, "restore-stock": {"U", "X"}}
STATE_NAMES = {"V": "the vendor bootloader", "U": "our unified bootloader", "X": "no known bootloader"}
# steps of region-write.tcl before the erase: an error there changed nothing
BEFORE_ERASE = {"reset halt", "device and sector guards", "sector-0 and flag guards", "read before"}
PLAN_FILES = ("params.tcl", "job.json", "payload-head.bin", "payload-tail.bin", "expected-full.bin",
              "plan-full-before.bin", "plan-usd-before.bin")


class Refused(Exception):
    pass


def _sha_file(p):
    return hashlib.sha256(open(p, "rb").read()).hexdigest()


def check_files(out):
    """Pins of OpenOCD, its adapter file and the write pair; then the
    static check of the write pair, in this process, before every run."""
    resources.verify([os.path.join(ROOT, f) for f in resources.OPENOCD_FILES] + [WRITE_CFG, REGION_TCL])
    import check_write_script
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        rc = check_write_script.main(WRITE_CFG, REGION_TCL)
    if rc != 0:
        raise Refused("the write script fails check_write_script: " + buf.getvalue().strip().splitlines()[0])
    out.info("write script and configuration: pinned, check_write_script PASS")


def openocd_args(dry, addr=None):
    """The command line of tools/swd/run-detached.ps1 (real probe), or of
    run_region_mock.ocd (the mock target). Nothing else is ever added."""
    t = lambda s: s.replace("\\", "/")  # noqa: E731
    if hw.MODE["j6"] == "mock":
        if addr:
            raise Refused("a probe address was given in a mock run")
        args = [OPENOCD_EXE] + j6.mock_args()
    elif hw.MODE["j6"] == "real":
        if not addr or not re.fullmatch(r"[0-9]{1,3}(\.[0-9]{1,3}){3}|[A-Za-z0-9.-]+", addr):
            raise Refused("the probe's address is needed (a88 probe find)")
        args = [OPENOCD_EXE, "-s", os.path.join(j6.OPENOCD_DIR, "share", "openocd", "scripts"),
                "-f", "interface/elaphurelink.cfg", "-c", f"cmsis-dap elaphurelink addr {addr}", "-f", WRITE_CFG]
    else:
        hw._blocked()
    if dry:
        args += ["-c", "set DRYRUN 1"]
    return args + ["-f", REGION_TCL]


def run_openocd(out, folder, dry, addr, logname):
    """OpenOCD in `folder`, its output streamed to `logname` there (durable)
    and to progress events. No timeout: a write is never killed part way."""
    args = openocd_args(dry, addr)
    log = os.path.join(folder, logname)
    lines = []
    with open(log, "w", encoding="utf-8") as f:
        f.write("ARGS " + json.dumps(args) + "\n")
        f.flush()
        p = subprocess.Popen(args, cwd=folder, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                             creationflags=hw.NOWIN,
                             encoding="utf-8", errors="replace")
        for line in p.stdout:
            f.write(line)
            f.flush()
            line = line.rstrip()
            lines.append(line)
            if line.startswith(("===", "ERROR", "ABORT", "MOCK: flash", "Error")) or "clock speed" in line:
                out.progress(line)
        rc = p.wait()
        f.write(f"EXIT {rc}\n")
    return rc, "\n".join(lines)


def guard_status(out, addr, serial=None):
    """The protection read, its own session (a88-status.tcl, read-only).
    Fail closed: every register read and off, the right chip, the UID read."""
    st = j6.status(out, addr)
    if not st["chip_ok"]:
        raise Refused("not the AT32F403A (256 KB) of an Artist 88X: no write")
    if not st["protection_off"]:
        raise Refused("protection is not off (or a protection register was not read): the tool writes nothing "
                      "on this chip and offers no unlock (plan section 4, state P)")
    if not st.get("serial"):
        raise Refused("the chip's UID could not be read: no write")
    if serial and st["serial"] != serial:
        raise Refused(f"this is unit {st['serial']}, the plan is for unit {serial}")
    return st


def _name(b):
    return os.path.basename(b[0])


def select(store, serial, job, from_name=None, known=None, recover=False):
    """(ref, src, state): ref = the newest verified backup (the unit as it is
    now), src = the backup a restore writes back (None for install).
    recover: after a failed write the unit is in state X whatever its newest
    backup shows (the state check is skipped; plan() checks the rest)."""
    known = resources.known_bootloaders() if known is None else known
    vb = store.verified_backups(serial)
    if not vb:
        raise Refused(f"unit {serial} has no verified backup: run 'a88 j6 backup' first")
    ref = vb[-1]
    if ref[1].get("imported") and not recover:
        raise Refused("the newest backup is an import: run 'a88 j6 backup' first (the unit as it is now)")
    state = "X" if recover else units.boot_state(ref[2], known)
    if state not in ALLOWED_FROM[job]:
        allowed = {"V": "install (J6), or USB installs", "U": "restore-stock (J6), or the loader-* moves over USB",
                   "X": "restore-stock (J6)"}[state]
        raise Refused(f"the unit shows {STATE_NAMES[state]} (state {state}, backup {_name(ref)}): "
                      f"'{job}' is not a move from this state; allowed: {allowed}")
    vs = [b for b in vb if units.boot_state(b[2], known) == "V"]
    if not vs:
        raise Refused(f"no backup of unit {serial} holds the vendor bootloader, so there is no way back "
                      "to stock: import the unit's vendor-state backup ('a88 j6 import') or take one in state V")
    if any(b[2][:units.BOOT_END] != vs[0][2][:units.BOOT_END] for b in vs):
        raise Refused("this unit's vendor-state backups disagree on the bootloader: "
                      + ", ".join(_name(b) for b in vs) + "; refused (check them by hand)")
    src = None
    if job == "restore-stock":
        if from_name:
            m = [b for b in vs if _name(b) == from_name]
            if not m:
                raise Refused(f"{from_name} is not a verified vendor-state backup of unit {serial} "
                              f"(those are: {', '.join(_name(b) for b in vs)})")
            src = m[0]
        else:
            src = vs[-1]
            if src[1].get("imported"):
                # an import is tied to the unit only by its settings and user
                # system data; it is written back only when named
                raise Refused(f"the vendor-state backup to write back is an import ({_name(src)}, flash sha256 "
                              f"{src[1]['flash_sha256'][:16]}, from {src[1].get('source')}): check it and name it "
                              f"with --from {_name(src)}")
        if src[3] != ref[3]:
            raise Refused(f"the user system data of {_name(src)} differs from the unit's now: refused")
    elif from_name:
        raise Refused("--from is only for restore-stock")
    return ref, src, state


def _quiet(fn, *a, **k):
    """Run a regionflash function in-process; its prints and sys.exit become
    (rc, text)."""
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        try:
            rc = fn(*a, **k)
        except SystemExit as e:
            return 1, (buf.getvalue() + str(e.code)).strip()
    return (rc or 0), buf.getvalue().strip()


def intended(job, src):
    """What 0x08000000..0x08037FFF must hold after the job."""
    if job == "install":
        ub = open(os.path.join(ROOT, resources.INSTALL_IMAGES["bootloader"]), "rb").read()
        app = open(os.path.join(ROOT, resources.INSTALL_IMAGES["application"]), "rb").read()
        img = bytearray(b"\xff" * units.SETTINGS)
        img[:len(ub)] = ub
        img[0x6000:0x6000 + len(app)] = app
        return bytes(img)
    return src[2][:units.SETTINGS]


BENCH = ("the keyboard powered before the ESP32; J6 holes 1 (reset, D26), 3, 4, 5 wired, hole 2 NOT wired; "
         "iMap closed")


def failed_job(store, serial):
    """(folder, plan) of the unit's last write that stopped part way, if no
    write passed after it; else None."""
    jd = os.path.join(store.unit_dir(serial), "jobs")
    for name in sorted(os.listdir(jd), reverse=True) if os.path.isdir(jd) else []:
        w = os.path.join(jd, name, "write.json")
        if not os.path.exists(w):
            continue
        r = json.load(open(w))
        if r.get("outcome") == "PASS":
            return None
        if r.get("outcome") in ("failed", "started") and not r.get("nothing_changed"):
            return os.path.join(jd, name), json.load(open(os.path.join(jd, name, "plan.json")))
    return None


def plan(out, store, job, addr=None, go=False, from_name=None, wired=False, recover=False):
    if job not in JOBS:
        return out.error(f"unknown job {job}")
    if not go:
        return out.error("a plan connects under reset and halts the chip (the dry run): add --go")
    if hw.MODE["j6"] == "real" and not wired:
        return out.error(f"the dry run connects under reset: confirm the bench (--wired): {BENCH}")
    if recover and job != "restore-stock":
        return out.error("--recover is only for restore-stock")
    import regionflash
    out.step(f"J6 plan: {job}" + (" (recovery after a failed write)" if recover else ""))
    check_files(out)
    if job == "install":
        resources.verify([os.path.join(ROOT, p) for p in resources.INSTALL_IMAGES.values()])
    st = guard_status(out, addr)
    serial = st["serial"]
    failed = None
    if recover:
        failed = failed_job(store, serial)
        if not failed:
            raise Refused(f"unit {serial} has no write that stopped part way: --recover is not needed")
        out.info(f"recovery after the failed write {os.path.basename(failed[0])} (as UB-L9 F1/F2: restore "
                 "straight from that state, connect under reset)")
    ref, src, state = select(store, serial, job, from_name, recover=recover)
    out.info(f"unit {serial}: state {state} ({STATE_NAMES[state]}), from backup {_name(ref)}"
             + (f"; restore source {_name(src)}" if src else ""))
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S-%f")[:-3]
    d = os.path.join(store.unit_dir(serial), "jobs", f"{stamp}-{job}")
    os.makedirs(d)
    rjob = JOBS[job]
    if job == "install":
        p = resources.INSTALL_IMAGES
        rc, text = _quiet(regionflash.prep, rjob, d,
                          f"{os.path.join(ROOT, p['bootloader'])},{os.path.join(ROOT, p['application'])}", bk=ref[2])
    else:
        source = os.path.join(d, "source-full.bin")
        open(source, "wb").write(src[2])
        rc, text = _quiet(regionflash.prep, rjob, d, source, bk=src[2])
    if rc:
        raise Refused("prep refused: " + text)
    out.info(text)
    want = intended(job, src)
    payload = open(os.path.join(d, "payload-head.bin"), "rb").read() + open(os.path.join(d, "payload-tail.bin"),
                                                                            "rb").read()
    if payload + b"\xff" * (units.SETTINGS - len(payload)) != want:
        raise Refused("the prepared payload is not the intended image: refused")
    out.info(f"payload equals the intended image (sha256 {units.sha(want)[:16]})")

    out.step("dry run: connect under reset, halt, guards, one full read; nothing erased or written")
    rc, log = run_openocd(out, d, True, addr, "openocd-dry.txt")
    if rc or "DRY RUN: guards passed" not in log:
        m = re.search(r"(ERROR at step .*|ABORT: .*)", log)
        raise Refused("the dry run refused: " + (m.group(1) if m else f"OpenOCD exit {rc}"))
    mock = hw.MODE["j6"] == "mock"
    if failed:
        # the reference: the unit's read before the failed write (equal then
        # to its newest backup); below 0x08038000 the unit is now unknown
        pref = open(os.path.join(failed[0], "plan-full-before.bin"), "rb").read()
        pusd = open(os.path.join(failed[0], "plan-usd-before.bin"), "rb").read()
    else:
        pref, pusd = ref[2], ref[3]
    rc, text = _quiet(regionflash.precheck, d, mock=mock, speed=200, ref=pref, ref_usd=pusd)
    for line in text.splitlines():
        out.progress(line)
    if rc:
        raise Refused("precheck failed: the unit is not in the state its backup shows; nothing was written")
    before = open(os.path.join(d, "full-before.bin"), "rb").read()
    usd = open(os.path.join(d, "usd-before.bin"), "rb").read()
    exp = open(os.path.join(d, "expected-full.bin"), "rb").read()
    checks = [
        ("the unit's flash equals its newest backup " + _name(ref), before == ref[2]) if not failed else
        ("0x08038000 up equals the read before the failed write", units.upper_equal(before, pref)),
        ("the user system data equals the backup's", usd == pusd and usd == ref[3]),
        ("expected: below 0x08038000 the intended image", exp[:units.SETTINGS] == want),
        ("expected: 0x08038000 up unchanged", exp[units.SETTINGS:] == before[units.SETTINGS:]),
    ]
    for name, ok in checks:
        out.progress(("PASS " if ok else "FAIL ") + name)
    if not all(ok for _, ok in checks):
        raise Refused("the dry run's read does not match the plan (take 'a88 j6 backup' first if the unit "
                      "changed); nothing was written")
    os.replace(os.path.join(d, "full-before.bin"), os.path.join(d, "plan-full-before.bin"))
    os.replace(os.path.join(d, "usd-before.bin"), os.path.join(d, "plan-usd-before.bin"))
    pl = {"serial": serial, "job": job, "regionflash_job": rjob, "state_before": state, "ref": _name(ref),
          "source": _name(src) if src else None, "mode": hw.MODE["j6"], "time": stamp,
          "recover_from": os.path.basename(failed[0]) if failed else None,
          "intended_sha256": units.sha(want), "expected_sha256": units.sha(exp),
          "files": {f: _sha_file(os.path.join(d, f)) for f in PLAN_FILES}}
    json.dump(pl, open(os.path.join(d, "plan.json"), "w"), indent=1)
    pid = f"{serial}/{os.path.basename(d)}"
    out.info(f"expected after the write: sha256 {units.sha(exp)[:16]}")
    return out.result(True, f"plan ready: write it with 'a88 j6 write {pid} --go'", plan=pid, folder=d,
                      state=state, expected_sha256=units.sha(exp)[:16])


def _failure(out, d, log, serial, nothing_changed, step=None):
    json.dump({"outcome": "failed", "nothing_changed": nothing_changed, "step": step},
              open(os.path.join(d, "write.json"), "w"))
    if nothing_changed:
        return out.error(f"the write stopped before the erase (step '{step}'): nothing was erased or written. "
                         "Fix the cause, then plan again.", folder=d)
    where = ("the erase and the writes finished but the read after failed, so the result is unchecked"
             if step == "read after" else "THE WRITE DID NOT COMPLETE: the unit may not start")
    return out.error(
        f"{where}. Do not power-cycle the keyboard and do not disconnect the ESP32. Recovery (as UB-L9 F1/F2, "
        "restore straight from this state under connect-under-reset): "
        "1) a88 run j6 plan restore-stock --recover --go --wired [--from <vendor-state backup>]; "
        "2) a88 run j6 write <that plan> --go --wired. Then install again if wanted. "
        "If the tool cannot run, the manual UB-L9 path (regionflash.py prep restore-full + run-detached.ps1) "
        f"does the same. Unit {serial}; log {os.path.join(d, log)}.", folder=d)


def _failure_quiet(d, step):
    json.dump({"outcome": "failed", "nothing_changed": True, "step": step}, open(os.path.join(d, "write.json"), "w"))


def write(out, store, pid, addr=None, go=False, wired=False):
    if not go:
        return out.error("a J6 write erases and writes the chip: add --go")
    if hw.MODE["j6"] == "real" and not wired:
        return out.error(f"before a write, confirm the bench (--wired): {BENCH}")
    import runner
    if hw.MODE["j6"] == "real" and not runner.DETACHED:
        return out.error("a real J6 write runs only detached, so nothing can kill it part way: "
                         f"a88 run j6 write {pid} --go --wired")
    import regionflash
    if not re.fullmatch(r"[0-9A-F]{12}/\d{8}-\d{6}-\d{3}-(install|restore-stock)", pid or ""):
        return out.error("PLAN is '<serial>/<stamp>-<job>' as 'a88 j6 plan' printed it")
    serial, name = pid.split("/")
    d = os.path.join(store.unit_dir(serial), "jobs", name)
    if not os.path.exists(os.path.join(d, "plan.json")):
        return out.error(f"no plan {pid}")
    if os.path.exists(os.path.join(d, "write.json")):
        return out.error("this plan was already used: plan again (a plan is used once)")
    pl = json.load(open(os.path.join(d, "plan.json")))
    if pl.get("serial") != serial:
        return out.error("the plan's serial does not match its folder: refused")
    if pl["mode"] != hw.MODE["j6"]:
        return out.error(f"the plan was made in {pl['mode']} mode, this run is {hw.MODE['j6']}")
    for f, h in pl["files"].items():
        if not os.path.exists(os.path.join(d, f)) or _sha_file(os.path.join(d, f)) != h:
            return out.error(f"{f} in the plan folder changed after the plan: refused")
    if pl["job"] == "install":
        resources.verify([os.path.join(ROOT, p) for p in resources.INSTALL_IMAGES.values()])
    out.step(f"J6 write: {pl['job']} on unit {serial} (plan {name})")
    check_files(out)
    st = guard_status(out, addr, serial)
    ref = store.verified_backup(serial)
    if not ref or os.path.basename(ref[0]) != pl["ref"]:
        return out.error("a newer backup was taken after the plan: plan again")
    try:                                   # the plan is used once: taken here, before the target is touched
        fd = os.open(os.path.join(d, "write.json"), os.O_CREAT | os.O_EXCL | os.O_WRONLY)
    except FileExistsError:
        return out.error("this plan was already used: plan again (a plan is used once)")
    os.write(fd, json.dumps({"outcome": "started"}).encode())
    os.close(fd)

    out.step("second dry run: the unit must still read as at the plan")
    for f in ("full-before.bin", "usd-before.bin"):
        if os.path.exists(os.path.join(d, f)):
            os.remove(os.path.join(d, f))
    rc, log = run_openocd(out, d, True, addr, "openocd-dry2.txt")
    if rc or "DRY RUN: guards passed" not in log:
        _failure_quiet(d, "second dry run")
        return out.error("the second dry run refused: nothing was written", folder=d)
    plan_before = open(os.path.join(d, "plan-full-before.bin"), "rb").read()
    plan_usd = open(os.path.join(d, "plan-usd-before.bin"), "rb").read()
    if open(os.path.join(d, "full-before.bin"), "rb").read() != plan_before or \
            open(os.path.join(d, "usd-before.bin"), "rb").read() != plan_usd:
        _failure_quiet(d, "second dry run")
        return out.error("the unit changed since the plan: nothing was written; plan again", folder=d)
    os.replace(os.path.join(d, "full-before.bin"), os.path.join(d, "dry2-full-before.bin"))
    os.replace(os.path.join(d, "usd-before.bin"), os.path.join(d, "dry2-usd-before.bin"))

    out.step("write: erase, tail, sector 0 last, full read after (do not interrupt)")
    rc, log = run_openocd(out, d, False, addr, "openocd-write.txt")
    if rc:
        m = re.search(r"ERROR at step '([^']*)'", log)
        step = m.group(1) if m else None
        return _failure(out, d, "openocd-write.txt", serial, step in BEFORE_ERASE, step)
    rc, text = _quiet(regionflash.check_after, d, ref_usd=plan_usd)
    for line in text.splitlines():
        out.progress(line)
    same_before = open(os.path.join(d, "full-before.bin"), "rb").read() == plan_before
    out.progress(("PASS" if same_before else "FAIL") + " the write run's read before equals the plan's")
    if rc or not same_before:
        return _failure(out, d, "openocd-write.txt", serial, False, "check")
    after = open(os.path.join(d, "full-after.bin"), "rb").read()
    usd_after = open(os.path.join(d, "usd-after.bin"), "rb").read()
    st_after = units.boot_state(after, resources.known_bootloaders())
    folder, man = store.add_backup(serial, after, usd_after, st,
                                   extra={"state": st_after, "from_job": name,
                                          "reads": "the write's read after, equal to the expectation"})
    json.dump({"outcome": "PASS", "state_after": st_after, "backup": os.path.basename(folder)},
              open(os.path.join(d, "write.json"), "w"))
    out.info(f"the unit now shows {STATE_NAMES[st_after]} (state {st_after}); "
             f"the read after is saved as backup {os.path.basename(folder)}")
    out.info("next: switch the ESP32 off, power-cycle the keyboard, then 'a88 usb probe --go'")
    return out.result(True, f"{pl['job']} written and checked", state=st_after, backup=os.path.basename(folder),
                      after_sha256=units.sha(after)[:16])

"""a88: one engine for every flash action on the iCON Artist 88X
(research/FLASH-TOOL-PLAN.md). T1: skeleton and read-only actions; T2: the USB actions.

  a88 [global options] <group> <command> [options]

Global options:
  --json                 one JSON event per line (for the GUI)
  --home DIR             the unit store and runs (default %LOCALAPPDATA%\\a88)
  --emulate FLASH.bin    USB against the emulated unit (PC model; real USB and
                         J6 become unreachable)
  --mock-j6 STATE        J6 against the OpenOCD mock target (PC model; real USB
                         and J6 become unreachable)

Commands (T1 reads only; T2 USB actions need --go):
  units list                      units seen on USB, and those with backups
  usb ports                       the unit's MIDI ports and mode (sends nothing)
  usb watch [SECONDS]             log port changes (sends nothing)
  usb probe --go                  the version query (sends the 9-byte query)
  usb enter --go                  application -> update mode (through the enter request)
  usb leave --expect V --go       update mode -> application (end packet, no upload)
  usb flash IMAGE --go            install through the vendor protocol (stock, or ours)
  loader info|enter --go          our bootloader: slots, journal (enter: from the application)
  loader flash IMAGE [--raw] --go our bootloader: install into slot B, then the swap
  loader verify IMAGE --go        slot A against the image (CRC)
  loader reset --go               leave our update mode, start slot A
  loader swap-back --go           swap slot B's image back into slot A
  probe find [--all-subnets]      look for the ESP32 wireless DAP (hotspot clients, its network, dap.local)
  probe wiring                    the J6 wiring and power order
  probe esp ports                 ESP32 boards on USB (no port opened)
  probe esp info|backup --go      identify the ESP32 / read its whole flash (opening the port resets it)
  probe esp flash --go --unwired  the pinned probe firmware (v0.5.0), after a backup; read back
  probe esp restore B --go --unwired   a backup of this ESP32 written back
  probe hotspot status            the PC's mobile hotspot (read-only)
  probe hotspot setup|restore --go     set DAP / 12345678 / 2.4 GHz (saving yours) / put yours back
  j6 status  [--addr IP]          chip identity and protection status (reads only)
  j6 backup  [--addr IP]          two full reads + user system data, saved per unit
  j6 compare [--addr IP]          a fresh read against the unit's backup
  j6 import FLASH USD --serial S --taken STAMP   a full read made outside the tool (no device)
  j6 backups SERIAL               the unit's verified backups and the state each shows
  j6 moves SERIAL                 the state the newest backup shows and the J6 moves allowed from it
  j6 plan install|restore-stock [--from B] [--recover] --go [--wired]
                                  protection read, dry run, precheck (no write)
  j6 write PLAN --go [--wired]    the planned J6 write (SAFETY 20 standing lift: these two jobs);
                                  on the real probe only as 'a88 run j6 write ...' (detached)
  run <group> <command> ...       the same command, detached (survives the shell)
  runs                            list detached runs
  wait RUN_ID                     follow a detached run to its end
  dev pin                         developer: record the pinned hashes
  dev emulator FLASH PORT [--state F]  developer: serve an emulated unit (--emulate tcp://127.0.0.1:PORT)
"""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

WIRING = [
    "J6 (5 holes on the keyboard's main board) to the ESP32 DevKit V1:",
    "  hole 3 -> GND (connect this one first)",
    "  hole 4 -> D13 (SWDIO)",
    "  hole 5 -> D14 (SWCLK)",
    "  hole 1 -> D26 (reset) ONLY for J6 writes (plan/write); leave it off for backups and reads",
    "  hole 2 -> NOTHING, ever (it is the keyboard's 3.3 V)",
    "Order: power the keyboard first, then the ESP32; switch the ESP32 off before the keyboard;",
    "never leave the ESP32 wired to an unpowered keyboard; power-cycle the keyboard after a probe session.",
    "Check: 'a88 j6 status --addr IP' reads the chip ID only (and protection, UID); nothing is written.",
]


def build_parser():
    ap = argparse.ArgumentParser(prog="a88", add_help=True)
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--home")
    ap.add_argument("--emulate")
    ap.add_argument("--mock-j6")
    ap.add_argument("--mock-esp", help=argparse.SUPPRESS)
    ap.add_argument("--mock-net", help=argparse.SUPPRESS)
    ap.add_argument("--events-file", help=argparse.SUPPRESS)
    sub = ap.add_subparsers(dest="group", required=True)
    sub.add_parser("version")

    u = sub.add_parser("units").add_subparsers(dest="cmd", required=True)
    u.add_parser("list")

    usb = sub.add_parser("usb").add_subparsers(dest="cmd", required=True)
    usb.add_parser("ports")
    w = usb.add_parser("watch")
    w.add_argument("seconds", nargs="?", type=float, default=60)
    p = usb.add_parser("probe")
    p.add_argument("--go", action="store_true")
    for c in ("enter", "leave", "flash"):
        x = usb.add_parser(c)
        if c == "flash":
            x.add_argument("image")
        if c == "leave":
            x.add_argument("--expect", required=True, help="the version the application must report")
        x.add_argument("--go", action="store_true")

    ld = sub.add_parser("loader").add_subparsers(dest="cmd", required=True)
    for c in ("info", "enter", "flash", "verify", "reset", "swap-back"):
        x = ld.add_parser(c)
        if c in ("flash", "verify"):
            x.add_argument("image")
        if c == "flash":
            x.add_argument("--raw", action="store_true", help="a headerless image (stock, third-party)")
        x.add_argument("--go", action="store_true")

    pr = sub.add_parser("probe").add_subparsers(dest="cmd", required=True)
    pf = pr.add_parser("find")
    pf.add_argument("--all-subnets", action="store_true", help="also scan every local /24 network")
    pr.add_parser("wiring")
    pe = pr.add_parser("esp").add_subparsers(dest="esp_cmd", required=True)
    pe.add_parser("ports")
    for c in ("info", "backup", "flash", "restore"):
        x = pe.add_parser(c)
        if c == "restore":
            x.add_argument("backup")
        x.add_argument("--port")
        x.add_argument("--go", action="store_true")
        if c in ("flash", "restore"):
            x.add_argument("--unwired", action="store_true", help="the ESP32 is not wired to the keyboard's J6")
    ph = pr.add_parser("hotspot").add_subparsers(dest="hs_cmd", required=True)
    ph.add_parser("status")
    for c in ("setup", "restore"):
        ph.add_parser(c).add_argument("--go", action="store_true")

    j = sub.add_parser("j6").add_subparsers(dest="cmd", required=True)
    for c in ("status", "backup", "compare"):
        x = j.add_parser(c)
        x.add_argument("--addr")
    im = j.add_parser("import")
    im.add_argument("flash")
    im.add_argument("usd")
    im.add_argument("--serial", required=True)
    im.add_argument("--taken", required=True, help="when the read was made, YYYYmmdd-HHMMSS")
    im.add_argument("--note", default="")
    bl = j.add_parser("backups")
    bl.add_argument("serial")
    j.add_parser("moves").add_argument("serial")
    pl = j.add_parser("plan")
    pl.add_argument("job", choices=["install", "restore-stock"])
    pl.add_argument("--from", dest="from_name", help="restore-stock: the vendor-state backup to write back")
    pl.add_argument("--addr")
    pl.add_argument("--recover", action="store_true",
                    help="restore-stock straight from the state a failed write left (as UB-L9 F1/F2)")
    pl.add_argument("--wired", action="store_true", help="the bench is as the checklist says (real probe)")
    pl.add_argument("--go", action="store_true")
    wr = j.add_parser("write")
    wr.add_argument("plan")
    wr.add_argument("--addr")
    wr.add_argument("--wired", action="store_true", help="the bench is as the checklist says (real probe)")
    wr.add_argument("--go", action="store_true")

    r = sub.add_parser("run")
    r.add_argument("rest", nargs=argparse.REMAINDER)
    sub.add_parser("runs")
    wt = sub.add_parser("wait")
    wt.add_argument("run_id")
    wt.add_argument("--timeout", type=float)

    d = sub.add_parser("dev").add_subparsers(dest="cmd", required=True)
    d.add_parser("pin")
    es = d.add_parser("emulator")
    es.add_argument("flash")
    es.add_argument("port", type=int)
    es.add_argument("--state")
    return ap


def touches_device(a):
    """Commands that open the keyboard's USB, J6 (through the probe), the
    ESP32's serial port, or change the PC's hotspot: one at a time."""
    g, c = a.group, getattr(a, "cmd", None)
    if g == "usb":
        return c in ("probe", "enter", "leave", "flash")
    if g == "loader":
        return True
    if g == "j6":
        return c in ("status", "backup", "compare", "plan", "write")
    if g == "probe" and c == "esp":
        return a.esp_cmd in ("info", "backup", "flash", "restore")
    if g == "probe" and c == "hotspot":
        return a.hs_cmd in ("setup", "restore")
    return False


_LOCK = []


def device_lock(home, argv):
    """One device action at a time, across every a88 process of this store
    (the CLI, the GUI, detached runs). An OS byte-range lock on an open
    file: released by Windows when the holder exits, however it exits.
    Returns True, or the refusal text."""
    import json
    import msvcrt
    os.makedirs(home, exist_ok=True)
    path = os.path.join(home, "device.lock")
    f = open(path, "a+b")
    try:
        f.seek(0)
        msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
    except OSError:
        f.close()
        who = ""
        try:
            h = json.load(open(path + ".json"))
            who = f" (pid {h.get('pid')}: a88 {' '.join(h.get('argv', []))})"
        except (OSError, ValueError):
            pass
        return f"another device action is running{who}: wait for it to finish (a88 runs)"
    _LOCK.append(f)                                          # held until this process exits
    json.dump({"pid": os.getpid(), "argv": [x for x in argv if x != "--json"]}, open(path + ".json", "w"))
    return True


def global_args(a):
    g = ["--home", a.home] if a.home else []
    g += ["--emulate", a.emulate] if a.emulate else []
    g += ["--mock-j6", a.mock_j6] if a.mock_j6 else []
    g += ["--mock-esp", a.mock_esp] if a.mock_esp else []
    g += ["--mock-net", a.mock_net] if a.mock_net else []
    return g


def main(argv=None):
    a = build_parser().parse_args(argv)
    import hw
    hw.use_models(a.emulate, a.mock_j6, a.mock_esp, a.mock_net)   # first: a model run cannot reach hardware
    import events
    import units
    out = events.Out(a.json, log_file=a.events_file)
    store = units.Store(a.home)
    if hw.FROZEN:
        import resources
        try:
            resources.verify_bundle()                  # every bundled script, binary and image as pinned
        except Exception as e:  # noqa: BLE001
            return out.error(f"this installation is damaged or changed: {e}. Reinstall a88.")
        if a.group == "dev":
            return out.error("developer commands are not part of the end-user build")
    if touches_device(a):
        held = device_lock(store.home, argv if argv is not None else sys.argv[1:])
        if isinstance(held, str):
            return out.error(held)
    try:
        if a.group == "version":
            info = {"frozen": hw.FROZEN, "root": hw.ROOT}
            if hw.FROZEN:
                import a88_pins
                info.update(a88_pins.BUILD)
            out.info(", ".join(f"{k} {v}" for k, v in info.items()))
            return out.result(True, "a88 " + str(info.get("version", "source")), **info)
        if a.group == "units":
            seen = units.usb_serials() if hw.real_usb_allowed() else []
            stored = sorted(os.listdir(os.path.join(store.home, "units"))) \
                if os.path.isdir(os.path.join(store.home, "units")) else []
            for s in sorted(set(seen) | set(stored)):
                b = store.backups(s)
                out.info(f"{s}: {'on USB' if s in seen else 'not on USB'}; "
                         f"{len(b)} backup(s){', newest ' + os.path.basename(b[-1][0]) if b else ''}")
            return out.result(True, "units", on_usb=seen, with_backups=stored)
        if a.group == "usb":
            import usbops
            if a.cmd == "ports":
                return usbops.ports(out)
            if a.cmd == "watch":
                return usbops.watch(out, a.seconds)
            if a.cmd == "probe":
                return usbops.probe(out, store, a.go)
            return usbops.usbflash_command(out, store, "usb", a.cmd, a.go, image=getattr(a, "image", None),
                                           expect=getattr(a, "expect", None))
        if a.group == "loader":
            import usbops
            return usbops.usbflash_command(out, store, "loader", a.cmd, a.go, image=getattr(a, "image", None),
                                           raw=getattr(a, "raw", False))
        if a.group == "probe" and a.cmd == "find":
            import probe
            import netops
            if not hw.real_j6_allowed():
                return out.error("probe find needs the real network (not available in a model run)")
            # the hotspot's own client list first (MAC and IP, read-only), then the scan
            found, macs = [], {}
            for mac, ip in netops.probe_clients():
                if ip and probe._open(ip, probe.ELAPHURELINK_PORT, 1.0):
                    found.append(ip)
                    macs[ip] = mac
            nets = ["hotspot clients"]
            if not found:
                found, nets = probe.find(all_subnets=a.all_subnets)
            for ip in found:
                out.info(f"elaphureLink port open at {ip} (MAC {macs.get(ip) or probe.arp_mac(ip) or 'unknown'})")
            return out.result(bool(found), f"{len(found)} probe(s) found" if found else
                              "no probe found: is the ESP32 powered and on the hotspot? (a88 probe hotspot status)",
                              found=found, searched=nets, macs=macs)
        if a.group == "probe" and a.cmd == "wiring":
            for line in WIRING:
                out.info(line)
            return out.result(True, "wiring")
        if a.group == "probe" and a.cmd == "esp":
            import espops
            try:
                if a.esp_cmd == "ports":
                    found = espops.ports()
                    for p in found:
                        out.info(f"{p['device']}: {p['bridge']} ({p['desc']})")
                    return out.result(bool(found), f"{len(found)} ESP32 board(s) on USB", ports=found)
                if a.esp_cmd == "info":
                    return espops.info(out, a.port, a.go)
                if a.esp_cmd == "backup":
                    return espops.backup(out, store.home, a.port, a.go)
                if a.esp_cmd == "flash":
                    return espops.flash(out, store.home, a.port, a.go, a.unwired)
                if a.esp_cmd == "restore":
                    return espops.restore(out, store.home, a.backup, a.port, a.go, a.unwired)
            except espops.Refused as e:
                return out.error(f"refused: {e}")
        if a.group == "probe" and a.cmd == "hotspot":
            import netops
            if a.hs_cmd == "status":
                return netops.status(out)
            if a.hs_cmd == "setup":
                return netops.setup(out, store.home, a.go)
            return netops.restore(out, store.home, a.go)
        if a.group == "j6":
            import j6
            if a.cmd == "status":
                st = j6.status(out, a.addr)
                ok = st["chip_ok"] and bool(st.get("serial"))
                return out.result(ok, "status read", serial=st.get("serial"), protection_off=st["protection_off"])
            if a.cmd == "backup":
                return j6.backup(out, store, a.addr)
            if a.cmd == "compare":
                return j6.compare(out, store, a.addr)
            if a.cmd == "import":
                folder, man = store.import_backup(a.serial, open(a.flash, "rb").read(), open(a.usd, "rb").read(),
                                                  a.taken, os.path.abspath(a.flash), a.note)
                import resources
                state = units.boot_state(open(a.flash, "rb").read(), resources.known_bootloaders())
                out.info(f"imported as {os.path.basename(folder)}: state {state}, flash sha256 "
                         f"{man['flash_sha256'][:16]}")
                return out.result(True, f"imported for unit {a.serial}", folder=folder, state=state)
            if a.cmd == "backups":
                import resources
                known = resources.known_bootloaders()
                rows = []
                for folder, man, flash, usd in store.verified_backups(a.serial):
                    row = {"name": os.path.basename(folder), "state": units.boot_state(flash, known),
                           "flash_sha256": man["flash_sha256"][:16], "imported": bool(man.get("imported"))}
                    rows.append(row)
                    out.info(f"{row['name']}: state {row['state']}, {row['flash_sha256']}"
                             + (" (imported)" if row["imported"] else ""))
                return out.result(True, f"{len(rows)} verified backup(s)", backups=rows)
            if a.cmd == "moves":
                # the state the unit's newest backup shows and the J6 moves allowed from it
                # (FLASH-TOOL-PLAN section 4), from the engine's own rules; no device contact
                import j6write
                import resources
                known = resources.known_bootloaders()
                vb = store.verified_backups(a.serial)
                if not vb:
                    return out.result(True, f"unit {a.serial}: no backup yet; the first J6 action is a backup",
                                      state=None, moves=["backup"], vendor_backups=[], newest=None)
                state = units.boot_state(vb[-1][2], known)
                vendor = [{"name": os.path.basename(f), "imported": bool(m.get("imported")),
                           "flash_sha256": m["flash_sha256"][:16]} for f, m, fl, _ in vb
                          if units.boot_state(fl, known) == "V"]
                moves = ["backup"] + [j for j, frm in j6write.ALLOWED_FROM.items() if state in frm
                                      and (j != "restore-stock" or vendor)]
                failed = j6write.failed_job(store, a.serial)
                if failed:
                    moves.append("restore-stock --recover")
                out.info(f"unit {a.serial}: state {state} ({j6write.STATE_NAMES[state]}), newest backup "
                         f"{os.path.basename(vb[-1][0])}; moves: {', '.join(moves)}")
                return out.result(True, f"state {state}", state=state, state_name=j6write.STATE_NAMES[state],
                                  moves=moves, vendor_backups=vendor, newest=os.path.basename(vb[-1][0]),
                                  failed_write=os.path.basename(failed[0]) if failed else None)
            if a.cmd in ("plan", "write"):
                import j6write
                try:
                    if a.cmd == "plan":
                        return j6write.plan(out, store, a.job, a.addr, a.go, a.from_name, a.wired, a.recover)
                    return j6write.write(out, store, a.plan, a.addr, a.go, a.wired)
                except j6write.Refused as e:
                    return out.error(f"refused: {e}")
        if a.group == "run":
            import runner
            rest = [x for x in a.rest if x != "--"]
            if not rest or rest[0] in ("run", "runs", "wait", "dev"):
                return out.error("run takes an engine command, e.g. 'a88 run j6 backup --addr IP'")
            rid, d, pid = runner.start(store.home, global_args(a) + rest)
            return out.result(True, f"started detached run {rid} (pid {pid}); follow it with 'a88 wait {rid}'",
                              run_id=rid, pid=pid)
        if a.group == "runs":
            import runner
            rows = []
            for rid, args, code, state in runner.list_runs(store.home):
                rows.append({"run_id": rid, "args": args, "code": code, "state": state})
                text = {"running": "running", "lost": "ENDED WITHOUT A RECORD (crash or power loss: check the "
                                                      "unit before anything else)"}.get(state, f"exit {code}")
                out.info(f"{rid}: {' '.join(args)}: {text}", run_id=rid, args=args, code=code, state=state)
            return out.result(True, f"{len(rows)} run(s)", runs=rows,
                              running=[r["run_id"] for r in rows if r["state"] == "running"])
        if a.group == "wait":
            import runner
            code = runner.follow(store.home, a.run_id, out, a.timeout)
            if code == runner.LOST:
                return out.result(False, f"run {a.run_id} ENDED WITHOUT A RECORD (its process is gone: crash or "
                                  "power loss). Check the unit before anything else.", code=code, state="lost")
            return out.result(code == 0, f"run {a.run_id} " + ("still running" if code is None else f"exit {code}"),
                              code=code, state="running" if code is None else "finished")
        if a.group == "dev" and a.cmd == "emulator":
            import emuserver
            emuserver.serve(a.flash, a.port, a.state)
            return 0
        if a.group == "dev" and a.cmd == "pin":
            import resources
            pins = resources.pin()
            return out.result(True, "pinned", files=len(pins["files"]), images=len(pins["images"]))
    except Exception as e:  # noqa: BLE001 - every failure becomes one error event
        return out.error(f"{type(e).__name__}: {e}")
    return out.error("unknown command")


if __name__ == "__main__":
    if len(sys.argv) > 2 and sys.argv[1] == "_child":
        sys.path.insert(0, HERE)
        import runner
        sys.exit(runner.child_main(sys.argv[2], sys.argv[3:], main))
    sys.exit(main())

"""USB actions of the a88 engine, read-only part (T1): the ports, a port
watch, and the version query. research/FLASH-TOOL-PLAN.md section 2.1.

`ports` and `watch` send nothing. `probe` sends the 9-byte version query
(SAFETY 13/14: the reviewed query), so it needs --go like every command that
sends MIDI.
"""
import os

import hw
import units


def ports(out):
    if hw.MODE["usb"] == "emulated":
        t = hw.usb_transport(out.info)
        out.info(f"emulated unit: mode {t.mode}")
        return out.result(True, "ports (emulated unit)", mode=t.mode)
    if not hw.real_usb_allowed():
        hw._blocked()
    import winmm_transport as wt
    outs, ins = wt.port_names()
    try:
        unit = wt.find_unit()
    except wt.TransportError as e:
        return out.error(str(e))
    serials = units.usb_serials()
    if unit is None:
        return out.result(False, "no Artist 88X on USB", serials=serials)
    mode = "application (three port pairs)" if len(unit["out"]) == 3 else \
        "update mode (one port pair)" if len(unit["out"]) == 1 else f"{len(unit['out'])} port pairs"
    out.info(f"Artist 88X: {mode}; serial {', '.join(serials) or 'unknown'}")
    return out.result(True, "ports", mode=mode, serials=serials, names=sorted(unit["names"]))


def watch(out, seconds):
    if not hw.real_usb_allowed():
        return out.error("watch needs the real USB (not available in a model run)")
    import winmm_transport as wt
    wt.watch(seconds, lambda m: out.progress(m))
    return out.result(True, f"watched {seconds} s")


class _Lines:
    """stdout of usbflash, turned into progress events line by line."""
    def __init__(self, out):
        self.out, self.buf, self.lines = out, "", []

    def write(self, s):
        self.buf += s
        while "\n" in self.buf:
            line, self.buf = self.buf.split("\n", 1)
            line = line.rstrip()
            if line:
                text = line[9:] if len(line) > 9 and line[2] == ":" and line[5] == ":" else line
                self.lines.append(text)
                self.out.progress(text)

    def flush(self):
        pass


# The end-user set (plan 2.1). Developer-only (plan 2.2) are not reachable
# here: soak, loader-forget, --allow-no-writer.
USBFLASH_COMMANDS = {
    ("usb", "enter"): "enter", ("usb", "leave"): "leave", ("usb", "flash"): "flash",
    ("loader", "info"): "loader-info", ("loader", "enter"): "loader-enter", ("loader", "flash"): "loader-flash",
    ("loader", "verify"): "loader-verify", ("loader", "reset"): "loader-reset",
    ("loader", "swap-back"): "loader-swap-back",
}


def usbflash_command(out, store, group, cmd, go, image=None, raw=False, expect=None):
    """One usbflash command, unchanged, against the unit this run is bound
    to (the one real unit on USB, or the emulated unit)."""
    import contextlib
    name = USBFLASH_COMMANDS.get((group, cmd))
    if name is None:
        return out.error(f"{group} {cmd} is not an engine command")
    if not go:
        return out.error(f"{group} {cmd} sends MIDI to the keyboard: add --go")
    if image is not None and not os.path.isfile(image):
        return out.error(f"no such image file: {image}")
    if raw and name != "loader-flash":
        return out.error("--raw is only for loader flash")
    if hw.real_usb_allowed():
        serials = units.usb_serials()
        if len(serials) != 1:
            return out.error(f"exactly one Artist 88X must be connected (found {serials or 'none'})")
        serial = serials[0]
    elif hw.MODE["usb"] == "emulated":
        serial = "emulated"
    else:
        hw._blocked()
    import usbflash
    logs = os.path.join(store.unit_dir(serial), "usb-logs")
    os.makedirs(logs, exist_ok=True)
    usbflash.LOG_DIR = logs
    argv = [name] + ([image] if image else []) + (["--raw"] if raw else []) + \
        (["--expect", expect] if expect else []) + ["--go", "--journal", journal_path(store, serial)]
    out.step(f"{group} {cmd}" + (f" {os.path.basename(image)}" if image else ""), unit=serial)
    sink = _Lines(out)
    with contextlib.redirect_stdout(sink):
        rc = usbflash.main(argv)
    last = sink.lines[-1] if sink.lines else ""
    return out.result(rc == 0, f"{group} {cmd}: {'done' if rc == 0 else 'stopped'}", unit=serial, last=last)


def journal_path(store, serial):
    d = store.unit_dir(serial or "unknown")
    os.makedirs(d, exist_ok=True)
    return os.path.join(d, "usb-journal.json")


def probe(out, store, go):
    if not go:
        return out.error("probe sends the version query to the keyboard: add --go")
    from session import Session, Journal
    serial = None
    if hw.real_usb_allowed():
        serials = units.usb_serials()
        if len(serials) != 1:
            return out.error(f"exactly one Artist 88X must be connected (found {serials or 'none'})")
        serial = serials[0]
    t = hw.usb_transport(out.info)
    try:
        s = Session(t, Journal(journal_path(store, serial or "emulated")), log=out.progress)
        v = s.probe()
    finally:
        t.close()
    if v is None:
        return out.result(False, "no answer to the version query")
    text = "update mode (0.00)" if v == (0, 0, 0, 0) else f"{v[0]}.{v[1]}{v[2]}{v[3]}"
    return out.result(True, f"the unit reports {text}", version=list(v), serial=serial)

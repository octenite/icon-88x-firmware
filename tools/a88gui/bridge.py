"""The GUI's bridge to the a88 engine (T6, research/FLASH-TOOL-PLAN.md 7.9).

The GUI holds no flash logic. It runs the engine (a88.exe, or a88.py from a
checkout) as a separate process with --json and shows its events. The page
(JavaScript) can only name an action from ACTIONS, with parameters that are
checked here; this module builds every command line. There is no way to
pass a raw argument list from the page.

- read actions send nothing to a device (or only open a TCP connection,
  probe find): they run directly;
- device actions run DETACHED (a88 run ..., then a88 wait ...): a closed
  window does not stop them, and a restarted GUI attaches to them again;
- --go, --wired and --unwired are added only after the page has shown the
  engine's own refusal text (the same command without --go) and the user
  confirmed it, with the bench checklist where the engine needs one;
- file paths come only from the native file dialog (a token), never from
  the page.

Test mode: every engine command carries all four model flags (--emulate
tcp://..., --mock-j6, --mock-esp, --mock-net), so nothing can reach the
keyboard, J6, the ESP32 or the hotspot; the bridge refuses to start the
engine otherwise.
"""
import json
import os
import re
import subprocess
import sys
import threading
import time
import uuid

NOWIN = getattr(subprocess, "CREATE_NO_WINDOW", 0)

R_SERIAL = r"[0-9A-F]{12}"
R_ADDR = r"(?:[0-9]{1,3}\.){3}[0-9]{1,3}|[A-Za-z0-9.-]{1,64}"
R_PLAN = r"[0-9A-F]{12}/\d{8}-\d{6}-\d{3}-(?:install|restore-stock)"
R_BACKUP = r"\d{8}-\d{6}(?:-\d{3})?(?:-imported)?"
R_RUN = r"\d{8}-\d{6}-\d{3}"
R_PORT = r"COM\d{1,3}"


class Refused(Exception):
    pass


def _str(p, key, pattern, optional=False):
    v = p.get(key)
    if v in (None, "") and optional:
        return None
    if not isinstance(v, str) or not re.fullmatch(pattern, v):
        raise Refused(f"'{key}' is not valid")
    return v


def _bool(p, key):
    v = p.get(key, False)
    if not isinstance(v, bool):
        raise Refused(f"'{key}' must be true or false")
    return v


# name: (kind, argv builder, flags the confirm step may add)
#   kind "read": sends nothing to a device; runs directly, no confirmation
#   kind "device": runs detached; "go" lists the flags it needs after confirmation
ACTIONS = {
    "version": ("read", lambda p, b: ["version"], ()),
    "units_list": ("read", lambda p, b: ["units", "list"], ()),
    "usb_ports": ("read", lambda p, b: ["usb", "ports"], ()),
    "runs": ("read", lambda p, b: ["runs"], ()),
    "j6_backups": ("read", lambda p, b: ["j6", "backups", _str(p, "serial", R_SERIAL)], ()),
    "j6_moves": ("read", lambda p, b: ["j6", "moves", _str(p, "serial", R_SERIAL)], ()),
    "probe_wiring": ("read", lambda p, b: ["probe", "wiring"], ()),
    "probe_find": ("read", lambda p, b: ["probe", "find"], ()),
    "hotspot_status": ("read", lambda p, b: ["probe", "hotspot", "status"], ()),
    "esp_ports": ("read", lambda p, b: ["probe", "esp", "ports"], ()),
    "attach": ("read", lambda p, b: ["wait", _str(p, "run_id", R_RUN)], ()),

    "usb_probe": ("device", lambda p, b: ["usb", "probe"], ("go",)),
    "usb_enter": ("device", lambda p, b: ["usb", "enter"], ("go",)),
    "usb_leave": ("device", lambda p, b: ["usb", "leave", "--expect", _str(p, "expect", r"1\.0[67]")], ("go",)),
    "usb_flash": ("device", lambda p, b: ["usb", "flash", b._file(p, "image")], ("go",)),
    "loader_info": ("device", lambda p, b: ["loader", "info"], ("go",)),
    "loader_enter": ("device", lambda p, b: ["loader", "enter"], ("go",)),
    "loader_reset": ("device", lambda p, b: ["loader", "reset"], ("go",)),
    "loader_swap_back": ("device", lambda p, b: ["loader", "swap-back"], ("go",)),
    "loader_verify": ("device", lambda p, b: ["loader", "verify", b._file(p, "image")], ("go",)),
    "loader_flash": ("device", lambda p, b: ["loader", "flash", b._file(p, "image")]
                     + (["--raw"] if _bool(p, "raw") else []), ("go",)),
    "j6_status": ("device", lambda p, b: ["j6", "status"] + b._addr(p), ()),
    "j6_backup": ("device", lambda p, b: ["j6", "backup"] + b._addr(p), ()),
    "j6_compare": ("device", lambda p, b: ["j6", "compare"] + b._addr(p), ()),
    "j6_plan": ("device", lambda p, b: ["j6", "plan", _str(p, "job", r"install|restore-stock")]
                + (["--from", _str(p, "from", R_BACKUP)] if p.get("from") else [])
                + (["--recover"] if _bool(p, "recover") else []) + b._addr(p), ("go", "wired")),
    "j6_write": ("device", lambda p, b: ["j6", "write", _str(p, "plan", R_PLAN)] + b._addr(p), ("go", "wired")),
    "esp_info": ("device", lambda p, b: ["probe", "esp", "info"] + b._port(p), ("go",)),
    "esp_backup": ("device", lambda p, b: ["probe", "esp", "backup"] + b._port(p), ("go",)),
    "esp_flash": ("device", lambda p, b: ["probe", "esp", "flash"] + b._port(p), ("go", "unwired")),
    "hotspot_setup": ("device", lambda p, b: ["probe", "hotspot", "setup"], ("go",)),
    "hotspot_restore": ("device", lambda p, b: ["probe", "hotspot", "restore"], ("go",)),
}

CHECKLIST = {
    "wired": ["The keyboard was powered on before the ESP32.",
              "J6 holes 3 (GND), 4 (D13) and 5 (D14) are wired, and hole 1 (reset) to D26.",
              "J6 hole 2 is NOT wired.",
              "iMap is closed."],
    "unwired": ["The ESP32 is NOT wired to the keyboard's J6 (unplug the jumper wires)."],
}


def default_engine():
    """Frozen: a88.exe in the folder above the GUI's (the GUI lives in
    <install>/gui/); never through PATH. Source: a88.py of this checkout."""
    if getattr(sys, "frozen", False):
        exe = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(sys.executable))), "a88.exe")
        return [exe]
    here = os.path.dirname(os.path.abspath(__file__))
    return [sys.executable, "-I", os.path.join(here, "..", "a88", "a88.py")]


class Job:
    def __init__(self, jid, action, argv):
        self.id, self.action, self.argv = jid, action, argv
        self.events, self.done, self.code, self.run_id = [], False, None, None
        self.lock = threading.Lock()

    def add(self, ev):
        with self.lock:
            self.events.append(ev)


class Bridge:
    """Methods without a leading underscore are callable from the page."""

    def __init__(self, engine=None, models=None, test_mode=False, home=None):
        self._engine = engine or default_engine()
        self._models = dict(models or {})
        self._test = test_mode
        self._home = home
        self._jobs = {}
        self._files = {}
        self._window = None
        self._spawned = []                      # every engine argv (tests assert the model flags)
        if test_mode and not all(self._models.get(k) for k in ("emulate", "mock_j6", "mock_esp", "mock_net")):
            raise Refused("test mode needs all four PC models (emulate, mock_j6, mock_esp, mock_net)")

    # --- helpers (not callable from the page: leading underscore or used by ACTIONS) ---
    def _globals(self):
        g = ["--json"]
        if self._home:
            g += ["--home", self._home]
        for k, flag in (("emulate", "--emulate"), ("mock_j6", "--mock-j6"), ("mock_esp", "--mock-esp"),
                        ("mock_net", "--mock-net")):
            if self._models.get(k):
                g += [flag, self._models[k]]
        return g

    def _file(self, p, key):
        tok = p.get(key)
        if not isinstance(tok, str) or tok not in self._files:
            raise Refused("choose the image with the file dialog")
        return self._files[tok]

    def _addr(self, p):
        given = _str(p, "addr", R_ADDR, optional=True)        # always checked when given
        if self._models.get("mock_j6"):
            return []                                         # the mock target takes no address
        if not given:
            raise Refused("the probe's address is needed (Find the probe)")
        return ["--addr", given]

    def _port(self, p):
        v = _str(p, "port", R_PORT, optional=True)
        return ["--port", v] if v else []

    def _spawn(self, job, args):
        argv = self._engine + self._globals() + args
        if self._test:
            for flag in ("--emulate", "--mock-j6", "--mock-esp", "--mock-net"):
                if flag not in argv:
                    raise Refused(f"test mode: {flag} missing from {argv}")
        self._spawned.append(argv)
        proc = subprocess.Popen(argv, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8",
                                errors="replace", creationflags=NOWIN)
        for line in proc.stdout:
            line = line.strip()
            if not line:
                continue
            try:
                ev = json.loads(line)
            except ValueError:
                ev = {"kind": "progress", "msg": line}
            if not isinstance(ev, dict):
                continue
            job.add(ev)
        return proc.wait()

    def _run_job(self, job, args, detached):
        try:
            if not detached:
                job.code = self._spawn(job, args)
                return
            code = self._spawn(job, ["run"] + args)
            res = next((e for e in reversed(job.events) if e.get("kind") in ("result", "error")), {})
            job.run_id = res.get("run_id")
            if code != 0 or not job.run_id:
                job.code = code or 1
                return
            job.add({"kind": "info", "msg": f"running detached as {job.run_id}: it continues if this window closes"})
            job.code = self._spawn(job, ["wait", job.run_id])
        except Exception as e:  # noqa: BLE001
            job.add({"kind": "error", "msg": f"the GUI could not run the engine: {type(e).__name__}: {e}"})
            job.code = 1
        finally:
            job.done = True

    def _start_job(self, action, args, detached):
        jid = uuid.uuid4().hex[:12]
        job = Job(jid, action, args)
        self._jobs[jid] = job
        threading.Thread(target=self._run_job, args=(job, args, detached), daemon=True).start()
        return jid

    # --- the page's API --------------------------------------------------------
    def describe(self):
        """The actions, their kind and the checklist items each needs."""
        return {"actions": {k: {"kind": v[0], "flags": list(v[2])} for k, v in ACTIONS.items()},
                "checklists": CHECKLIST, "models": {k: bool(v) for k, v in self._models.items()},
                "test_mode": self._test, "smoke": bool(getattr(self, "_smoke", False))}

    def preview(self, action, params=None):
        """For a device action: the engine's own text for the command without
        --go (it stops before touching anything), and the checklist to
        confirm. Nothing is sent to a device."""
        try:
            kind, build, flags = ACTIONS[action]
            args = build(params or {}, self)
        except KeyError:
            return {"error": f"unknown action {action!r}"}
        except Refused as e:
            return {"error": str(e)}
        if kind != "device":
            return {"error": "not a device action"}
        text = ""
        if "go" in flags:
            argv = self._engine + self._globals() + args
            if self._test and not all(f in argv for f in ("--emulate", "--mock-j6", "--mock-esp", "--mock-net")):
                return {"error": "test mode: model flags missing"}
            self._spawned.append(argv)
            r = subprocess.run(argv, capture_output=True, text=True, encoding="utf-8", errors="replace",
                               creationflags=NOWIN, timeout=120)
            evs = [json.loads(x) for x in r.stdout.splitlines() if x.startswith("{")]
            last = next((e for e in reversed(evs) if e.get("kind") in ("error", "result")), {})
            text = last.get("msg", "")
        checklist = [item for f in flags if f in CHECKLIST for item in CHECKLIST[f]]
        return {"action": action, "engine_says": text, "checklist": checklist, "flags": list(flags)}

    def start(self, action, params=None, confirmed=None):
        """Start an action. Device actions that need --go must come with
        confirmed = {"go": true, ...} after preview(); the checklist flags
        (wired, unwired) must be confirmed too."""
        params = params or {}
        try:
            kind, build, flags = ACTIONS[action]
            args = build(params, self)
        except KeyError:
            return {"error": f"unknown action {action!r}"}
        except Refused as e:
            return {"error": str(e)}
        confirmed = confirmed or {}
        if not isinstance(confirmed, dict):
            return {"error": "confirmation must be an object"}
        if kind == "device":
            for f in flags:
                if confirmed.get(f) is not True:
                    return {"error": f"not confirmed: {f}"}
                args.append("--" + f)
        return {"job": self._start_job(action, args, kind == "device")}

    def attach(self, run_id):
        """Follow a detached run (after a GUI restart)."""
        try:
            args = ["wait", _str({"r": run_id}, "r", R_RUN)]
        except Refused as e:
            return {"error": str(e)}
        jid = self._start_job("attach", args, False)
        self._jobs[jid].run_id = run_id
        return {"job": jid}

    def poll(self, job_id, since=0):
        job = self._jobs.get(job_id)
        if job is None:
            return {"error": "no such job"}
        with job.lock:
            evs = job.events[int(since):]
        return {"events": evs, "next": int(since) + len(evs), "done": job.done, "code": job.code,
                "run_id": job.run_id}

    def pick_file(self, purpose="image"):
        """The native open dialog; the page gets a token and the file name."""
        if self._window is None:
            return {"error": "no window"}
        import webview
        paths = self._window.create_file_dialog(webview.FileDialog.OPEN, allow_multiple=False,
                                                file_types=("Firmware images (*.bin)", "All files (*.*)"))
        if not paths:
            return {"cancelled": True}
        tok = uuid.uuid4().hex
        self._files[tok] = paths[0]
        return {"token": tok, "name": os.path.basename(paths[0])}

    def active(self):
        return [j.id for j in self._jobs.values() if not j.done]

    def _register_file(self, path):
        """Tests: what the file dialog would return."""
        tok = uuid.uuid4().hex
        self._files[tok] = path
        return tok

    def _wait(self, jid, timeout=3600):
        t0 = time.time()
        while not self._jobs[jid].done and time.time() - t0 < timeout:
            time.sleep(0.1)
        return self._jobs[jid]

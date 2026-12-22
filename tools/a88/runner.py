"""Detached runs of the a88 engine (research/FLASH-TOOL-PLAN.md section 7,
H1).

Why: on 2026-12-19 (UB-L8, C3) two runs started with PowerShell's
Start-Process vanished together. Start-Process children stay inside the
job object of the shell that started them; when that shell's owner (the
agent process) restarts, the whole job goes. A process created through
WMI's Win32_Process.Create is made by the WMI service and belongs to no job
(checked 2026-12-19: Start-Process child "IN a job", WMI child "not in any
job"), so it survives the shell, the agent and the GUI that asked for it.

A run lives in <home>/runs/<id>/:
  cmd.json     the arguments
  events.jsonl the engine's events (as --json prints them)
  exit.json    {"code": n, "time": ...} once it has finished
The child keeps the PC awake while it runs.
"""
import datetime
import json
import os
import subprocess
import sys
import time

import hw

A88 = os.path.join(os.path.dirname(os.path.abspath(__file__)), "a88.py")
# True only inside a detached child (child_main): a real J6 write runs only
# there, so a closed window, a tool timeout or Ctrl+C cannot kill OpenOCD
# part way through an erase.
DETACHED = False


def runs_dir(home):
    return os.path.join(home, "runs")


def start(home, args):
    rid = datetime.datetime.now().strftime("%Y%m%d-%H%M%S-%f")[:-3]
    d = os.path.join(runs_dir(home), rid)
    os.makedirs(d)
    json.dump({"args": args, "started": datetime.datetime.now().isoformat()}, open(os.path.join(d, "cmd.json"), "w"))
    # a WMI child gets the user's default environment, not this process's:
    # the developer variables of a model run travel through the run folder
    dev = {k: os.environ[k] for k in ("A88_DEV_ROOT", "A88_DEV_PYTHON") if k in os.environ}
    if dev:
        json.dump(dev, open(os.path.join(d, "env.json"), "w"))
    me = [sys.executable] if hw.FROZEN else [sys.executable, "-I", A88]   # frozen: a88.exe itself
    cmdline = subprocess.list2cmdline(me + ["_child", d] + list(args))
    env = dict(os.environ, A88_CMD=cmdline, A88_CWD=hw.ROOT)
    # ShowWindow 0: the detached child's console stays hidden (its output goes to the run folder)
    ps = ("$si = New-CimInstance -ClassName Win32_ProcessStartup -ClientOnly -Property @{ ShowWindow = [uint16]0 }; "
          "$r = Invoke-CimMethod -ClassName Win32_Process -MethodName Create "
          "-Arguments @{ CommandLine = $env:A88_CMD; CurrentDirectory = $env:A88_CWD; ProcessStartupInformation = $si }; "
          "\"$($r.ReturnValue) $($r.ProcessId)\"")
    out = subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-Command", ps], env=env,
                         capture_output=True, text=True, timeout=60, creationflags=hw.NOWIN).stdout.split()
    if len(out) != 2 or out[0] != "0":
        raise RuntimeError(f"WMI process creation failed: {out}")
    json.dump({"pid": int(out[1])}, open(os.path.join(d, "pid.json"), "w"))
    return rid, d, int(out[1])


def child_main(run_dir, argv, main):
    """In the detached process: run `main(argv)` with events to the run
    folder; record the exit code."""
    import ctypes
    global DETACHED
    DETACHED = True
    ctypes.windll.kernel32.SetThreadExecutionState(0x80000001)   # ES_CONTINUOUS | ES_SYSTEM_REQUIRED
    code = 99
    try:
        envf = os.path.join(run_dir, "env.json")
        if os.path.exists(envf):
            os.environ.update({k: v for k, v in json.load(open(envf)).items()
                               if k in ("A88_DEV_ROOT", "A88_DEV_PYTHON")})
        log = open(os.path.join(run_dir, "console.txt"), "a", encoding="utf-8")
        sys.stdout = sys.stderr = log
        code = main(["--json", "--events-file", os.path.join(run_dir, "events.jsonl")] + list(argv))
    except BaseException as e:  # noqa: BLE001 - the exit record must be written whatever happened
        print(f"child crashed: {type(e).__name__}: {e}", flush=True)
        code = 98
    finally:
        json.dump({"code": code, "time": datetime.datetime.now().isoformat()},
                  open(os.path.join(run_dir, "exit.json"), "w"))
        ctypes.windll.kernel32.SetThreadExecutionState(0x80000000)
    return code


LOST = -1          # a run with no exit record whose process is gone (crash, power loss, killed)


def _alive(pid):
    """True if a process with this id exists and is a88 (or the Python
    running a88 from source)."""
    import ctypes
    from ctypes import wintypes
    k = ctypes.windll.kernel32
    h = k.OpenProcess(0x1000, False, int(pid))              # PROCESS_QUERY_LIMITED_INFORMATION
    if not h:
        return False
    try:
        code = wintypes.DWORD()
        if not k.GetExitCodeProcess(h, ctypes.byref(code)) or code.value != 259:     # STILL_ACTIVE
            return False
        buf, n = ctypes.create_unicode_buffer(1024), wintypes.DWORD(1024)
        if not k.QueryFullProcessImageNameW(h, 0, buf, ctypes.byref(n)):
            return True
        return os.path.basename(buf.value).lower() in ("a88.exe", "python.exe", "pythonw.exe")
    finally:
        k.CloseHandle(h)


def run_state(home, rid):
    """(code, state): code from exit.json; None while running; LOST if the
    run's process is gone without an exit record."""
    d = os.path.join(runs_dir(home), rid)
    ex = os.path.join(d, "exit.json")
    if os.path.exists(ex):
        return json.load(open(ex))["code"], "finished"
    p = os.path.join(d, "pid.json")
    if os.path.exists(p) and not _alive(json.load(open(p))["pid"]):
        if os.path.exists(ex):                                 # it finished just now
            return json.load(open(ex))["code"], "finished"
        return LOST, "lost"
    return None, "running"


def list_runs(home):
    d = runs_dir(home)
    out = []
    for rid in sorted(os.listdir(d)) if os.path.isdir(d) else []:
        try:
            cmd = json.load(open(os.path.join(d, rid, "cmd.json")))
        except (OSError, ValueError):
            continue
        code, state = run_state(home, rid)
        out.append((rid, cmd["args"], code, state))
    return out


def follow(home, rid, out, timeout=None):
    """Re-emits the run's events as they come (kinds and fields kept);
    returns its exit code, LOST if its process is gone without one, None on
    timeout."""
    d = os.path.join(runs_dir(home), rid)
    if not os.path.exists(os.path.join(d, "cmd.json")):
        raise FileNotFoundError(f"no run {rid}")
    ev, seen, t0 = os.path.join(d, "events.jsonl"), 0, time.time()
    while True:
        if os.path.exists(ev):
            lines = open(ev, encoding="utf-8").read().splitlines()
            for line in lines[seen:]:
                try:
                    out.replay(json.loads(line), rid)
                except ValueError:
                    break                                    # a line being written: read it next time
                seen += 1
        code, state = run_state(home, rid)
        if state != "running":
            if state == "finished" and os.path.exists(ev):  # the last lines written before exit.json
                lines = open(ev, encoding="utf-8").read().splitlines()
                for line in lines[seen:]:
                    out.replay(json.loads(line), rid)
            return code
        if timeout is not None and time.time() - t0 > timeout:
            return None
        time.sleep(0.5)

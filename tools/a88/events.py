"""Output of the a88 engine: plain text for a person, or one JSON object per
line (--json) for the GUI (research/FLASH-TOOL-PLAN.md section 3).

Kinds: info, step (a named stage starts), progress, warn, result (the end
of a command: ok true/false plus fields), error (the command stops)."""
import datetime
import json
import sys


class Out:
    def __init__(self, json_mode=False, stream=None, log_file=None):
        self.json_mode = json_mode
        self.stream = stream or sys.stdout
        self.log_file = log_file
        self.events = []

    def _emit(self, kind, msg, fields):
        ev = {"t": datetime.datetime.now().isoformat(timespec="milliseconds"), "kind": kind, "msg": msg}
        ev.update(fields)
        self.events.append(ev)
        if self.json_mode:
            line = json.dumps(ev, default=str)
        else:
            tag = {"info": "", "step": "== ", "progress": "   ", "warn": "WARNING: ", "result": "",
                   "error": "STOPPED: "}.get(kind, "")
            extra = "" if kind in ("info", "step", "progress") or not fields else \
                "  " + ", ".join(f"{k}={v}" for k, v in fields.items() if k != "ok")
            line = f"{ev['t'][11:19]} {tag}{msg}{extra}"
        print(line, file=self.stream, flush=True)
        if self.log_file:
            with open(self.log_file, "a", encoding="utf-8") as f:
                f.write(json.dumps(ev, default=str) + "\n")

    def info(self, msg, **f):
        self._emit("info", msg, f)

    def step(self, msg, **f):
        self._emit("step", msg, f)

    def progress(self, msg, **f):
        self._emit("progress", msg, f)

    def warn(self, msg, **f):
        self._emit("warn", msg, f)

    def result(self, ok, msg, **f):
        self._emit("result", msg, dict(ok=bool(ok), **f))
        return 0 if ok else 1

    def error(self, msg, **f):
        self._emit("error", msg, f)
        return 1

    def replay(self, ev, run_id):
        """A detached run's event, re-emitted as it was (kind and fields
        kept; marked with the run it came from). A replayed result or error
        is the run's, not this command's: it is renamed run_result /
        run_error so a reader never takes it for the end of `wait`."""
        kind = ev.get("kind", "info")
        kind = {"result": "run_result", "error": "run_error"}.get(kind, kind)
        if kind not in ("info", "step", "progress", "warn", "run_result", "run_error"):
            kind = "info"
        fields = {k: v for k, v in ev.items() if k not in ("t", "kind", "msg")}
        fields["run"] = run_id
        if kind in ("run_result", "run_error") and not self.json_mode:
            kind = "info" if kind == "run_result" else "warn"
        self._emit(kind, ev.get("msg", ""), fields)

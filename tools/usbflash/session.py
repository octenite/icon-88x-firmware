"""The uploader's state machine. All safety rules live here, not in a
runbook; the transport (WinMM on the PC, or the emulated bootloader in
tools/oracle/upload_check.py) only moves MIDI messages.

Rules (FINDINGS "Rules for our own tooling", SAFETY 20, M2-LOG):
 1. Stop at the first missing, wrong, extra or error (7F) acknowledgement.
    Never resend: a block whose acknowledgement was lost would be written
    twice and shift the rest of the image, and after a transport fault one
    stray byte stays in the bootloader's buffer. Recovery is always a power
    cycle and a whole new upload from the hello.
 2. The erase count is the protocol's fixed 0x70; no option changes it.
 3. Hellos first (no flash effect). Every hello must be acknowledged before
    the erase is sent, so a transport that cannot carry the stream fails
    while the old firmware is still intact.
 4. The end packet (which marks the application valid) is sent only when
    every block of this upload was acknowledged, in order, once.
 5. "Leave update mode" (end without an upload) only when the journal
    positively shows nothing was erased since the application was last seen
    answering its version (a missing or new journal is "unknown", which
    refuses). Seeing the application answer (probe, enter) records that.
 6. The journal is written, and flushed to disk, BEFORE each step that
    changes the unit, so a crash or a killed process never leaves the tool
    believing less happened than did.
 7. After the end packet, the unit must come back and report the version
    the image carries (1.06 stock, 1.07 rebuild); only then is the upload
    recorded as verified.
"""
import json
import os
import time

from protocol import (PREAMBLE, VERSION_QUERY, ENTER_UPDATE, HELLO, ERASE, DATA, END,
                      hello, erase, data, end, to_midi, parse_ack, parse_version)


class Aborted(Exception):
    def __init__(self, stage, detail, erased):
        super().__init__(f"{stage}: {detail}")
        self.stage, self.detail, self.erased = stage, detail, erased


class Journal:
    """One JSON file per unit; atomic replace, flushed before returning."""

    def __init__(self, path):
        self.path = path
        # None = unknown: nothing recorded yet, so "leave" is refused.
        self.state = {"erased_since_verified": None, "last_verified": None, "history": []}
        if os.path.exists(path):
            with open(path, "r", encoding="utf-8") as f:
                self.state = json.load(f)

    def record(self, event, **fields):
        entry = {"time": time.strftime("%Y-%m-%d %H:%M:%S"), "event": event}
        entry.update(fields)
        self.state["history"].append(entry)
        self.state["history"] = self.state["history"][-200:]
        tmp = self.path + ".tmp"
        os.makedirs(os.path.dirname(os.path.abspath(self.path)), exist_ok=True)
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(self.state, f, indent=1)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, self.path)

    def set(self, **fields):
        self.state.update(fields)


class Session:
    HELLO_TIMEOUT = 5.0      # iMap: 150 x ~33 ms
    ERASE_TIMEOUT = 15.0     # iMap waits ~5 s and ignores a timeout; we require the ack
    BLOCK_TIMEOUT = 10.0     # iMap: ~10 s for class 4 products
    VERSION_TIMEOUT = 3.0    # stock replies once per 100 main-loop passes: up to ~1.2 s
    REAPPEAR_TIMEOUT = 30.0  # iMap waits up to 30 s ("Found target!")

    def __init__(self, transport, journal, log=print, pace=0.0005):
        self.t = transport
        self.j = journal
        self.log = log
        self.pace = pace

    # --- small steps -------------------------------------------------------------
    def _send_packet(self, pkt, preamble):
        self.t.drain()
        self.t.send(to_midi(pkt, preamble), self.pace)

    def _ack(self, cmd, timeout, stage, erased):
        msgs = self.t.recv(timeout, until=lambda m: parse_ack(m) is not None)
        acks = [parse_ack(m) for m in msgs if parse_ack(m) is not None]
        other = [m.hex(" ") for m in msgs if parse_ack(m) is None]
        if not acks:
            raise Aborted(stage, f"no acknowledgement within {timeout} s"
                          + (f" (other input: {other[:4]})" if other else ""), erased)
        if len(acks) > 1:
            raise Aborted(stage, f"{len(acks)} acknowledgements for one packet: {acks}", erased)
        got_cmd, ok = acks[0]
        if got_cmd != cmd or not ok:
            raise Aborted(stage, f"acknowledgement {got_cmd:#04x} {'ok' if ok else 'ERROR (7F)'} "
                          f"for command {cmd:#04x}", erased)
        late = self.t.recv(0.05)
        if any(parse_ack(m) is not None for m in late):
            raise Aborted(stage, "an extra acknowledgement arrived", erased)

    def query_version(self):
        """(version tuple or None), in iMap's two steps (FINDINGS "How iMap
        drives an Artist X"): port 1 first, where the bootloader answers
        0.00; then the highest port, where the application answers (stock
        only takes the query on cable 2, and replies once per 100 main-loop
        passes)."""
        for port, timeout in (("first", 1.0), ("last", self.VERSION_TIMEOUT)):
            self.t.drain()
            self.t.send([PREAMBLE, VERSION_QUERY], self.pace, port=port)
            msgs = self.t.recv(timeout, until=lambda m: parse_version(m) is not None)
            for m in msgs:
                v = parse_version(m)
                if v is not None:
                    return v
        return None

    @staticmethod
    def vstr(v):
        return "no reply" if v is None else f"{v[0]}.{v[1]}{v[2]}{v[3]}"

    def _reappear(self, what):
        """Waits for the unit to leave and come back, then queries it. It is
        queried even if it was never seen leaving (a fast re-enumeration)."""
        seen = self.t.wait_reenumerated(self.REAPPEAR_TIMEOUT)
        if not seen:
            self.log(f"the unit was not seen leaving USB; querying it anyway ({what})")
        for _ in range(5):
            v = self.query_version()
            if v is not None:
                return v
        return None

    def _saw_application(self, v):
        """The application answered: whatever happened before, the flash now
        holds a running application, so nothing is erased since this point."""
        if v is not None and v != (0, 0, 0, 0):
            if self.j.state.get("erased_since_verified") is not False or self.j.state.get("last_verified") != self.vstr(v):
                self.j.set(erased_since_verified=False, last_verified=self.vstr(v))
                self.j.record("application seen running", version=self.vstr(v))

    # --- operations ------------------------------------------------------------------
    def probe(self):
        v = self.query_version()
        self.log(f"version: {self.vstr(v)}" + (" (update mode)" if v == (0, 0, 0, 0) else ""))
        self._saw_application(v)
        return v

    def enter_update(self):
        """From the application into the bootloader. Nothing is erased."""
        v = self.query_version()
        if v is None:
            raise Aborted("enter", "the unit does not answer the version query", False)
        if v == (0, 0, 0, 0):
            self.log("already in update mode")
            return v
        self._saw_application(v)
        self.log(f"application {self.vstr(v)}: sending the enter-update request")
        self.j.record("enter-update requested", from_version=self.vstr(v))
        self.t.send([PREAMBLE, ENTER_UPDATE], self.pace, port="last")
        v2 = self._reappear("bootloader")
        if v2 != (0, 0, 0, 0):
            raise Aborted("enter", f"after the request the unit reports {self.vstr(v2)}, not update mode", False)
        self.j.record("in update mode")
        self.log("in update mode (0.00)")
        return v2

    def leave_update(self, expect):
        """End packet without an upload: only if nothing was erased since the
        last verified boot (rule 5)."""
        state = self.j.state.get("erased_since_verified")
        if state is not False:
            why = ("the journal records an erase since the application last ran" if state
                   else "the journal has no record of the application running since its last erase "
                        "(new or missing journal): the flash is not known to be intact")
            raise Aborted("leave", f"{why}, so the end packet is refused. Upload a complete image instead",
                          state is not False)
        v = self.query_version()
        if v != (0, 0, 0, 0):
            raise Aborted("leave", f"the unit is not in update mode ({self.vstr(v)})", False)
        self._send_packet(hello(), True)
        self._ack(HELLO, self.HELLO_TIMEOUT, "leave: hello", False)
        self.j.record("end sent (leave update mode, nothing erased)")
        self._send_packet(end(), True)
        v2 = self._reappear("application")
        if v2 != expect:
            raise Aborted("leave", f"after the end packet the unit reports {self.vstr(v2)}, "
                          f"expected {self.vstr(expect)}", False)
        self.j.set(last_verified=self.vstr(v2))
        self.j.record("verified after leave", version=self.vstr(v2))
        self.log(f"back in the application: {self.vstr(v2)}")
        return v2

    def soak(self, n):
        """n hellos, each acknowledged. No flash effect."""
        erased = self.j.state.get("erased_since_verified") is not False
        for i in range(n):
            self._send_packet(hello(), True)
            self._ack(HELLO, self.HELLO_TIMEOUT, f"hello {i + 1}/{n}", erased)
            if (i + 1) % 500 == 0 and i + 1 < n:
                self.log(f"hello soak: {i + 1}/{n} acknowledged")
        self.j.record("hello soak passed", hellos=n)
        self.log(f"hello soak: {n}/{n} acknowledged")

    def upload(self, image, soak=64, progress=None):
        """The whole upload. The unit must already be in update mode."""
        v = self.query_version()
        if v != (0, 0, 0, 0):
            raise Aborted("upload", f"the unit is not in update mode ({self.vstr(v)})",
                          self.j.state.get("erased_since_verified") is not False)
        self.soak(soak)
        # Rule 6: recorded before the erase is sent.
        self.j.set(erased_since_verified=True)
        self.j.record("erase sent", image=image.label, sha256=image.sha256, blocks=len(image.blocks))
        self._send_packet(erase(), True)
        self._ack(ERASE, self.ERASE_TIMEOUT, "erase", True)
        self.log(f"erased; sending {len(image.blocks)} blocks")
        for n, chunk in enumerate(image.blocks, start=1):
            self._send_packet(data(n, chunk), False)
            self._ack(DATA, self.BLOCK_TIMEOUT, f"block {n}/{len(image.blocks)}", True)
            if n % 16 == 0 or n == len(image.blocks):
                self.j.record("blocks acknowledged", upto=n)
            if progress:
                progress(n, len(image.blocks))
        # Rule 4: every block acknowledged exactly once, in order.
        self.j.record("end sent", blocks=len(image.blocks))
        self._send_packet(end(), True)
        expect = image.expected_version()
        v2 = self._reappear("application")
        if v2 != expect:
            raise Aborted("verify", f"after the upload the unit reports {self.vstr(v2)}, "
                          f"expected {self.vstr(expect)}", True)
        self.j.set(erased_since_verified=False, last_verified=self.vstr(v2), last_image=image.sha256)
        self.j.record("verified after upload", version=self.vstr(v2), sha256=image.sha256)
        self.log(f"upload verified: the unit reports {self.vstr(v2)}")
        return v2

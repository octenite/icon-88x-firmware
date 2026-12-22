"""The emulated keyboard as a local server, for the a88 engine's tests and
for GUI development (research/FLASH-TOOL-PLAN.md T2). One emulated unit
(tools/oracle EmuTransport: the real bootloader and firmware in Unicorn,
with the flash model) lives across engine commands, as a real keyboard
does: update mode entered by one command is still there for the next.

  python -I tools/a88/emuserver.py FLASH.bin PORT [--state OUT.bin]

The engine connects with `--emulate tcp://127.0.0.1:PORT`. Only 127.0.0.1;
the auth key is fixed and local (this serves a PC model, never hardware).

Remote methods: send, recv (time-sliced; the engine applies its filter on
its side), drain, wait_reenumerated, mode, save, power_cycle(buttons), and
violations (every flash operation outside the slots, the journal and the
flag page, over every boot of this server's life).
"""
import os
import sys
from multiprocessing.managers import BaseManager

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import hw  # noqa: E402,F401  (paths)

AUTHKEY = b"a88-emulated-unit"


class Unit:
    def __init__(self, flash, state=None):
        import ub_gate as g
        self.g = g
        g.track_transport_boots()
        self.state = state
        self.t = g.EmuTransport(flash, allowed=g.ALLOWED)

    def send(self, msgs, pace=0, port="first"):
        return self.t.send(msgs, pace, port=port)

    def recv(self, timeout):
        return self.t.recv(timeout)

    def drain(self):
        return self.t.drain()

    def wait_reenumerated(self, timeout):
        return self.t.wait_reenumerated(timeout)

    def mode(self):
        return self.t.mode

    def flash(self):
        return self.t.snapshot_flash()

    def save(self):
        if self.state:
            open(self.state, "wb").write(self.t.snapshot_flash())
        return self.state

    def power_cycle(self, buttons=()):
        """Power off and on: RAM is lost, the flash stays (as the unit)."""
        flash = self.t.snapshot_flash()
        self.t = self.g.EmuTransport(flash, allowed=self.g.ALLOWED, buttons=tuple(buttons))
        return self.t.mode

    def violations(self):
        r = self.g.Result()
        self.g.limits_over_all_boots(r)
        return [] if not r.failed else r.lines[-3:]


class _Manager(BaseManager):
    pass


def serve(flash_path, port, state=None):
    unit = Unit(open(flash_path, "rb").read(), state)
    _Manager.register("unit", callable=lambda: unit)
    m = _Manager(address=("127.0.0.1", port), authkey=AUTHKEY)
    s = m.get_server()
    print(f"emulated unit on 127.0.0.1:{port}, mode {unit.mode()}", flush=True)
    s.serve_forever()


def connect(port):
    _Manager.register("unit")
    m = _Manager(address=("127.0.0.1", port), authkey=AUTHKEY)
    m.connect()
    return m.unit()


class Client:
    """The transport interface usbflash uses (send, recv, drain,
    wait_reenumerated, close) over the server. recv's `until` filter runs
    here: the server is asked in short slices."""
    SLICE = 0.05

    def __init__(self, port):
        self.u = connect(port)

    def send(self, msgs, pace=0, port="first"):
        return self.u.send(list(msgs), pace, port)

    def recv(self, timeout, until=None):
        got, spent = [], 0.0
        while spent < timeout:
            got += self.u.recv(min(self.SLICE, timeout - spent))
            spent += self.SLICE
            if until and any(until(m) for m in got):
                got += self.u.recv(0.005)
                break
        return got

    def drain(self):
        return self.u.drain()

    def wait_reenumerated(self, timeout):
        return self.u.wait_reenumerated(timeout)

    @property
    def mode(self):
        return self.u.mode()

    def close(self):
        pass


if __name__ == "__main__":
    a = sys.argv[1:]
    state = a[a.index("--state") + 1] if "--state" in a else None
    serve(a[0], int(a[1]), state)

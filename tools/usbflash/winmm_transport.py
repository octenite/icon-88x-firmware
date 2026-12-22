"""The uploader's transport on Windows: WinMM through ctypes, nothing to
install. Same interface as tools/oracle/emu_transport.py.

Safety in this layer:
- Exactly one Artist 88X must be connected. Any other port whose name
  mentions "Artist 88X" but is not one of this unit's (for example a second
  unit, "2- iCON Artist 88X") is refused, so messages cannot reach the wrong
  device.
- iMap must not be running (it may send end packets of its own: FINDINGS
  "When iMap sends a stand-alone end packet").
- Ports are found by name every time, because the application has three
  ports and the bootloader one, and Windows renumbers them across a reset.
- Messages are sent one per call (midiOutShortMsg), paced, as iMap does.
  How Windows packs them into USB transfers is not under our control; the
  hello soak (session.py rule 3) is what proves it carries the stream.
"""
import ctypes
import ctypes.wintypes as wt
import queue
import re
import subprocess
import time

winmm = ctypes.WinDLL("winmm")

NAME = "iCON Artist 88X"
# "iCON Artist 88X", "MIDIOUT2 (iCON Artist 88X)", and the same with the
# "N- " prefix WinMM adds when it numbers device instances that share a name
# ("2- iCON Artist 88X", "MIDIOUT2 (2- iCON Artist 88X)"). The bootloader
# reports the same VID, PID, serial and product string as the application
# (emulated 2026-12-16), so Windows should keep the same instance; the prefix
# form is accepted in case it does not, as long as only ONE instance exists.
PORT_RE = re.compile(r"^(?:MIDI(?:OUT|IN)(\d+) \()?(?:(\d+)- )?" + re.escape(NAME) + r"\)?$")

CALLBACK_FUNCTION = 0x00030000
MIM_DATA, MIM_LONGDATA = 0x3C3, 0x3C4
MHDR_DONE = 0x00000001
SYSEX_BUF = 256
SYSEX_BUFS = 8


class MIDIOUTCAPSW(ctypes.Structure):
    _fields_ = [("wMid", wt.WORD), ("wPid", wt.WORD), ("vDriverVersion", wt.UINT),
                ("szPname", wt.WCHAR * 32), ("wTechnology", wt.WORD), ("wVoices", wt.WORD),
                ("wNotes", wt.WORD), ("wChannelMask", wt.WORD), ("dwSupport", wt.DWORD)]


class MIDIINCAPSW(ctypes.Structure):
    _fields_ = [("wMid", wt.WORD), ("wPid", wt.WORD), ("vDriverVersion", wt.UINT),
                ("szPname", wt.WCHAR * 32), ("dwSupport", wt.DWORD)]


class MIDIHDR(ctypes.Structure):
    pass


MIDIHDR._fields_ = [("lpData", ctypes.c_void_p), ("dwBufferLength", wt.DWORD),
                    ("dwBytesRecorded", wt.DWORD), ("dwUser", ctypes.c_size_t),
                    ("dwFlags", wt.DWORD), ("lpNext", ctypes.c_void_p),
                    ("reserved", ctypes.c_size_t), ("dwOffset", wt.DWORD),
                    ("dwReserved", ctypes.c_size_t * 8)]

MidiInProc = ctypes.WINFUNCTYPE(None, ctypes.c_void_p, wt.UINT, ctypes.c_size_t,
                                ctypes.c_size_t, ctypes.c_size_t)


class TransportError(Exception):
    pass


def _names():
    outs, ins = [], []
    for i in range(winmm.midiOutGetNumDevs()):
        c = MIDIOUTCAPSW()
        if winmm.midiOutGetDevCapsW(ctypes.c_size_t(i), ctypes.byref(c), ctypes.sizeof(c)) == 0:
            outs.append((i, c.szPname))
    for i in range(winmm.midiInGetNumDevs()):
        c = MIDIINCAPSW()
        if winmm.midiInGetDevCapsW(ctypes.c_size_t(i), ctypes.byref(c), ctypes.sizeof(c)) == 0:
            ins.append((i, c.szPname))
    return outs, ins


def port_names():
    """Every WinMM port name, for logging (read-only)."""
    outs, ins = _names()
    return [n for _, n in outs], [n for _, n in ins]


def find_unit():
    """{"out": {port: id}, "in": {port: id}, "names": [...]} for the one
    connected unit, or None if absent. Raises TransportError if more than one
    instance, an unrecognised Artist 88X port, or an incomplete set."""
    outs, ins = _names()
    unit = {"out": {}, "in": {}, "names": []}
    instances = set()
    for kind, lst in (("out", outs), ("in", ins)):
        for dev_id, name in lst:
            m = PORT_RE.match(name)
            if m:
                port = int(m.group(1) or 1)
                instances.add(m.group(2))
                if port in unit[kind]:
                    raise TransportError(f"two {kind}put ports named like port {port} of {NAME}: "
                                         "more than one unit connected?")
                unit[kind][port] = dev_id
                unit["names"].append(name)
            elif "artist 88x" in name.lower():
                raise TransportError(f"unexpected port {name!r}: another Artist 88X connected? "
                                     "Connect only the one unit")
    if not unit["out"] and not unit["in"]:
        return None
    if len(instances) > 1:
        raise TransportError(f"more than one {NAME} instance: {sorted(unit['names'])}")
    if 1 not in unit["out"] or 1 not in unit["in"] or set(unit["out"]) != set(unit["in"]):
        raise TransportError(f"incomplete port set for {NAME}: {sorted(unit['names'])}")
    return unit


def port_names_has_unit():
    """True if any port name mentions the unit (even an incomplete set)."""
    outs, ins = port_names()
    return any("artist 88x" in n.lower() for n in outs + ins)


def unit_or_none():
    """find_unit, with a half-arrived or ambiguous set read as "not ready"."""
    try:
        return find_unit()
    except TransportError:
        return None


def watch(seconds, log):
    """Read-only: log every change of the WinMM port list for `seconds`."""
    last = None
    end = time.perf_counter() + seconds
    while time.perf_counter() < end:
        now = port_names()
        if now != last:
            log(f"ports: out {now[0]} | in {now[1]}")
            last = now
        time.sleep(0.1)


def imap_running():
    out = subprocess.run(["tasklist", "/FO", "CSV", "/NH"], capture_output=True, text=True).stdout
    return [line.split(",")[0].strip('"') for line in out.splitlines() if "imap" in line.lower()]


class WinmmTransport:
    def __init__(self, log=print):
        self.log = log
        running = imap_running()
        if running:
            raise TransportError(f"iMap is running ({running}); close it first")
        self.q = queue.Queue()
        self.outs = {}
        self.ins = {}
        self.bufs = []
        self._cb = MidiInProc(self._callback)
        self._open()

    # --- ports ---------------------------------------------------------------------
    def _open(self):
        unit = find_unit()
        if unit is None:
            raise TransportError(f"{NAME} not found")
        self.unit = unit
        self.log(f"ports: {sorted(unit['names'])}")
        for port, dev in unit["out"].items():
            h = ctypes.c_void_p()
            rc = winmm.midiOutOpen(ctypes.byref(h), ctypes.c_uint(dev), None, None, 0)
            if rc:
                self.close()
                raise TransportError(f"midiOutOpen port {port} failed ({rc}); is another program using it?")
            self.outs[port] = h
        for port, dev in unit["in"].items():
            h = ctypes.c_void_p()
            rc = winmm.midiInOpen(ctypes.byref(h), ctypes.c_uint(dev), self._cb,
                                  ctypes.c_size_t(port), CALLBACK_FUNCTION)
            if rc:
                self.close()
                raise TransportError(f"midiInOpen port {port} failed ({rc})")
            self.ins[port] = h
            for _ in range(SYSEX_BUFS):
                self._add_buffer(h)
            winmm.midiInStart(h)
        self.log(f"ports open: out {sorted(self.outs)}, in {sorted(self.ins)}")

    def _add_buffer(self, h):
        data = ctypes.create_string_buffer(SYSEX_BUF)
        hdr = MIDIHDR()
        hdr.lpData = ctypes.cast(data, ctypes.c_void_p)
        hdr.dwBufferLength = SYSEX_BUF
        hdr.dwFlags = 0
        winmm.midiInPrepareHeader(h, ctypes.byref(hdr), ctypes.sizeof(hdr))
        winmm.midiInAddBuffer(h, ctypes.byref(hdr), ctypes.sizeof(hdr))
        self.bufs.append((h, hdr, data))

    def _callback(self, h, msg, inst, p1, p2):
        # Runs on a WinMM thread: only queue data here.
        if msg == MIM_DATA:
            st, d1, d2 = p1 & 0xFF, (p1 >> 8) & 0xFF, (p1 >> 16) & 0xFF
            n = 2 if st >> 4 in (0xC, 0xD) else 3
            self.q.put(("short", bytes([st, d1, d2][:n])))
        elif msg == MIM_LONGDATA:
            hdr = MIDIHDR.from_address(p1)
            if hdr.dwBytesRecorded:
                self.q.put(("long", ctypes.string_at(hdr.lpData, hdr.dwBytesRecorded)))
            self.q.put(("requeue", p1))

    def _requeue(self, addr):
        for h, hdr, data in self.bufs:
            if ctypes.addressof(hdr) == addr:
                hdr.dwFlags &= ~MHDR_DONE
                hdr.dwBytesRecorded = 0
                winmm.midiInAddBuffer(h, ctypes.byref(hdr), ctypes.sizeof(hdr))
                return

    def close(self):
        for h in self.ins.values():
            winmm.midiInStop(h)
            winmm.midiInReset(h)
        for h, hdr, _ in self.bufs:
            winmm.midiInUnprepareHeader(h, ctypes.byref(hdr), ctypes.sizeof(hdr))
        for h in self.ins.values():
            winmm.midiInClose(h)
        for h in self.outs.values():
            winmm.midiOutReset(h)
            winmm.midiOutClose(h)
        self.ins, self.outs, self.bufs = {}, {}, []

    def ports(self):
        return max(self.outs) if self.outs else 0

    # --- interface ---------------------------------------------------------------------
    def send(self, msgs, pace=0.0005, port="first"):
        p = 1 if port == "first" else max(self.outs)
        h = self.outs[p]
        for m in msgs:
            m = bytes(m)
            if m[0] == 0xF0:
                buf = ctypes.create_string_buffer(m, len(m))
                hdr = MIDIHDR()
                hdr.lpData = ctypes.cast(buf, ctypes.c_void_p)
                hdr.dwBufferLength = len(m)
                winmm.midiOutPrepareHeader(h, ctypes.byref(hdr), ctypes.sizeof(hdr))
                rc = winmm.midiOutLongMsg(h, ctypes.byref(hdr), ctypes.sizeof(hdr))
                t = time.perf_counter()
                while not hdr.dwFlags & MHDR_DONE and time.perf_counter() - t < 2.0:
                    time.sleep(0.001)
                winmm.midiOutUnprepareHeader(h, ctypes.byref(hdr), ctypes.sizeof(hdr))
            else:
                rc = winmm.midiOutShortMsg(h, ctypes.c_uint32(m[0] | m[1] << 8 | (m[2] if len(m) > 2 else 0) << 16))
            if rc:
                raise TransportError(f"send failed ({rc}) on port {p}")
            if pace:
                end = time.perf_counter() + pace
                while time.perf_counter() < end:
                    pass

    def recv(self, timeout, until=None):
        got = []
        end = time.perf_counter() + timeout
        while True:
            left = end - time.perf_counter()
            try:
                kind, v = self.q.get(timeout=max(0.0, min(left, 0.05)))
            except queue.Empty:
                if left <= 0:
                    break
                continue
            if kind == "requeue":
                self._requeue(v)
                continue
            got.append(v)
            if until and until(v):
                end = min(end, time.perf_counter() + 0.05)     # collect stragglers briefly
        return got

    def drain(self):
        self.recv(0.02)

    def _stable_unit(self, until):
        """The same complete port set on three polls 0.5 s apart, or None."""
        prev, same = None, 0
        while time.perf_counter() < until:
            u = unit_or_none()
            key = None if u is None else (tuple(sorted(u["out"].items())), tuple(sorted(u["in"].items())))
            if key is not None and key == prev:
                same += 1
                if same >= 2:
                    return u
            else:
                same = 0
            prev = key
            time.sleep(0.5)
        return None

    def wait_reenumerated(self, timeout):
        """Closes the ports, waits until the unit has left and come back with
        a stable, complete port set, reopens. Returns True if it was seen to
        leave; False otherwise (the ports are reopened all the same if the
        unit is there, and the caller queries it anyway). Ports arriving one
        at a time read as "not ready", never as an error."""
        self.close()
        end = time.perf_counter() + timeout
        gone = False
        while time.perf_counter() < end:
            if unit_or_none() is None and not port_names_has_unit():
                gone = True
            elif gone:
                if self._stable_unit(end + 10):
                    self._open()
                    return True
            time.sleep(0.1)
        if self._stable_unit(time.perf_counter() + 5):
            self._open()
        return False

"""Host side of our loader's upload protocol v2 (research/BOOTLOADER-PLAN.md
8.2; the device side is rebuild/boot/proto.c, whose header comment is the
specification). Pure encode/decode plus a session over any transport with
send(msgs, port=) and recv(timeout, until=) (winmm_transport.py on the PC,
tools/oracle/emu_transport.py in emulation). No device access by itself.

Frame: F0 1D 03 20 29 7E <body packed 7-in-8> F7
Request body: cmd, seq, args..., CRC-32 (LE, zlib) of cmd..args
Reply body:   cmd|0x40, seq, status, results..., CRC-32
"""
import struct
import zlib

PREFIX = bytes([0xF0, 0x1D, 0x03, 0x20, 0x29, 0x7E])
IDENTIFY, BEGIN, DATA, STATUS, COMMIT, ABORT, READ_CRC, RESET, ENTER = 1, 2, 3, 4, 5, 6, 7, 8, 0x10
SWAP_BACK, FORGET = 0x09, 0x0A          # protocol 3: the unified bootloader
BEGIN_RAW = 0x01                        # BEGIN flag: a headerless image (protocol 3)
SLOT_VERDICTS = {0: "runs (header)", 1: "runs (record)", 2: "runs (no record)", 3: "bad header",
                 4: "record mismatch (FORGET to clear)", 5: "empty"}
MAX_DATA = 256
STATUS_NAMES = {0: "ok", 1: "bad frame", 2: "unknown command", 3: "bad arguments", 4: "wrong state",
                5: "out of range", 6: "gap", 7: "mismatch", 8: "flash error", 9: "supply low",
                10: "image refused", 11: "image CRC"}
IMAGE_STATUS = {0: "ok", 1: "no image", 2: "bad header", 3: "bad length", 4: "bad link address",
                5: "bad vectors", 6: "bad CRC"}
SLOT_A, SLOT_B, LOADER = 0, 1, 2


class V2Error(Exception):
    def __init__(self, what, status=None):
        super().__init__(what if status is None else f"{what}: {STATUS_NAMES.get(status, status)}")
        self.status = status


def pack7(data):
    out = bytearray()
    for i in range(0, len(data), 7):
        chunk = data[i:i + 7]
        out.append(sum(((b >> 7) & 1) << j for j, b in enumerate(chunk)))
        out += bytes(b & 0x7F for b in chunk)
    return bytes(out)


def unpack7(data):
    out = bytearray()
    i = 0
    while i < len(data):
        top = data[i]
        i += 1
        chunk = data[i:i + 7]
        if top & 0x80 or not chunk or top >> len(chunk) or any(b & 0x80 for b in chunk):
            raise V2Error("bad 7-bit packing")
        out += bytes(b | ((top >> j) & 1) << 7 for j, b in enumerate(chunk))
        i += len(chunk)
    return bytes(out)


def build(cmd, seq, args=b""):
    raw = bytes([cmd, seq & 0xFF]) + bytes(args)
    raw += struct.pack("<I", zlib.crc32(raw) & 0xFFFFFFFF)
    return PREFIX + pack7(raw) + b"\xF7"


ENTER_FRAME = build(ENTER, 0)


def parse_reply(msg):
    """(cmd, seq, status, results) for a v2 reply, or None if msg is not one."""
    if not msg.startswith(PREFIX) or msg[-1:] != b"\xF7":
        return None
    raw = unpack7(msg[len(PREFIX):-1])
    if len(raw) < 7 or zlib.crc32(raw[:-4]) & 0xFFFFFFFF != struct.unpack("<I", raw[-4:])[0]:
        raise V2Error("reply CRC wrong")
    if not raw[0] & 0x40:
        return None
    return raw[0] & ~0x40, raw[1], raw[2], raw[3:-4]


def parse_identify(res):
    ver = res[0:4]
    proto, max_data, slot_size = res[4], struct.unpack_from("<H", res, 5)[0], struct.unpack_from("<I", res, 7)[0]

    def slot(off):
        st, ln, crc = res[off], *struct.unpack_from("<II", res, off + 1)
        return {"status": IMAGE_STATUS.get(st, st), "len": ln, "crc": crc, "version": tuple(res[off + 9:off + 13])}

    info = {"loader_version": tuple(ver), "proto": proto, "max_data": max_data, "slot_size": slot_size,
            "slot_a": slot(11), "slot_b": slot(24),
            "reset_cause": struct.unpack_from("<I", res, 37)[0], "session": res[41],
            "high_water": struct.unpack_from("<I", res, 42)[0]}
    if proto >= 2 and len(res) >= 52:     # loader 0.902: the install journal (L2)
        info["journal"] = {"mode": JOURNAL_MODES.get(res[46], res[46]), "trials": res[47],
                           "outcome": JOURNAL_OUTCOMES.get(res[48], res[48]), "sectors": res[49],
                           "steps": struct.unpack_from("<H", res, 50)[0]}
    if proto >= 3 and len(res) >= 60:     # the unified bootloader
        info["unified"] = {"kind": res[52], "bootloader_crc": struct.unpack_from("<I", res, 53)[0],
                           "slot_a": SLOT_VERDICTS.get(res[57], res[57]),
                           "slot_b": SLOT_VERDICTS.get(res[58], res[58]), "records": res[59]}
    return info


JOURNAL_MODES = {0: "idle", 1: "swap in progress", 2: "on trial"}
JOURNAL_OUTCOMES = {0: "none", 1: "installed", 2: "confirmed", 3: "returned to the previous image"}


def after_install(t, query_version, wait_reenumerated, log=print, timeout=30.0):
    """After COMMIT: the unit resets, the loader swaps the slots and starts
    the new image. If the image is on trial (L2), the version query is what
    confirms it: it answers, then resets once more to record that. Returns
    (version, confirmed): confirmed is True when that second reset was seen
    and the unit answered again, False when it did not reset (no trial:
    loader 0.901, or an image without the trial flag), None if the unit did
    not answer at all."""
    wait_reenumerated(timeout)
    v = query_version()
    if v is None:
        return None, None
    if not wait_reenumerated(5.0):
        return v, False
    v2 = query_version()
    log(f"the new image confirmed itself (answered, reset once, answers {v2})")
    return v2, True


class Loader:
    """A v2 session. Every request is retried on a timeout or a bad frame
    (DATA carries its offset, so a resend is harmless)."""
    TIMEOUT = 2.0
    COMMIT_TIMEOUT = 30.0

    def __init__(self, transport, log=print, retries=3):
        self.t = transport
        self.log = log
        self.seq = 0
        self.retries = retries

    def request(self, cmd, args=b"", timeout=None):
        timeout = timeout or self.TIMEOUT
        last = None
        for _ in range(self.retries + 1):
            self.seq = (self.seq + 1) & 0x7F or 1
            seq = self.seq
            self.t.send([build(cmd, seq, args)])

            def mine(m):
                try:
                    r = parse_reply(m)
                except V2Error:
                    return False
                return r is not None and r[1] == seq

            for m in self.t.recv(timeout, until=mine):
                try:
                    r = parse_reply(m)
                except V2Error:
                    continue
                if r is None or r[1] != seq:
                    continue
                rcmd, _, status, res = r
                if status == 1:          # the device saw a damaged frame: send it again
                    last = V2Error("device reports a bad frame", 1)
                    break
                if rcmd != cmd and rcmd != 0:
                    raise V2Error(f"reply to command {rcmd}, expected {cmd}")
                return status, res
            else:
                last = V2Error(f"no reply to command {cmd} within {timeout} s")
        raise last

    def call(self, cmd, args=b"", timeout=None):
        status, res = self.request(cmd, args, timeout)
        if status:
            raise V2Error(f"command {cmd} refused", status)
        return res

    def identify(self):
        return parse_identify(self.call(IDENTIFY))

    def read_crc(self, slot, offset, length):
        return struct.unpack("<I", self.call(READ_CRC, struct.pack("<BII", slot, offset, length)))[0]

    def swap_back(self):
        """Protocol 3: slot B's image back into slot A; the unit then resets."""
        return self.call(SWAP_BACK, timeout=self.COMMIT_TIMEOUT)

    def forget(self):
        """Protocol 3: retire every image record (openness rule 2)."""
        return self.call(FORGET)

    def upload(self, image, progress=None, stop_after=None, raw=False):
        """Sends image to slot B and installs it (COMMIT). Resumes from what
        the loader already holds for the same image. stop_after: stop on
        purpose once that many bytes are acknowledged, before COMMIT (a
        rehearsal of an interrupted download); returns None then.
        raw (protocol 3): a headerless image, padded here with 0xFF to whole
        512-byte blocks; the bootloader records its length and CRC."""
        if raw:
            image = bytes(image) + b"\xFF" * (-len(image) % 512)
        if len(image) % 4:
            raise V2Error("image length must be a multiple of 4")
        crc = zlib.crc32(image) & 0xFFFFFFFF
        begin_args = struct.pack("<II", len(image), crc) + (bytes([BEGIN_RAW]) if raw else b"")
        hw = struct.unpack("<I", self.call(BEGIN, begin_args))[0]
        if hw:
            self.log(f"resuming at {hw} of {len(image)} bytes")
        off = hw
        while off < len(image):
            chunk = image[off:off + MAX_DATA]
            hw = struct.unpack("<I", self.call(DATA, struct.pack("<I", off) + chunk))[0]
            off += len(chunk)
            if hw != off:
                raise V2Error(f"high-water {hw} after sending up to {off}")
            if progress:
                progress(off, len(image))
            if stop_after is not None and off >= stop_after and off < len(image):
                self.log(f"stopped on purpose at {off} of {len(image)} bytes; no COMMIT sent")
                return None
        got =self.read_crc(SLOT_B, 0, len(image))
        if got != crc:
            raise V2Error(f"slot B CRC {got:#010x}, expected {crc:#010x}")
        self.call(COMMIT, timeout=self.COMMIT_TIMEOUT)
        return crc

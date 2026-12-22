"""The vendor bootloader's USB-MIDI update protocol, as iMap 1.06 speaks it
(FINDINGS "Firmware upload", "The vendor bootloader"). Pure functions only:
no device access.

Every protocol byte b travels as a note-on on channel 16: 9F <b >> 4> <b & 15>.
Control packets are preceded by EF 7F 7F, which the bootloader ignores.
Packets (all begin 55 x10, 1D 03 00 49; the last byte is the 8-bit sum of
every byte before it):
  hello  7F 00          -> reply 9F 7F 00 (ok) / 9F 7F 7F (bad sum). No effect.
  erase  00 <count>     -> erases (count - 12) 2 KB pages from 0x08006000 and
                           resets the block counter. ALWAYS 0x70 (100 pages,
                           0x08006000-0x08037FFF), as iMap sends; larger values
                           would erase the settings and flag pages.
  data   01 <n> 00 <512 bytes> -> written at 0x08006000 + counter * 512, then
                           counter += 1 (one byte: at most 256 blocks).
                           <n> is ignored by the bootloader.
  end    02 00          -> writes flag 0x0001 (start the application) and resets.
"""
import hashlib

PREAMBLE = bytes([0xEF, 0x7F, 0x7F])
SYNC = bytes([0x55] * 10 + [0x1D, 0x03, 0x00, 0x49])
HELLO, ERASE, DATA, END = 0x7F, 0x00, 0x01, 0x02
ERASE_COUNT = 0x70          # never a parameter: see the module docstring
BLOCK = 512
MAX_BLOCKS = 256
APP_BASE = 0x08006000
ERASE_END = APP_BASE + (ERASE_COUNT - 12) * 0x800      # 0x08038000, exclusive

VERSION_QUERY = bytes([0xF0, 0x1D, 0x03, 0x20, 0x29, 0x00, 0x01, 0x00, 0xF7])
ENTER_UPDATE = bytes([0xF0, 0x1D, 0x03, 0x20, 0x29, 0x00, 0x7F, 0x7F, 0xF7])

# Stock 1.06, the only non-rebuild images the uploader will send:
#  - the vendor file as iCON published it (69,460 bytes, padded with 0xFF here);
#  - the 136 blocks this unit held at 0x08006000-0x08016FFF in the
#    2026-12-15 backup (the vendor file plus the tail iMap wrote after it), so
#    a stock-over-stock rehearsal leaves the flash byte-identical to the backup.
STOCK_SHA256 = {
    "ca4813195cf7637431b803c0eb0561701539147fc72415225bf785549fcd2422":
        "stock 1.06 (firmware/vendor/Artist_88X_V1.06.bin)",
    "f0b74172f79e456f08922f40ee8d52a3f87f7ea503f070e3c03b621d9a99dc81":
        "stock 1.06 as installed on this unit (firmware/derived/Artist_88X_V1.06_as-installed_2026-12-15.bin)",
}


def checksum(data):
    return sum(data) & 0xFF


def packet(cmd, arg=0, payload=b""):
    body = SYNC + bytes([cmd, arg]) + (bytes([0]) + payload if cmd == DATA else b"")
    return body + bytes([checksum(body)])


def hello():
    return packet(HELLO, 0x00)


def erase():
    return packet(ERASE, ERASE_COUNT)


def data(n, chunk):
    if len(chunk) != BLOCK:
        raise ValueError("a data block is exactly 512 bytes")
    return packet(DATA, n & 0xFF, chunk)


def end():
    return packet(END, 0x00)


def to_midi(pkt, preamble):
    """MIDI messages (3-byte tuples as bytes) for one packet."""
    msgs = [PREAMBLE] if preamble else []
    msgs += [bytes([0x9F, b >> 4, b & 0x0F]) for b in pkt]
    return msgs


def parse_ack(msg):
    """(command, ok) for a 9F reply, else None. A velocity of 7F is an error
    whatever the note (iMap checks it first)."""
    if len(msg) == 3 and msg[0] == 0x9F:
        return msg[1], msg[2] != 0x7F
    return None


def parse_version(sysex):
    """(a, b, c, d) for a version reply F0 1D 03 20 29 00 01 a b c d F7."""
    if len(sysex) == 12 and sysex[:7] == bytes([0xF0, 0x1D, 0x03, 0x20, 0x29, 0x00, 0x01]) and sysex[11] == 0xF7:
        return tuple(sysex[7:11])
    return None


class ImageError(Exception):
    pass


class Image:
    """A file accepted for upload: stock by exact SHA-256, or a rebuild image
    that passes flash_guard (checked by the caller, which knows the rules).
    Padded with 0xFF to whole blocks (iMap pads with heap garbage)."""

    def __init__(self, raw, kind, label):
        if len(raw) < BLOCK:
            raise ImageError(f"{len(raw)} bytes: smaller than one block")
        padded = raw + b"\xff" * (-len(raw) % BLOCK)
        if len(padded) // BLOCK > MAX_BLOCKS:
            raise ImageError(f"{len(padded) // BLOCK} blocks: the bootloader's counter allows {MAX_BLOCKS}")
        if APP_BASE + len(padded) > ERASE_END:
            raise ImageError("image runs past the erased area")
        sp, reset = int.from_bytes(padded[0:4], "little"), int.from_bytes(padded[4:8], "little")
        if not (0x20000000 < sp <= 0x20018000 and sp % 4 == 0):
            raise ImageError(f"initial SP {sp:#x} is not in SRAM")
        if not (reset & 1 and APP_BASE <= reset & ~1 < APP_BASE + len(raw)):
            raise ImageError(f"reset vector {reset:#x} is not Thumb code inside the image")
        self.raw = raw
        self.data = padded
        self.kind = kind
        self.label = label
        self.sha256 = hashlib.sha256(raw).hexdigest()
        self.blocks = [padded[i:i + BLOCK] for i in range(0, len(padded), BLOCK)]

    def expected_version(self):
        return (1, 0, 6, 0) if self.kind == "stock" else (1, 0, 7, 0)

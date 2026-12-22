"""Pack step for the chained loader and the applications behind it
(research/BOOTLOADER-PLAN.md section 6.2; rebuild/boot/image.h).

  boot_pack.py loader  --raw loader.raw.bin --out loader.bin
  boot_pack.py app     --raw app.raw.bin    --out app.bin [--build N]
  boot_pack.py combine --loader loader.bin --app app.bin --out combined.bin

loader / app: checks the 64-byte header at 0x1C0 (magic, version, size,
kind, link address), pads the image with 0xFF to a multiple of 4, writes
image_len and image_crc (CRC-32 as zlib, the four bytes of the field taken
out) and checks the vectors. Refuses anything that would not pass the
loader's own image check.

combine: the loader padded with 0xFF to 20 KB, then the application, padded
to a multiple of 512 bytes: one file linked at 0x08006000 for the vendor
bootloader's upload path. Its size limit is the vendor's 128 KB.

Nothing here talks to a device.
"""
import argparse
import struct
import sys
import zlib

HEADER_OFFSET = 0x1C0
MAGIC = 0x31484D49
KIND_APP, KIND_LOADER, KIND_UNIFIED = 1, 2, 3
# The unified bootloader and the application behind it (research/UNIFIED-BOOTLOADER-DESIGN.md 1, 2).
UB_BASE, UB_SIZE = 0x08000000, 0x6000
UB_SLOT_A, UB_SLOT_SIZE = 0x08006000, 0x18800
LOADER_BASE, LOADER_SIZE = 0x08006000, 0x5000
SLOT_A, SLOT_SIZE = 0x0800B000, 0x16000
RAM_BASE, RAM_END = 0x20000000, 0x20017FF0
CRC_FIELD = HEADER_OFFSET + 20
VENDOR_LIMIT = 128 * 1024
HDR = struct.Struct("<IHHIIII4sI32s")


class PackError(Exception):
    pass


def image_crc(data):
    return zlib.crc32(data[CRC_FIELD + 4:], zlib.crc32(data[:CRC_FIELD])) & 0xFFFFFFFF


def parse_header(data):
    (magic, hver, hsize, kind, link, length, crc, version, flags, reserved) = HDR.unpack_from(data, HEADER_OFFSET)
    return dict(magic=magic, hver=hver, hsize=hsize, kind=kind, link=link, length=length, crc=crc,
                version=version, flags=flags, reserved=reserved)


def pack(raw, kind, link, limit, build=None):
    data = bytearray(raw)
    if len(data) < HEADER_OFFSET + 64:
        raise PackError("image shorter than its header")
    data += b"\xff" * (-len(data) % 4)
    if len(data) > limit:
        raise PackError(f"image is {len(data)} bytes, limit {limit}")
    h = parse_header(data)
    if h["magic"] != MAGIC or h["hver"] != 1 or h["hsize"] != 64:
        raise PackError(f"no image header at {HEADER_OFFSET:#x}: {h}")
    if h["kind"] != kind:
        raise PackError(f"header kind {h['kind']}, expected {kind}")
    if h["link"] != link:
        raise PackError(f"header link address {h['link']:#x}, expected {link:#x}")
    if any(h["reserved"]):
        raise PackError("reserved header words are not zero")
    sp, pc = struct.unpack_from("<II", data, 0)
    if not (RAM_BASE + 0x100 <= sp <= RAM_END) or sp & 3:
        raise PackError(f"initial stack pointer {sp:#x} not in RAM below the request cell")
    if not pc & 1 or not (link + 8 <= (pc & ~1) < link + len(data)):
        raise PackError(f"reset vector {pc:#x} not inside the image")
    if build is not None:
        # The fourth header version byte only: the same code under a
        # different CRC, so a live update really rewrites slot A (BL5).
        if not 0 <= build <= 255:
            raise PackError(f"build byte {build} out of range")
        data[HEADER_OFFSET + 24 + 3] = build
    struct.pack_into("<I", data, HEADER_OFFSET + 16, len(data))
    struct.pack_into("<I", data, CRC_FIELD, image_crc(data))
    return bytes(data)


def check_packed(data, kind, link, limit):
    """The loader's image_check, in Python (also used by the gates)."""
    h = parse_header(data)
    ok = (h["magic"] == MAGIC and h["hver"] == 1 and h["hsize"] == 64 and h["kind"] == kind
          and HEADER_OFFSET + 64 <= h["length"] <= min(limit, len(data)) and h["length"] % 4 == 0
          and h["link"] == link and image_crc(data[:h["length"]]) == h["crc"])
    return ok, h


def combine(loader, app):
    ok, _ = check_packed(loader, KIND_LOADER, LOADER_BASE, LOADER_SIZE)
    if not ok:
        raise PackError("loader does not pass its own check")
    ok, _ = check_packed(app, KIND_APP, SLOT_A, SLOT_SIZE)
    if not ok:
        raise PackError("application does not pass the slot-A check")
    out = loader + b"\xff" * (LOADER_SIZE - len(loader)) + app
    out += b"\xff" * (-len(out) % 512)
    if len(out) > VENDOR_LIMIT:
        raise PackError(f"combined image is {len(out)} bytes, over the vendor bootloader's 128 KB")
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ("loader", "app", "unified", "ub-app"):
        p = sub.add_parser(name)
        p.add_argument("--raw", required=True)
        p.add_argument("--out", required=True)
        if name in ("app", "ub-app"):
            p.add_argument("--build", type=int, help="set the fourth header version byte (test builds)")
    p = sub.add_parser("combine")
    p.add_argument("--loader", required=True)
    p.add_argument("--app", required=True)
    p.add_argument("--out", required=True)
    a = ap.parse_args(argv)
    try:
        if a.cmd == "loader":
            out = pack(open(a.raw, "rb").read(), KIND_LOADER, LOADER_BASE, LOADER_SIZE)
        elif a.cmd == "unified":
            out = pack(open(a.raw, "rb").read(), KIND_UNIFIED, UB_BASE, UB_SIZE)
        elif a.cmd == "ub-app":
            out = pack(open(a.raw, "rb").read(), KIND_APP, UB_SLOT_A, UB_SLOT_SIZE - 0x800, a.build)
            if a.build is not None and parse_header(out)["version"][3] != a.build:
                raise PackError("build byte not set")
        elif a.cmd == "app":
            out = pack(open(a.raw, "rb").read(), KIND_APP, SLOT_A, SLOT_SIZE, a.build)
            if a.build is not None and parse_header(out)["version"][3] != a.build:
                raise PackError("build byte not set")
        else:
            out = combine(open(a.loader, "rb").read(), open(a.app, "rb").read())
    except PackError as e:
        print(f"boot_pack: REFUSED: {e}", file=sys.stderr)
        return 1
    with open(a.out, "wb") as f:
        f.write(out)
    print(f"boot_pack {a.cmd}: {a.out}: {len(out)} bytes, CRC-32 {zlib.crc32(out) & 0xFFFFFFFF:#010x}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

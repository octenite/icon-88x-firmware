"""Pack the linked application into the file iMap installs.

Checks, in this order, and fails (exit 1, nothing written) on any violation:
  ELF      every loadable segment with file contents lies in
           0x08006000..0x08025FFF, and the lowest one starts at 0x08006000;
  raw bin  non-empty, at most 131,072 bytes (256 blocks of 512: the vendor
           bootloader's block counter is one byte);
  vectors  initial SP is word-aligned and inside SRAM; the reset vector is a
           Thumb address inside the image;
  padding  pads with 0xFF to a multiple of 512 (iMap always sends whole
           blocks) and checks the size again;
  name     the output name matches iMap's pattern *artist_88x_* and ends .bin.

Neither iMap nor the bootloader checks anything else in the file (FINDINGS
"Preparing the image", "Start-up and the boot decision"), so these checks are
ours alone.

usage: pack.py --elf app.elf --bin app.raw.bin --out rebuild_artist_88x_dev.bin
"""
import argparse
import fnmatch
import hashlib
import os
import struct
import sys

APP_BASE = 0x08006000
APP_MAX = 131072  # 256 blocks of 512 bytes
APP_END = APP_BASE + APP_MAX  # 0x08026000, exclusive
BLOCK = 512
SRAM_BASE = 0x20000000
SRAM_END = 0x20018000  # 96 KiB on the AT32F403ARCT7 (default EOPB0)
NAME_PATTERN = "*artist_88x_*"


class PackError(Exception):
    pass


def load_segments(elf):
    if elf[:4] != b"\x7fELF" or elf[4] != 1 or elf[5] != 1:
        raise PackError("not a 32-bit little-endian ELF")
    (e_machine,) = struct.unpack_from("<H", elf, 18)
    if e_machine != 40:
        raise PackError(f"ELF machine {e_machine}, expected ARM (40)")
    e_phoff, = struct.unpack_from("<I", elf, 28)
    e_phentsize, e_phnum = struct.unpack_from("<HH", elf, 42)
    segs = []
    for i in range(e_phnum):
        p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags, p_align = \
            struct.unpack_from("<8I", elf, e_phoff + i * e_phentsize)
        if p_type == 1 and p_filesz > 0:  # PT_LOAD with contents
            segs.append((p_paddr, p_filesz))
    return segs


def check_elf(elf):
    segs = load_segments(elf)
    if not segs:
        raise PackError("ELF has no loadable contents")
    for addr, size in segs:
        if addr < APP_BASE or addr + size > APP_END:
            raise PackError(f"segment {addr:#010x}+{size:#x} is outside "
                            f"{APP_BASE:#010x}..{APP_END - 1:#010x}")
    lowest = min(a for a, _ in segs)
    if lowest != APP_BASE:
        raise PackError(f"image starts at {lowest:#010x}, not {APP_BASE:#010x}")


def check_raw(raw):
    if len(raw) < 8:
        raise PackError("image is empty or shorter than two vectors")
    if len(raw) > APP_MAX:
        raise PackError(f"image is {len(raw)} bytes, limit {APP_MAX}")
    sp, reset = struct.unpack_from("<II", raw, 0)
    if sp % 4 or not (SRAM_BASE < sp <= SRAM_END):
        raise PackError(f"initial SP {sp:#010x} is not a word-aligned SRAM address")
    if not reset & 1:
        raise PackError(f"reset vector {reset:#010x} is not a Thumb address")
    if not (APP_BASE + 8 <= (reset & ~1) < APP_BASE + len(raw)):
        raise PackError(f"reset vector {reset:#010x} is outside the image")


def pad(raw):
    out = raw + b"\xff" * (-len(raw) % BLOCK)
    if len(out) % BLOCK or not (BLOCK <= len(out) <= APP_MAX):
        raise PackError(f"padded image is {len(out)} bytes")
    return out


def check_name(path):
    name = os.path.basename(path)
    if not fnmatch.fnmatchcase(name.lower(), NAME_PATTERN) or not name.lower().endswith(".bin"):
        raise PackError(f"file name {name!r} does not match iMap's {NAME_PATTERN} (.bin)")


def pack(elf, raw, out_path):
    check_name(out_path)
    check_elf(elf)
    check_raw(raw)
    return pad(raw)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--elf", required=True)
    ap.add_argument("--bin", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args(argv)
    try:
        with open(a.elf, "rb") as f:
            elf = f.read()
        with open(a.bin, "rb") as f:
            raw = f.read()
        image = pack(elf, raw, a.out)
    except PackError as e:
        print(f"pack.py: REFUSED: {e}", file=sys.stderr)
        return 1
    with open(a.out, "wb") as f:
        f.write(image)
    digest = hashlib.sha256(image).hexdigest()
    with open(a.out + ".sha256", "w", newline="\n") as f:
        f.write(f"{digest}  {os.path.basename(a.out)}\n")
    print(f"pack.py: {os.path.basename(a.out)}: {len(raw)} bytes used, {len(image)} packed "
          f"({len(image) // BLOCK} blocks of 256), {APP_MAX - len(image)} bytes free, sha256 {digest}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

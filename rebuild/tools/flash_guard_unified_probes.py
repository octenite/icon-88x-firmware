"""Negative probes for flash_guard.py's unified mode (UNIFIED-BOOTLOADER-
DESIGN.md section 2, the plan's hard limits). Each probe changes a copy of
the built ub_boot.bin in one way that must be refused; the unchanged image
must pass. PC only.

usage: flash_guard_unified_probes.py <ub_boot.bin>     exit 0 = every probe as expected
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import flash_guard as fg  # noqa: E402

TEXT = 0x1000  # an offset in ordinary code, outside both windows


def put(data, off, value):
    d = bytearray(data)
    struct.pack_into("<I", d, off, value)
    return bytes(d)


def main(path):
    base = open(path, "rb").read()
    probes = [
        ("unchanged", base, True),
        ("user system data address in code", put(base, TEXT, 0x1FFFF800), False),
        ("USD unlock register in code", put(base, TEXT, 0x40022008), False),
        ("USD register (FLASH_USD) in code", put(base, TEXT, 0x4002201C), False),
        ("EPP status register in code", put(base, TEXT, 0x40022020), False),
        ("sLib register in code", put(base, TEXT, 0x400220CC), False),
        ("sLib key anywhere", put(base, TEXT + 2, 0xA35F6D24), False),
        ("flash key outside the windows", put(base, TEXT, 0x45670123), False),
        ("flash controller register outside the windows", put(base, TEXT, 0x40022010), False),
        ("flag page outside the flag window", put(base, TEXT, 0x0803E800), False),
        ("flag writer window tampered", put(base, 0x220, 0x00000000), False),
        ("flash driver window tampered (range)", put(base, 0x330, 0xBF00BF00), False),
        ("USD address inside the driver window", put(base, 0x5F0, 0x1FFFF800), False),
        ("oversize", base + b"\xff" * (fg.UB_SIZE - len(base) + 4), False),
    ]
    ok = True
    for name, data, want_pass in probes:
        passed = not fg.scan_unified(data)
        good = passed == want_pass
        ok &= good
        print(f"{'ok  ' if good else 'FAIL'} {name}: {'passes' if passed else 'refused'}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

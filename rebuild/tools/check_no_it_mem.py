"""Build check for the unified bootloader: no memory access inside a Thumb
IT block (research/UNIFIED-BOOTLOADER-PLAN.md UB4 log).

Why: Unicorn 2.1.4, which runs every emulated gate, loses the IT state
after a hooked memory access inside an IT block when a per-instruction hook
is present (reproduced 2026-12-17 in a 10-instruction test; it is also what
crashed the BL7 gate). The bootloader is therefore built without GCC's
if-conversion (-fno-if-conversion -fno-if-conversion2, its own sources and
no-IT copies of the libraries), so that the gates run exactly the code the
chip runs. This check proves the result: any IT block whose instructions
include a load or store fails the build.

usage: check_no_it_mem.py --objdump <arm-none-eabi-objdump> <image.elf>
"""
import re
import subprocess
import sys

IT = re.compile(r"\bi(t[te]{0,3})\s+(eq|ne|cs|cc|mi|pl|vs|vc|hi|ls|ge|lt|gt|le|hs|lo|al)\b")
MEM = re.compile(r"\t(ldr|str|ldm|stm|push|pop|ldrex|strex|tbb|tbh)\w*\s")
FUNC = re.compile(r"^[0-9a-f]{8} <([^>]+)>:")


def main(argv):
    if len(argv) != 4 or argv[1] != "--objdump":
        print(__doc__)
        return 2
    lines = subprocess.run([argv[2], "-d", argv[3]], capture_output=True, text=True, check=True).stdout.splitlines()
    found = []
    fn = "?"
    for i, line in enumerate(lines):
        m = FUNC.match(line)
        if m:
            fn = m.group(1)
            continue
        m = IT.search(line)
        if not m:
            continue
        for k in range(1, len(m.group(1)) + 1):
            if i + k < len(lines) and MEM.search(lines[i + k]):
                found.append(f"{fn}: {line.strip()} / {lines[i + k].strip()}")
    for f in found:
        print(f"check_no_it_mem.py: IT block with a memory access in {f}", file=sys.stderr)
    if found:
        print(f"check_no_it_mem.py: {argv[3]}: REFUSED ({len(found)} IT blocks with memory accesses)",
              file=sys.stderr)
        return 1
    print(f"check_no_it_mem.py: {argv[3]}: PASS (no memory access inside an IT block)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))

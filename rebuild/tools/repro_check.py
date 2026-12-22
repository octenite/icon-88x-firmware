"""Show that the device image is reproducible: configure and build the same
source tree twice, from scratch, in two unrelated build directories of
different path lengths, and compare the packed image and the ELF.

usage: repro_check.py [--keep]
Needs the pinned Arm GNU Toolchain, CMake and Ninja on PATH (or ARM_GCC_DIR).
Exit 0 when both outputs match byte for byte.
"""
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile

SRC = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
IMAGE = "rebuild_artist_88x_dev.bin"


def build(bdir):
    tc = os.path.join(SRC, "cmake", "arm-none-eabi.cmake")
    subprocess.run(["cmake", "-S", SRC, "-B", bdir, "-G", "Ninja",
                    f"-DCMAKE_TOOLCHAIN_FILE={tc}", "-DCMAKE_BUILD_TYPE=Release"],
                   check=True, stdout=subprocess.DEVNULL)
    subprocess.run(["cmake", "--build", bdir, "--target", "firmware"],
                   check=True, stdout=subprocess.DEVNULL)
    out = {}
    for name in (IMAGE, "firmware.elf"):
        with open(os.path.join(bdir, name), "rb") as f:
            out[name] = hashlib.sha256(f.read()).hexdigest()
    return out


def main():
    root = tempfile.mkdtemp(prefix="repro-")
    dirs = [os.path.join(root, "a"), os.path.join(root, "second-build-with-a-longer-path")]
    try:
        results = [build(d) for d in dirs]
    finally:
        if "--keep" not in sys.argv:
            shutil.rmtree(root, ignore_errors=True)
    ok = True
    for name in results[0]:
        a, b = results[0][name], results[1][name]
        same = a == b
        ok &= same
        print(f"{'same' if same else 'DIFFERENT'}  {name}  {a}" + ("" if same else f" / {b}"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())

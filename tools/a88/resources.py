"""Hash-pinned resources of the a88 engine (research/FLASH-TOOL-PLAN.md
section 3): every OpenOCD configuration and script it runs, and every image
it knows by name, is listed in pins.json with its SHA-256. A file that is
not listed, or whose hash differs, is refused before it is used.

pins.json is written by the developer command `a88 dev pin` after review;
the end-user build never writes it.
"""
import hashlib
import json
import os

import hw

PINS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "pins.json")

# What the engine uses (relative to the repository root).
FILES = [
    "tools/swd/at32-readonly.cfg",
    "tools/swd/a88-status.tcl",
    "tools/swd/step2-dump.tcl",
    # OpenOCD itself and its adapter file: check_readonly cannot see them
    # (its own notes), so they are pinned instead.
    "debug-probe/openocd-elaphurelink/bin/openocd.exe",
    "debug-probe/openocd-elaphurelink/share/openocd/scripts/interface/elaphurelink.cfg",
    # T3: the J6 write pair (UB-L5, UB-L9), used unchanged
    "tools/swd/at32-regionwrite.cfg",
    "tools/swd/region-write.tcl",
    # T5: the DLLs openocd.exe loads from its own folder
    "debug-probe/openocd-elaphurelink/bin/libcapstone.dll",
    "debug-probe/openocd-elaphurelink/bin/libftdi1.dll",
    "debug-probe/openocd-elaphurelink/bin/libhidapi-0.dll",
    "debug-probe/openocd-elaphurelink/bin/libjaylink-0.dll",
    "debug-probe/openocd-elaphurelink/bin/libusb-1.0.dll",
]
OPENOCD_FILES = FILES[3:5] + FILES[7:12]
WRITE_FILES = FILES[5:7]
IMAGES = {
    "unified bootloader (ub_boot 0.950)": "rebuild/build/ub5-device/ub_boot.bin",
}
# Images the J6 install writes (not bootloaders: not used to name a state).
# The bootloader is the one installed on the unit (b1af11e0, UB-L5; it is
# not rebuilt: rebuild/build/device/ub_boot.bin is a later, uninstalled
# build). The application is the final image of the current build (M7,
# 2026-12-21: ub_firmware 1.0.7.6, d48b46a3); until then it was the UB-L5
# image 1.0.7.0 (6715c886), which is no longer pinned. Pinned by hash: a
# rebuild that changes the image is refused until it is re-pinned.
INSTALL_IMAGES = {
    "bootloader": "rebuild/build/ub5-device/ub_boot.bin",
    "application": "rebuild/build/device/ub_firmware.bin",
}


# T4: the ESP32 probe firmware, wireless-esp8266-dap v0.5.0 (MIT), checked
# equal to the members of the release's firmware_esp32.zip (sha256 F0797017...)
PROBE_FIRMWARE = [
    "debug-probe/firmware_esp32/wireless_esp_dap_full.bin",
    "debug-probe/firmware_esp32/bootloader/bootloader.bin",
    "debug-probe/firmware_esp32/partition_table/partition-table.bin",
    "debug-probe/firmware_esp32/wireless_esp_dap_app.bin",
]


class PinError(Exception):
    pass


def _rel(path):
    try:
        return os.path.relpath(os.path.abspath(path), hw.ROOT).replace("\\", "/")
    except ValueError:                      # another drive: never a pinned resource
        return os.path.abspath(path)


def _sha(path):
    """Scripts and configurations (.tcl, .cfg) are hashed with CRLF as LF:
    git's line-ending conversion must not make a reviewed script look
    tampered (OpenOCD reads both the same). Images are hashed byte for byte."""
    data = open(path, "rb").read()
    if path.lower().endswith((".tcl", ".cfg")):
        data = data.replace(b"\r\n", b"\n")
    return hashlib.sha256(data).hexdigest()


def load():
    """Frozen: the pins compiled into the exe at build time (a88_pins), so
    the bundled scripts and a loose pins file cannot be edited together.
    Source: pins.json beside this file."""
    if hw.FROZEN:
        import a88_pins
        return a88_pins.PINS
    return json.load(open(PINS)) if os.path.exists(PINS) else {"files": {}, "images": {}}


def all_pinned():
    p = load()
    return sorted(set(p["files"]) | set(p["images"]))


def verify_bundle():
    """Every pinned file present and unchanged (plan section 3: at start-up,
    in the frozen build)."""
    verify([os.path.join(hw.ROOT, rel) for rel in all_pinned()])


def verify(paths):
    pins = load()
    for p in paths:
        rel = _rel(p)
        want = pins["files"].get(rel) or pins["images"].get(rel)
        if want is None:
            raise PinError(f"{rel} is not pinned: refused")
        if _sha(p) != want:
            raise PinError(f"{rel} differs from its pinned hash: refused (changed after review?)")


def known_bootloaders():
    pins = load()
    out = {}
    for name, rel in IMAGES.items():
        p = os.path.join(hw.ROOT, rel)
        if os.path.exists(p) and pins["images"].get(rel) == _sha(p):
            out[name] = open(p, "rb").read()
    return out


def pin():
    """Developer only: record the current hashes."""
    if hw.FROZEN:
        raise PinError("the end-user build never writes pins")
    pins = {"files": {}, "images": {}}
    for rel in FILES:
        pins["files"][rel] = _sha(os.path.join(hw.ROOT, rel))
    for rel in list(IMAGES.values()) + list(INSTALL_IMAGES.values()) + PROBE_FIRMWARE:
        p = os.path.join(hw.ROOT, rel)
        if os.path.exists(p):
            pins["images"][rel] = _sha(p)
    json.dump(pins, open(PINS, "w"), indent=1, sort_keys=True)
    return pins

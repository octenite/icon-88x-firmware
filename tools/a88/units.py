"""Unit identity and the per-unit store (research/FLASH-TOOL-PLAN.md
principle 3).

A unit is named by its USB serial number, which the firmware and both
bootloaders derive from the chip's unique ID (UID words at 0x1FFFF7E8):
  serial = hex8(uid0 + uid2) + hex4(uid1 >> 16)
(rebuild/core/usb_strings.c, as stock). So a J6 read (the UID) and a USB
listing (the serial in the Windows device ID) name the same unit.

Store layout (never overwritten; a newer backup is added beside the old):
  <home>/units/<serial>/backups/<YYYYmmdd-HHMMSS>/
      flash.bin (256 KB, read A), usd.bin (1 KB), status.json, manifest.json
"""
import datetime
import hashlib
import json
import os
import struct
import subprocess

FLASH_SIZE = 0x40000
USD_SIZE = 0x400
UID_OFF = 0x08                     # in the system area read at 0x1FFFF7E0
BOOT_END, SETTINGS, FLAG_OFF = 0x6000, 0x38000, 0x3E800
# The vendor bootloader's first two vector words (stack, reset), as
# tools/swd/region-write.tcl checks them (S0 vendor). No vendor bytes beyond
# these two words are held by the tool.
VENDOR_VECTORS = (0x20002028, 0x08000265)


def boot_state(flash, known):
    """The state a full flash image shows (FLASH-TOOL-PLAN section 4):
    "U" our bootloader (a pinned image, padded with 0xFF), "V" the vendor's
    vectors at 0x08000000, "X" anything else (blank, damaged, unknown)."""
    region = flash[:BOOT_END]
    for img in known.values():
        if region[:len(img)] == img and region[len(img):] == b"\xff" * (BOOT_END - len(img)):
            return "U"
    if struct.unpack_from("<II", flash, 0) == VENDOR_VECTORS:
        return "V"
    return "X"


def upper_equal(a, b):
    """0x08038000 up equal, apart from the update flag halfword."""
    return a[SETTINGS:FLAG_OFF] == b[SETTINGS:FLAG_OFF] and a[FLAG_OFF + 2:] == b[FLAG_OFF + 2:]


def default_home():
    return os.path.join(os.environ.get("LOCALAPPDATA", os.path.expanduser("~")), "a88")


def serial_from_uid(uid0, uid1, uid2):
    return f"{(uid0 + uid2) & 0xFFFFFFFF:08X}{(uid1 >> 16) & 0xFFFF:04X}"


def serial_from_sysarea(sysarea):
    uid0, uid1, uid2 = struct.unpack_from("<III", sysarea, UID_OFF)
    return serial_from_uid(uid0, uid1, uid2)


def usb_serials():
    """Serials of the Artist 88X units Windows lists as present (USB VID
    1D03, PID 1029). Read-only: a PnP query, nothing is sent to a unit."""
    ps = ("Get-PnpDevice -PresentOnly | Where-Object { $_.InstanceId -match '^USB\\\\VID_1D03&PID_1029\\\\' } "
          "| ForEach-Object { $_.InstanceId }")
    out = subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-Command", ps],
                         capture_output=True, text=True, timeout=60,
                         creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)).stdout
    return sorted({line.strip().split("\\")[-1] for line in out.splitlines() if line.strip()})


def sha(b):
    return hashlib.sha256(b).hexdigest()


def re_stamp(s):
    import re
    return bool(re.fullmatch(r"20\d{6}-\d{6}", s or ""))


class Store:
    def __init__(self, home=None):
        self.home = home or default_home()

    def unit_dir(self, serial):
        return os.path.join(self.home, "units", serial)

    def backups(self, serial):
        d = os.path.join(self.unit_dir(serial), "backups")
        if not os.path.isdir(d):
            return []
        out = []
        for name in sorted(os.listdir(d)):
            m = os.path.join(d, name, "manifest.json")
            if os.path.exists(m):
                out.append((os.path.join(d, name), json.load(open(m))))
        return out

    def verified_backups(self, serial):
        """Every backup of this unit whose files still match their manifest,
        oldest first, as (folder, manifest, flash bytes, usd bytes)."""
        out = []
        for folder, man in self.backups(serial):
            try:
                flash = open(os.path.join(folder, "flash.bin"), "rb").read()
                usd = open(os.path.join(folder, "usd.bin"), "rb").read()
            except OSError:
                continue
            if sha(flash) == man["flash_sha256"] and sha(usd) == man["usd_sha256"] and man["serial"] == serial \
                    and len(flash) == FLASH_SIZE and len(usd) == USD_SIZE:
                out.append((folder, man, flash, usd))
        return out

    def verified_backup(self, serial):
        """The newest backup of this unit whose files still match their
        manifest, as (folder, manifest, flash bytes, usd bytes); or None."""
        v = self.verified_backups(serial)
        return v[-1] if v else None

    def import_backup(self, serial, flash, usd, taken, source, note=""):
        """A full read made outside the tool (the 2026-12-15 vendor-state
        backup). It carries no UID, so it is accepted only for a unit that
        already has a backup made by the tool (with the UID read), and only
        if its settings, flag page (apart from the flag) and user system data
        equal that backup's. Recorded as imported, with its source."""
        if len(flash) != FLASH_SIZE or len(usd) != USD_SIZE:
            raise ValueError(f"an import needs a {FLASH_SIZE}-byte flash read and a {USD_SIZE}-byte "
                             "user system data read")
        if not re_stamp(taken):
            raise ValueError("--taken must be YYYYmmdd-HHMMSS (when the read was made)")
        own = [b for b in self.verified_backups(serial) if not b[1].get("imported")]
        if not own:
            raise ValueError(f"unit {serial} has no backup made by the tool: take 'a88 j6 backup' first, "
                             "so the import can be tied to this unit")
        if any(m["flash_sha256"] == sha(flash) and m["usd_sha256"] == sha(usd) for _, m, _, _ in
               self.verified_backups(serial)):
            raise ValueError("this read is already in the store")
        if not any(upper_equal(flash, f) and usd == u for _, _, f, u in own):
            raise ValueError("the settings, flag page or user system data differ from every backup the tool "
                             f"made of unit {serial}: not tied to this unit, refused")
        folder = os.path.join(self.unit_dir(serial), "backups", f"{taken}-imported")
        if os.path.exists(folder):
            raise FileExistsError(folder)
        os.makedirs(folder)
        open(os.path.join(folder, "flash.bin"), "wb").write(flash)
        open(os.path.join(folder, "usd.bin"), "wb").write(usd)
        json.dump({"imported": True}, open(os.path.join(folder, "status.json"), "w"))
        man = {"serial": serial, "time": taken, "flash_sha256": sha(flash), "usd_sha256": sha(usd),
               "imported": True, "source": source, "note": note,
               "tied_by": "settings, flag page and user system data equal a tool-made backup"}
        json.dump(man, open(os.path.join(folder, "manifest.json"), "w"), indent=1)
        return folder, man

    def add_backup(self, serial, flash, usd, status, extra=None):
        if len(flash) != FLASH_SIZE:
            raise ValueError(f"flash read is {len(flash)} bytes, not {FLASH_SIZE}")
        stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
        folder = os.path.join(self.unit_dir(serial), "backups", stamp)
        if os.path.exists(folder):
            raise FileExistsError(folder)
        os.makedirs(folder)
        open(os.path.join(folder, "flash.bin"), "wb").write(flash)
        open(os.path.join(folder, "usd.bin"), "wb").write(usd)
        json.dump(status, open(os.path.join(folder, "status.json"), "w"), indent=1)
        man = {"serial": serial, "time": stamp, "flash_sha256": sha(flash), "usd_sha256": sha(usd),
               "uid_serial_check": status.get("serial"), **(extra or {})}
        json.dump(man, open(os.path.join(folder, "manifest.json"), "w"), indent=1)
        return folder, man

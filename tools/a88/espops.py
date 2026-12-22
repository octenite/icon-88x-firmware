"""Probe setup of the a88 engine (T4): the ESP32 wireless DAP.
research/FLASH-TOOL-PLAN.md section 6, 7.7.

  probe esp ports                  USB serial adapters of the kinds ESP32
                                   boards use (no port opened)
  probe esp info [--port P] --go   identify: chip, MAC, secure boot and flash
                                   encryption (eFuse reads), flash size
  probe esp backup [--port P] --go identify, then the whole flash read into
                                   <home>/probes/<MAC>/backups/<stamp>/, and
                                   compared with the pinned probe firmware
  probe esp flash [--port P] --go --unwired
                                   identify, backup, then the pinned firmware
                                   written as documented (0x0, the merged
                                   image), read back and compared, reset
  probe esp restore BACKUP [--port P] --go --unwired
                                   a backup of THIS ESP32 written back whole

Opening the port resets the ESP32 into its ROM loader (DTR/RTS): every
command that opens it needs --go, and every exit resets it back into its
firmware. Only USB serial adapters are considered (never Bluetooth serial
ports); exactly one, or --port. Nothing is uploaded to a chip (the flasher
stub) before it is accepted: a classic ESP32 with secure boot and flash
encryption off.

Never (the ESP32's own lock-out configuration, as the AT32's FAP/EPP/sLib):
eFuses are never written (espefuse is never imported); no flash
encryption, no secure boot, no flash-status-register writes, no whole-chip
erase, no --force. tools/a88/test_t4.py checks this file for those names.
"""
import contextlib
import datetime
import hashlib
import json
import os

import hw
import resources

FIRMWARE = "debug-probe/firmware_esp32/wireless_esp_dap_full.bin"   # v0.5.0, zip F0797017...
PARTS = {   # the merged image's members (checked equal to the release zip's)
    "bootloader": (0x1000, "debug-probe/firmware_esp32/bootloader/bootloader.bin"),
    "partition table": (0x8000, "debug-probe/firmware_esp32/partition_table/partition-table.bin"),
    "app": (0x10000, "debug-probe/firmware_esp32/wireless_esp_dap_app.bin"),
}
MIN_FLASH = 2 * 1024 * 1024        # the image header says 2 MB; partitions end at 0x187000
# USB serial adapters used on ESP32 DevKit boards (VID, PID)
BRIDGES = {(0x10C4, 0xEA60): "CP210x", (0x1A86, 0x7523): "CH340", (0x1A86, 0x55D4): "CH9102",
           (0x1A86, 0x55D3): "CH343", (0x0403, 0x6001): "FTDI FT232R", (0x0403, 0x6015): "FTDI FT-X"}
FAST_BAUD = 460800
ESPTOOL_VERSION = "5.7.0"          # the version this code was written and checked against
# what RealESP uses on esptool's loader object (test_t4 checks they exist)
LOADER_NAMES = ("CHIP_NAME", "get_chip_description", "read_mac", "get_secure_boot_enabled",
                "get_flash_encryption_enabled", "change_baud")


class Refused(Exception):
    pass


def _sha(b):
    return hashlib.sha256(b).hexdigest()


# --- backends -----------------------------------------------------------------

class _Sink:
    """esptool prints to stdout; in the engine its lines become progress
    events (a --json stream must carry JSON only)."""

    def __init__(self, log):
        self.log, self.buf = log, ""

    def write(self, s):
        self.buf += s
        while "\n" in self.buf:
            line, self.buf = self.buf.split("\n", 1)
            if line.strip():
                self.log(line.rstrip())

    def flush(self):
        pass


class RealESP:
    """esptool's public API (esptool.cmds): reads, and the one write.
    The constructor connects and identifies (ROM loader, eFuse reads);
    prepare() (the flasher stub, flash attach, faster baud) is called only
    once the chip and its security state are accepted."""

    def __init__(self, port, log):
        import esptool
        if getattr(esptool, "__version__", None) != ESPTOOL_VERSION:
            raise Refused(f"esptool {getattr(esptool, '__version__', '?')} is not the checked {ESPTOOL_VERSION}")
        from esptool.cmds import detect_chip
        self.log, self.esp, self.flash_size = log, None, None
        self.esp = self._quiet(detect_chip, port, baud=115200)          # resets into the ROM loader
        self.chip_name = self.esp.CHIP_NAME
        self.description = self._quiet(self.esp.get_chip_description)
        self.mac = ":".join(f"{b:02x}" for b in self._quiet(self.esp.read_mac))
        self.secure_boot = bool(self._quiet(self.esp.get_secure_boot_enabled))
        self.flash_encryption = bool(self._quiet(self.esp.get_flash_encryption_enabled))

    def _quiet(self, fn, *a, **k):
        with contextlib.redirect_stdout(_Sink(self.log)):
            return fn(*a, **k)

    def prepare(self):
        from esptool.cmds import run_stub, attach_flash, detect_flash_size, flash_size_bytes
        self.esp = self._quiet(run_stub, self.esp)
        self._quiet(attach_flash, self.esp)
        size = self._quiet(detect_flash_size, self.esp)
        self.flash_size = flash_size_bytes(size) if size else 0
        self._quiet(self.esp.change_baud, FAST_BAUD)

    def read(self, addr, size):
        from esptool.cmds import read_flash
        return self._quiet(read_flash, self.esp, addr, size, output=None, no_progress=True)

    def write_image(self, data):
        """The documented write: the merged image (or a backup) at 0x0, flash
        mode/frequency/size kept. esptool checks the MD5 of what it wrote."""
        from esptool.cmds import write_flash
        self._quiet(write_flash, self.esp, [(0, data)])

    def reset(self):
        from esptool.cmds import reset_chip
        if self.esp is not None:
            self._quiet(reset_chip, self.esp, "hard-reset")

    def close(self):
        try:
            self.esp._port.close()
        except Exception:  # noqa: BLE001
            pass


class MockESP:
    """A file-backed ESP32 for the tests: <state>/chip.json, flash.bin,
    optional fail (the write stops half way) and corrupt (one bit wrong).
    ops.log records connect, stub, read, write, reset."""

    def __init__(self, port, log):
        self.d = hw.MODE["mock_esp"]
        c = json.load(open(os.path.join(self.d, "chip.json")))
        if port != c.get("board_on", "COM5"):                       # the port the mock ESP32 is on
            raise Refused(f"mock: no ESP32 answers on {port}")
        self.chip_name, self.description, self.mac = c["chip"], c["description"], c["mac"]
        self.secure_boot, self.flash_encryption = c.get("secure_boot", False), c.get("flash_encryption", False)
        self._size, self.flash_size = c["flash_size"], None
        self._log("connect " + port)

    def _log(self, s):
        open(os.path.join(self.d, "ops.log"), "a").write(s + "\n")

    def _flash(self):
        return bytearray(open(os.path.join(self.d, "flash.bin"), "rb").read())

    def prepare(self):
        self._log("stub")
        self.flash_size = self._size

    def read(self, addr, size):
        self._log(f"read {addr:#x} {size:#x}")
        return bytes(self._flash()[addr:addr + size])

    def write_image(self, data):
        self._log(f"write 0x0 {len(data):#x}")
        f = self._flash()
        if os.path.exists(os.path.join(self.d, "fail")):
            os.remove(os.path.join(self.d, "fail"))
            half = len(data) // 2
            f[:half] = data[:half]
            f[half:len(data)] = b"\xff" * (len(data) - half)       # erased, not yet written
            open(os.path.join(self.d, "flash.bin"), "wb").write(f)
            raise IOError("mock: the serial link dropped during the write")
        f[:len(data)] = data
        if os.path.exists(os.path.join(self.d, "corrupt")):
            os.remove(os.path.join(self.d, "corrupt"))
            f[0x10000 + 1000] ^= 0x01
        open(os.path.join(self.d, "flash.bin"), "wb").write(f)

    def reset(self):
        self._log("reset")

    def close(self):
        pass


def ports():
    """[{'device','vid','pid','bridge','desc'}] of the USB serial adapters
    present that ESP32 boards use. No port is opened."""
    if hw.MODE["esp"] == "mock":
        raw = [(p["device"], p.get("vid"), p.get("pid"), p.get("desc", ""))
               for p in json.load(open(os.path.join(hw.MODE["mock_esp"], "chip.json"))).get("ports", [])]
    elif hw.real_esp_allowed():
        from serial.tools import list_ports
        raw = [(p.device, p.vid, p.pid, p.description) for p in list_ports.comports()]
    else:
        hw._blocked()
    return [{"device": dev, "vid": vid, "pid": pid, "bridge": BRIDGES[(vid, pid)], "desc": desc}
            for dev, vid, pid, desc in raw if vid is not None and (vid, pid) in BRIDGES]


def pick_port(port=None):
    found = ports()
    if port:
        if port not in [p["device"] for p in found]:
            raise Refused(f"{port} is not a USB serial adapter of the kinds ESP32 boards use (found: "
                          f"{', '.join(p['device'] for p in found) or 'none'})")
        return port
    if len(found) != 1:
        raise Refused(f"exactly one USB serial adapter must be present, or name it with --port (found: "
                      f"{', '.join(p['device'] + ' ' + p['bridge'] for p in found) or 'none'})")
    return found[0]["device"]


def connect(port, log):
    if hw.MODE["esp"] == "mock":
        return MockESP(port, log)
    if not hw.real_esp_allowed():
        hw._blocked()
    return RealESP(port, log)


# --- checks -------------------------------------------------------------------

def firmware():
    """The pinned merged image and its members, checked against each other."""
    paths = [FIRMWARE] + [p for _, p in PARTS.values()]
    resources.verify([os.path.join(hw.ROOT, p) for p in paths])
    img = open(os.path.join(hw.ROOT, FIRMWARE), "rb").read()
    for name, (off, p) in PARTS.items():
        part = open(os.path.join(hw.ROOT, p), "rb").read()
        if img[off:off + len(part)] != part:
            raise Refused(f"the pinned image does not hold the pinned {name} at {off:#x}")
    return img


def compare_parts(read_at, img=None):
    """{part: equal?} for the firmware's three members, read from the ESP32
    (the NVS and PHY areas between them change at run time: not compared)."""
    img = img if img is not None else firmware()
    out = {}
    for name, (off, p) in PARTS.items():
        n = os.path.getsize(os.path.join(hw.ROOT, p))
        out[name] = read_at(off, n) == img[off:off + n]
    return out


def identify(out, esp):
    info = {"chip": esp.chip_name, "description": esp.description, "mac": esp.mac,
            "secure_boot": esp.secure_boot, "flash_encryption": esp.flash_encryption, "flash_size": None}
    out.info(f"{esp.description}, MAC {esp.mac}, secure boot {'ON' if esp.secure_boot else 'off'}, "
             f"flash encryption {'ON' if esp.flash_encryption else 'off'}")
    return info


def require_chip(info):
    """Before anything is uploaded: the classic ESP32 only, with secure boot
    and flash encryption off (a plain image would not start, and the tool
    never touches those eFuses)."""
    if info["chip"] != "ESP32":
        raise Refused(f"this is an {info['chip']}, not a classic ESP32: the pinned firmware is for the ESP32 only")
    if info["secure_boot"] or info["flash_encryption"]:
        raise Refused("secure boot or flash encryption is enabled on this ESP32: the tool writes nothing to it "
                      "and never changes eFuses")


def prepare(out, esp, info):
    """The flasher stub and the flash size, after require_chip."""
    esp.prepare()
    info["flash_size"] = esp.flash_size
    out.info(f"flash {esp.flash_size // 1024} KB")
    if esp.flash_size < MIN_FLASH:
        raise Refused(f"flash {esp.flash_size} bytes: the firmware needs {MIN_FLASH}")


def probe_dir(home, mac):
    return os.path.join(home, "probes", mac.replace(":", "").upper())


def _backup(out, home, esp, info):
    out.step(f"reading the whole flash ({info['flash_size'] // 1024} KB) of the ESP32 {info['mac']}")
    data = esp.read(0, info["flash_size"])
    if len(data) != info["flash_size"]:
        raise Refused("the flash read is short")
    again = esp.read(0, 0x20000)                              # a second read of the start: the link is stable
    if again != data[:0x20000]:
        raise Refused("two reads differ: check the USB cable and read again")
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S-%f")[:-3]
    d = os.path.join(probe_dir(home, info["mac"]), "backups", stamp)
    os.makedirs(d)
    open(os.path.join(d, "flash.bin"), "wb").write(data)
    man = dict(info, time=stamp, flash_sha256=_sha(data))
    json.dump(man, open(os.path.join(d, "manifest.json"), "w"), indent=1)
    out.info(f"ESP32 flash saved: {d} (sha256 {_sha(data)[:16]})")
    return d, data


@contextlib.contextmanager
def session(out, port, go, what):
    """Open, yield the ESP32, and on EVERY exit reset it into its firmware
    (a refusal or an error would otherwise leave it in its ROM loader, off
    the network) and close the port."""
    if not go:
        raise Refused(f"{what} opens the serial port, which resets the ESP32 into its ROM loader: add --go")
    p = pick_port(port)
    out.info(f"USB serial adapter on {p}")
    try:
        esp = connect(p, out.progress)
    except Refused:
        raise
    except Exception as e:  # noqa: BLE001
        raise Refused(f"no ESP32 answered on {p} ({type(e).__name__}: {e}). Check the USB cable; on some boards "
                      "hold BOOT while connecting. Unplug and replug the ESP32 to restart its firmware.")
    try:
        yield esp
    finally:
        try:
            esp.reset()
        except Exception:  # noqa: BLE001
            out.warn("the ESP32 could not be reset: unplug and replug it to restart its firmware")
        esp.close()


def info(out, port=None, go=False):
    with session(out, port, go, "probe esp info") as esp:
        i = identify(out, esp)
        try:
            require_chip(i)
            prepare(out, esp, i)
            i["writable"] = True
        except Refused as e:
            i["writable"] = False
            out.warn(str(e))
    return out.result(True, f"{i['description']}, MAC {i['mac']}", **i)


def backup(out, home, port=None, go=False):
    with session(out, port, go, "probe esp backup") as esp:
        i = identify(out, esp)
        if i["chip"] != "ESP32":
            raise Refused(f"this is an {i['chip']}: the tool handles the classic ESP32 only")
        prepare(out, esp, i)
        d, data = _backup(out, home, esp, i)
    cmp = compare_parts(lambda a, n: data[a:a + n])
    for k, v in cmp.items():
        out.info(f"{k}: {'equal to' if v else 'differs from'} the pinned probe firmware (v0.5.0)")
    return out.result(True, "ESP32 backup saved", folder=d, mac=i["mac"], firmware_equal=all(cmp.values()),
                      parts=cmp)


def _write(out, home, esp, i, image, label, full_compare):
    require_chip(i)
    prepare(out, esp, i)
    if len(image) > i["flash_size"]:
        raise Refused("the image is larger than the flash")
    d, before = _backup(out, home, esp, i)
    out.step(f"writing {label} ({len(image)} bytes at 0x0); do not unplug the ESP32")
    try:
        esp.write_image(image)
    except Exception as e:  # noqa: BLE001
        raise Refused(f"the write stopped ({type(e).__name__}: {e}). The ESP32 cannot be bricked by this: its ROM "
                      "loader is in mask ROM. Unplug and replug it, then run 'a88 probe esp restore "
                      f"{os.path.basename(d)} --go --unwired' or 'a88 probe esp flash --go --unwired' again.")
    out.step("reading back and comparing")
    if full_compare:
        ok = {"whole image": esp.read(0, len(image)) == image}
    else:
        ok = compare_parts(lambda a, n: esp.read(a, n), image)
    for k, v in ok.items():
        out.progress(("PASS " if v else "FAIL ") + f"{k} equals what was written")
    if not all(ok.values()):
        raise Refused("the read-back differs from what was written: write again (the ESP32 can always be "
                      "rewritten; its ROM loader is in mask ROM)")
    return d


def flash(out, home, port=None, go=False, unwired=False):
    if go and not unwired:
        raise Refused("confirm the ESP32 is NOT wired to the keyboard's J6 (--unwired): its pins toggle while "
                      "it is flashed")
    img = firmware()
    with session(out, port, go, "probe esp flash") as esp:
        i = identify(out, esp)
        d = _write(out, home, esp, i, img, "the pinned probe firmware (wireless-esp8266-dap v0.5.0)", False)
    out.info("next: the ESP32 restarts and joins the hotspot 'DAP'; then 'a88 probe find' (its MAC should be "
             f"{i['mac']})")
    return out.result(True, "probe firmware written and checked", mac=i["mac"], backup=d)


def restore(out, home, name, port=None, go=False, unwired=False):
    if go and not unwired:
        raise Refused("confirm the ESP32 is NOT wired to the keyboard's J6 (--unwired)")
    with session(out, port, go, "probe esp restore") as esp:
        i = identify(out, esp)
        src = os.path.join(probe_dir(home, i["mac"]), "backups", name)
        if not os.path.exists(os.path.join(src, "manifest.json")):
            raise Refused(f"no backup {name} of this ESP32 ({i['mac']}): backups are per ESP32")
        man = json.load(open(os.path.join(src, "manifest.json")))
        data = open(os.path.join(src, "flash.bin"), "rb").read()
        if _sha(data) != man["flash_sha256"] or man["mac"] != i["mac"] or len(data) != man["flash_size"]:
            raise Refused(f"backup {name} does not match its manifest or this ESP32")
        d = _write(out, home, esp, i, data, f"backup {name}", True)
    return out.result(True, f"ESP32 backup {name} written back and checked", mac=i["mac"], backup=d)

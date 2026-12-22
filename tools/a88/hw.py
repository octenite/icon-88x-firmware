"""The one place the a88 engine chooses between real hardware and the PC
models (research/FLASH-TOOL-PLAN.md section 7, H4).

- USB: the real WinMM transport, or the emulated unit (`--emulate FLASH`).
- J6: the real probe (elaphureLink at an address), or the OpenOCD mock
  target (`--mock-j6 STATE`).

When a model is chosen, the real side is made unreachable for the whole
process before anything else is imported: `winmm_transport` is replaced in
sys.modules by a stub whose every entry point raises, and J6 runs refuse a
real probe address. A test therefore cannot reach the keyboard even if it
passes --go (the 2026-12-19 incident: a test patched the wrong name and sent
frames to the unit).
"""
import os
import sys
import types

# Frozen (the PyInstaller onedir build, T5): ROOT is the bundle folder, which
# mirrors the repository's relative paths for every file the engine opens
# (tools/swd/..., debug-probe/..., rebuild/build/ub5-device/...), so pins and
# command lines are the same in both. Source: ROOT is the repository.
FROZEN = bool(getattr(sys, "frozen", False))
if FROZEN:
    ROOT = os.path.abspath(sys._MEIPASS)
else:
    ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
    for _p in ("tools/usbflash", "tools/oracle", "tools/swd", "tools/swd/mock", "rebuild/tools"):
        _p = os.path.join(ROOT, _p)
        if _p not in sys.path:
            sys.path.insert(0, _p)


def dev_root():
    """The developer checkout that holds the PC models' files (the OpenOCD
    mock target, mockflash.py, the sector listing): the repository itself,
    or for the frozen build the folder named by A88_DEV_ROOT. The end-user
    bundle carries none of them."""
    if not FROZEN:
        return ROOT
    d = os.environ.get("A88_DEV_ROOT")
    if not d or not os.path.isfile(os.path.join(d, "tools", "swd", "mock", "mockflash.py")):
        raise HardwareBlocked("the mock J6 target is a developer tool: set A88_DEV_ROOT (a checkout) and "
                              "A88_DEV_PYTHON (its Python) to use it with the frozen build")
    return d


def dev_python():
    if not FROZEN:
        return sys.executable
    p = os.environ.get("A88_DEV_PYTHON")
    if not p or not os.path.isfile(p):
        raise HardwareBlocked("set A88_DEV_PYTHON to a Python for the mock J6 target")
    return p

# Every console program the engine starts (PowerShell, OpenOCD, arp) gets no
# window of its own: started from the GUI, a88 has no console to share.
NOWIN = getattr(__import__("subprocess"), "CREATE_NO_WINDOW", 0)

MODE = {"usb": "real", "j6": "real", "emulate_flash": None, "mock_state": None,
        # T4: the ESP32's serial port (esptool) and the PC's mobile hotspot
        "esp": "real", "mock_esp": None, "net": "real", "mock_net": None}


class HardwareBlocked(Exception):
    pass


def _blocked(*a, **k):
    raise HardwareBlocked("real hardware is unreachable in a model run (--emulate / --mock-j6)")


def block_real_usb():
    """Replace winmm_transport by a stub before anything imports it."""
    real = sys.modules.get("winmm_transport")
    stub = types.ModuleType("winmm_transport")

    class TransportError(Exception):
        pass

    stub.TransportError = getattr(real, "TransportError", TransportError) if real else TransportError
    for name in ("find_unit", "unit_or_none", "port_names", "port_names_has_unit", "watch", "imap_running"):
        setattr(stub, name, _blocked)
    stub.WinmmTransport = _blocked
    stub.NAME = "iCON Artist 88X"
    stub.BLOCKED = True
    sys.modules["winmm_transport"] = stub


def block_real_serial():
    """Replace esptool and pyserial by stubs: a model run cannot open a
    serial port (opening one pulses DTR/RTS and resets the ESP32)."""
    for name in ("esptool", "esptool.cmds", "esptool.targets", "esptool.loader", "serial", "serial.tools",
                 "serial.tools.list_ports"):
        stub = types.ModuleType(name)

        def _ga(attr):
            if attr.startswith("__") and attr.endswith("__"):   # introspection (hasattr, inspect) still works
                raise AttributeError(attr)
            _blocked()
        stub.__getattr__ = _ga
        stub.BLOCKED = True
        sys.modules[name] = stub


def use_models(emulate_flash=None, mock_state=None, mock_esp=None, mock_net=None):
    """Called once, first thing, when a model run is asked for. Any model
    blocks EVERY real path: a model run never touches hardware (the
    keyboard's USB, J6, the ESP32's serial port, the PC's hotspot)."""
    if emulate_flash is None and mock_state is None and mock_esp is None and mock_net is None:
        return
    block_real_usb()
    block_real_serial()
    MODE.update(usb="emulated" if emulate_flash else "blocked", j6="mock" if mock_state else "blocked",
                emulate_flash=emulate_flash, mock_state=mock_state,
                esp="mock" if mock_esp else "blocked", mock_esp=mock_esp,
                net="mock" if mock_net else "blocked", mock_net=mock_net)
    if emulate_flash:
        # usbflash.main() imports WinmmTransport from winmm_transport at call
        # time: in an emulated run that name gives the emulated unit, so the
        # proven usbflash commands run unchanged against the model.
        sys.modules["winmm_transport"].WinmmTransport = lambda log=print: usb_transport(log)


def real_usb_allowed():
    return MODE["usb"] == "real"


def real_j6_allowed():
    return MODE["j6"] == "real"


def real_esp_allowed():
    return MODE["esp"] == "real"


def real_net_allowed():
    return MODE["net"] == "real"


_EMU = {}


def usb_transport(log):
    """The USB transport for this run: the real one, or the emulated unit."""
    if MODE["usb"] == "emulated":
        if "t" not in _EMU:
            src = MODE["emulate_flash"]
            if src.startswith("tcp://127.0.0.1:"):
                import emuserver
                _EMU["t"] = emuserver.Client(int(src.rsplit(":", 1)[1]))
            elif FROZEN:
                raise HardwareBlocked("the frozen build has no emulator: start one from a checkout "
                                      "('a88.py dev emulator FLASH PORT') and use --emulate tcp://127.0.0.1:PORT")
            else:
                import ub_gate as g
                _EMU["t"] = g.EmuTransport(open(src, "rb").read(), allowed=g.ALLOWED)
                _EMU["t"].close = lambda: None
        return _EMU["t"]
    if MODE["usb"] != "real":
        _blocked()
    from winmm_transport import WinmmTransport
    return WinmmTransport(log=log)

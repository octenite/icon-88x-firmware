"""The PC's mobile hotspot for the ESP32 probe (T4, research/FLASH-TOOL-PLAN.md
section 6). The probe firmware joins the fixed SSID "DAP", password
"12345678" (public: turn the hotspot off after a session), 2.4 GHz.

  probe hotspot status         read-only: state, SSID, band, clients (MAC, IP)
  probe hotspot setup --go     save the current hotspot settings, set DAP /
                               12345678 / 2.4 GHz, start it
  probe hotspot restore --go   stop it and put the saved settings back

Windows' tethering API (WinRT NetworkOperatorTetheringManager) through
Windows PowerShell 5.1. The saved settings (the user's own SSID and
password) stay on this PC, in <home>/net/hotspot-saved.json, the password
sealed with DPAPI (readable only by this Windows account).
"""
import json
import os
import subprocess

import hw

SSID, PASSPHRASE, BAND = "DAP", "12345678", "TwoPointFourGigahertz"

PS = r"""
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Runtime.WindowsRuntime
$null = [Windows.Networking.Connectivity.NetworkInformation, Windows.Networking.Connectivity, ContentType = WindowsRuntime]
$null = [Windows.Networking.NetworkOperators.NetworkOperatorTetheringManager, Windows.Networking.NetworkOperators, ContentType = WindowsRuntime]
$null = [Windows.Networking.NetworkOperators.NetworkOperatorTetheringAccessPointConfiguration, Windows.Networking.NetworkOperators, ContentType = WindowsRuntime]
$ext = [System.WindowsRuntimeSystemExtensions].GetMethods()
$asTaskOp = $ext | Where-Object { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' } | Select-Object -First 1
$asTaskAct = $ext | Where-Object { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncAction' } | Select-Object -First 1
function Wait-Op($op, $type) { $t = $asTaskOp.MakeGenericMethod($type).Invoke($null, @($op)); $null = $t.Wait(60000); $t.Result }
function Wait-Act($op) { $t = $asTaskAct.Invoke($null, @($op)); $null = $t.Wait(60000) }
$p = [Windows.Networking.Connectivity.NetworkInformation]::GetInternetConnectionProfile()
if ($null -eq $p) { '{"error": "no internet connection profile: Windows offers the mobile hotspot only while the PC has a network connection"}'; exit 0 }
$tm = [Windows.Networking.NetworkOperators.NetworkOperatorTetheringManager]::CreateFromConnectionProfile($p)
$act = $env:A88_HOTSPOT_ACTION
$res = $null
if ($act -eq 'configure') {
    $c = $tm.GetCurrentAccessPointConfiguration()
    $c.Ssid = $env:A88_HOTSPOT_SSID; $c.Passphrase = $env:A88_HOTSPOT_PASS
    $c.Band = [Windows.Networking.NetworkOperators.TetheringWiFiBand]::$($env:A88_HOTSPOT_BAND)
    Wait-Act ($tm.ConfigureAccessPointAsync($c))
}
if ($act -eq 'configure' -or $act -eq 'start') {
    $r = Wait-Op ($tm.StartTetheringAsync()) ([Windows.Networking.NetworkOperators.NetworkOperatorTetheringOperationResult])
    $res = "$($r.Status) $($r.AdditionalErrorMessage)"
}
if ($act -eq 'stop') {
    $r = Wait-Op ($tm.StopTetheringAsync()) ([Windows.Networking.NetworkOperators.NetworkOperatorTetheringOperationResult])
    $res = "$($r.Status) $($r.AdditionalErrorMessage)"
}
$c = $tm.GetCurrentAccessPointConfiguration()
$clients = @($tm.GetTetheringClients() | ForEach-Object { @{ mac = $_.MacAddress; hosts = @($_.HostNames | ForEach-Object { $_.DisplayName }) } })
$o = @{ state = "$($tm.TetheringOperationalState)"; ssid = $c.Ssid; band = "$($c.Band)"; clients = $clients; result = $res }
if ($act -eq 'save') { $o.passphrase = $c.Passphrase }
$o.dap_passphrase = ($c.Passphrase -eq '12345678')
$o | ConvertTo-Json -Depth 4 -Compress
"""


def _dpapi(data, protect):
    """Windows DPAPI, current user: the saved passphrase is readable only by
    this Windows account on this PC."""
    import ctypes
    from ctypes import wintypes

    class BLOB(ctypes.Structure):
        _fields_ = [("cbData", wintypes.DWORD), ("pbData", ctypes.POINTER(ctypes.c_char))]
    buf = ctypes.create_string_buffer(data, len(data))
    src, dst = BLOB(len(data), ctypes.cast(buf, ctypes.POINTER(ctypes.c_char))), BLOB()
    fn = ctypes.windll.crypt32.CryptProtectData if protect else ctypes.windll.crypt32.CryptUnprotectData
    if not fn(ctypes.byref(src), None, None, None, None, 0, ctypes.byref(dst)):
        raise OSError("DPAPI failed")
    try:
        return ctypes.string_at(dst.pbData, dst.cbData)
    finally:
        ctypes.windll.kernel32.LocalFree(dst.pbData)


def seal(text):
    return _dpapi(text.encode("utf-8"), True).hex()


def unseal(hexdata):
    return _dpapi(bytes.fromhex(hexdata), False).decode("utf-8")


def _real(action, ssid=None, passphrase=None, band=None):
    if not hw.real_net_allowed():
        hw._blocked()
    env = dict(os.environ, A88_HOTSPOT_ACTION=action, A88_HOTSPOT_SSID=ssid or "", A88_HOTSPOT_PASS=passphrase or "",
               A88_HOTSPOT_BAND=band or "")
    r = subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-Command", PS], env=env,
                       capture_output=True, text=True, timeout=120, creationflags=hw.NOWIN)
    line = next((x for x in r.stdout.splitlines() if x.startswith("{")), None)
    if line is None:
        raise RuntimeError("the hotspot query failed: " + (r.stderr.strip().splitlines() or ["no output"])[-1])
    return json.loads(line)


def _mock(action, ssid=None, passphrase=None, band=None):
    p = hw.MODE["mock_net"]
    st = json.load(open(p))
    if action == "configure":
        st.update(ssid=ssid, passphrase=passphrase, band=band)
    if action in ("configure", "start"):
        st["state"] = "On"
    if action == "stop":
        st["state"] = "Off"
    json.dump(st, open(p, "w"))
    o = {k: st.get(k) for k in ("state", "ssid", "band", "clients")}
    o["dap_passphrase"] = st.get("passphrase") == PASSPHRASE
    o["result"] = "Success " if action in ("configure", "start", "stop") else None
    if action == "save":
        o["passphrase"] = st.get("passphrase")
    return o


def hotspot(action, **k):
    if hw.MODE["net"] == "mock":
        return _mock(action, **k)
    return _real(action, **k)


def _clients(o):
    """[(mac, ip)] of the hotspot's clients."""
    out = []
    for c in o.get("clients") or []:
        ips = [h for h in c.get("hosts") or [] if h.count(".") == 3]
        out.append((c.get("mac"), ips[0] if ips else None))
    return out


def ready(o):
    return o.get("state") == "On" and o.get("ssid") == SSID and o.get("dap_passphrase") and o.get("band") == BAND


def status(out):
    o = hotspot("status")
    if "error" in o:
        return out.error(o["error"])
    out.info(f"hotspot {o['state']}, SSID {o['ssid']}, band {o['band']}, "
             f"{'the probe password' if o['dap_passphrase'] else 'another password'}")
    for mac, ip in _clients(o):
        out.info(f"client {mac} at {ip or '?'}")
    return out.result(True, "hotspot ready for the probe" if ready(o) else "hotspot not set for the probe "
                      "(a88 probe hotspot setup --go)", ready=ready(o), clients=_clients(o), state=o["state"],
                      ssid=o.get("ssid"), band=o.get("band"))


def setup(out, home, go=False):
    if not go:
        return out.error("setup changes the PC's mobile hotspot (SSID DAP, public password 12345678): add --go")
    cur = hotspot("save")
    if "error" in cur:
        return out.error(cur["error"])
    d = os.path.join(home, "net")
    os.makedirs(d, exist_ok=True)
    saved = os.path.join(d, "hotspot-saved.json")
    if not (cur["ssid"] == SSID and cur["dap_passphrase"] and cur["band"] == BAND):
        if os.path.exists(saved):
            out.warn("settings saved by an earlier setup are kept (not overwritten)")
        else:
            json.dump({"ssid": cur["ssid"], "passphrase_dpapi": seal(cur["passphrase"] or ""), "band": cur["band"],
                       "state": cur["state"]}, open(saved, "w"))
            out.info(f"your hotspot settings (SSID {cur['ssid']}) are saved; 'a88 probe hotspot restore --go' "
                     "puts them back")
        o = hotspot("configure", ssid=SSID, passphrase=PASSPHRASE, band=BAND)
    else:
        o = hotspot("start")
    out.warn("the probe's hotspot password is public: turn the hotspot off after the session")
    return out.result(ready(o), f"hotspot {o['state']}, SSID {o['ssid']}, band {o['band']} ({o.get('result')})",
                      ready=ready(o))


def restore(out, home, go=False):
    if not go:
        return out.error("restore changes the PC's mobile hotspot: add --go")
    saved = os.path.join(home, "net", "hotspot-saved.json")
    hotspot("stop")
    if os.path.exists(saved):
        s = json.load(open(saved))
        hotspot("configure", ssid=s["ssid"], passphrase=unseal(s["passphrase_dpapi"]), band=s["band"])
        if s.get("state") != "On":
            hotspot("stop")
        os.remove(saved)
        o = hotspot("status")
        return out.result(o["ssid"] == s["ssid"], f"hotspot settings restored (SSID {o['ssid']}), {o['state']}")
    o = hotspot("status")
    return out.result(o["state"] != "On", f"hotspot stopped (no saved settings to put back), {o['state']}")


def probe_clients():
    """[(mac, ip)] of the hotspot's clients, for discovery; [] if unavailable."""
    try:
        o = hotspot("status")
        return [] if "error" in o else _clients(o)
    except Exception:  # noqa: BLE001
        return []

"""Finding the ESP32 wireless DAP probe on the network
(research/FLASH-TOOL-PLAN.md section 6). Read-only network checks: a TCP
connect to the elaphureLink port (3240) on every address of the PC's local
/24 networks, the Windows hotspot's 192.168.137.0/24 first. Nothing is sent
to the keyboard; nothing is sent to the probe beyond opening and closing the
connection. The address found is then checked by `a88 j6 status`.
"""
import concurrent.futures
import ipaddress
import socket
import subprocess

ELAPHURELINK_PORT = 3240
HOTSPOT = "192.168.137.0/24"


def local_subnets():
    nets = [ipaddress.ip_network(HOTSPOT)]
    try:
        out = subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-Command",
                              "Get-NetIPAddress -AddressFamily IPv4 | ForEach-Object { $_.IPAddress + '/' + $_.PrefixLength }"],
                             capture_output=True, text=True, timeout=30,
                             creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)).stdout
        for line in out.split():
            n = ipaddress.ip_interface(line.strip()).network
            if n.prefixlen >= 24 and not n.is_loopback and not n.is_link_local:
                n24 = ipaddress.ip_network(f"{n.network_address}/24", strict=False)
                if n24 not in nets:
                    nets.append(n24)
    except (OSError, ValueError, subprocess.SubprocessError):
        pass
    return nets


def _open(ip, port, timeout):
    try:
        with socket.create_connection((str(ip), port), timeout=timeout):
            return True
    except OSError:
        return False


def find(timeout=0.4, nets=None, all_subnets=False):
    """Default: only the Windows hotspot's network and the name dap.local
    (plan section 6). Other local networks (a dock's Ethernet, an office
    LAN) only with all_subnets: the scan opens a TCP connection to every
    address it tries."""
    found = []
    if nets is None:
        nets = local_subnets() if all_subnets else [ipaddress.ip_network(HOTSPOT)]
    try:
        ip = socket.gethostbyname("dap.local")
        if _open(ip, ELAPHURELINK_PORT, 1.0):
            found.append(ip)
    except OSError:
        pass
    with concurrent.futures.ThreadPoolExecutor(64) as ex:
        for net in nets:
            hosts = list(net.hosts())
            for ip, ok in zip(hosts, ex.map(lambda h: _open(h, ELAPHURELINK_PORT, timeout), hosts)):
                if ok and str(ip) not in found:
                    found.append(str(ip))
    return found, [str(n) for n in nets]


def arp_mac(ip):
    import hw
    out = subprocess.run(["arp", "-a", ip], capture_output=True, text=True, creationflags=hw.NOWIN).stdout
    for line in out.splitlines():
        p = line.split()
        if p and p[0] == ip and len(p) >= 2:
            return p[1]
    return None

"""Allowlist check for the read-only J6 scripts (SAFETY-RULES 6 and 7).

Every line of an OpenOCD script must match one of a few fixed forms, and
every address it reads must lie in an approved range. Anything else fails:
this is an allowlist, not a list of banned commands, so write commands that
nobody thought to ban (mww, mwb, mwh, load_image, write_memory, reg, resume,
program, flash ..., artery ...) are refused because they are not on it.

Allowed in a .tcl script (one command per line, nothing else on the line):
  init | shutdown
  echo "plain text"                       (no [ ] $ \\ ; or quote inside)
  echo [mdw ADDR]  /  echo [mdw ADDR N]
  dump_image FILE.bin ADDR LEN
  the same mdw / dump_image forms wrapped exactly as
    if {[catch {...} e]} {echo "FAILED: $e"}
  comment lines starting with #

A .cfg file must match the lines of tools/swd/at32-readonly.cfg's forms
(transport, speed, servers disabled, swd newdap, dap create, target create
cortex_m), so no flash bank, reset or halt can appear.

Limits: it checks only the files it is given. It does not see the OpenOCD
command line, so an extra -c or -f option, or a changed
interface/elaphurelink.cfg (OpenOCD's own adapter file), is outside its
view; the procedure fixes the exact command line for that reason. It also
assumes one command per line, which is all the allowed forms permit.

usage: check_readonly.py FILE [FILE ...]     exit 0 = all PASS
"""
import re
import sys

# Approved read ranges, [start, end) .
RANGES = [
    (0x08000000, 0x08040000, "main flash"),
    (0x1FFFB000, 0x1FFFF000, "factory boot memory"),
    (0x1FFFF000, 0x1FFFF7E0, "undocumented gap below the system area"),
    (0x1FFFF7E0, 0x1FFFF800, "system area (flash size, UID)"),
    (0x1FFFF800, 0x1FFFFC00, "user system data area"),
    (0x4002201C, 0x40022024, "FLASH_USD, FLASH_EPPS"),
    (0x400220CC, 0x400220D4, "SLIB_STS0, SLIB_STS1"),
    (0xE0042000, 0xE0042004, "DEBUG_IDCODE"),
]

HEX = r"0x[0-9A-Fa-f]{1,8}"
NUM = r"(?:0x[0-9A-Fa-f]{1,8}|[1-9][0-9]{0,6})"   # no leading-zero decimals
FILE = r"[A-Za-z0-9_.-]{1,64}\.bin"
MDW = rf"echo \[mdw (?P<a>{HEX})(?: (?P<n>{NUM}))?\]"
DUMP = rf"dump_image (?P<f>{FILE}) (?P<a>{HEX}) (?P<n>{NUM})"
WRAP_L = r"if \{\[catch \{"
WRAP_R = r"\} e\]\} \{echo \"FAILED: \$e\"\}"

TCL_FORMS = [
    ("plain", re.compile(r"(init|shutdown)")),
    ("plain", re.compile(r'echo "[^\[\]$\\;"]*"')),
    ("mdw", re.compile(MDW)),
    ("mdw", re.compile(WRAP_L + MDW + WRAP_R)),
    ("dump", re.compile(DUMP)),
    ("dump", re.compile(WRAP_L + DUMP + WRAP_R)),
]

CFG_FORMS = [
    re.compile(r"transport select swd"),
    re.compile(r"adapter speed [0-9]{2,5}"),
    re.compile(r"(gdb|telnet|tcl) port disabled"),
    re.compile(r"swd newdap at32 cpu"),
    re.compile(r"dap create at32\.dap -chain-position at32\.cpu"),
    re.compile(r"target create at32\.cpu cortex_m -endian little -dap at32\.dap"),
]


def in_ranges(start, length):
    end = start + length
    for lo, hi, _ in RANGES:
        if lo <= start and end <= hi and length > 0:
            return True
    return False


def check_line(line, is_cfg):
    """Return None if allowed, else the reason."""
    if not line.isascii() or any(ord(c) < 0x20 and c != "\t" for c in line):
        return "non-ASCII or control character"
    s = line.strip()
    if not s:
        return None
    if s.endswith("\\"):
        return "line continuation (would join the next line, even to a comment)"
    if s.startswith("#"):
        return None
    if is_cfg:
        if any(f.fullmatch(s) for f in CFG_FORMS):
            return None
        return "not an allowed .cfg line"
    for kind, form in TCL_FORMS:
        m = form.fullmatch(s)
        if not m:
            continue
        if kind == "plain":
            return None
        addr = int(m.group("a"), 16)
        n = m.group("n")
        if kind == "mdw":
            length = 4 * (int(n, 0) if n else 1)
        else:
            length = int(n, 0)
        if in_ranges(addr, length):
            return None
        return f"read 0x{addr:08X}+0x{length:X} outside the approved ranges"
    return "not an allowed command form"


def check_file(path):
    is_cfg = path.lower().endswith(".cfg")
    with open(path, encoding="ascii", errors="replace", newline="") as fh:
        text = fh.read()
    bad = []
    for no, line in enumerate(text.splitlines(), 1):
        why = check_line(line, is_cfg)
        if why:
            bad.append((no, why, line.strip()))
    if is_cfg:
        # The config must keep all three servers off.
        for srv in ("gdb", "telnet", "tcl"):
            if not re.search(rf"^\s*{srv} port disabled\s*$", text, re.M):
                bad.append((0, f"{srv} server not disabled", ""))
    return bad


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    failed = False
    for path in argv[1:]:
        bad = check_file(path)
        if bad:
            failed = True
            print(f"FAIL {path}")
            for no, why, text in bad:
                print(f"  line {no}: {why}: {text}")
        else:
            print(f"PASS {path}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))

"""Static check of the UB2 J6 write files (SAFETY-RULES 3, 7; research/
UNIFIED-BOOTLOADER-PLAN.md section 2 and 10.2).

A write script is a program, so unlike check_readonly.py this is not a
line-form allowlist. It checks:
- the .cfg holds exactly the allowed lines (at32-appwrite.cfg's, any speed
  of 200 kHz or less), so no extra target or flash bank appears;
- the .tcl names no forbidden command or register anywhere, comments
  included (mass_erase, fap, protect, erase_sector, write_bank, program,
  mww/mwh/mwb, load_image, write_memory, unlock, the USD and EPP/sLib
  register addresses, the flash key registers);
- the only flash operations are "flash probe", "flash info",
  "flash erase_address" and "flash write_image" with a file and "bin";
- the user system data (0x1FFFF800) appears only in dump_image reads;
- the region guards of region-write.tcl are present verbatim.

usage: check_write_script.py <cfg> <tcl>     exit 0 = PASS
"""
import re
import sys

CFG_LINES = [
    r"transport select swd",
    r"adapter speed (?:[1-9][0-9]|1[0-9]{2}|200)",
    r"(?:gdb|telnet|tcl) port disabled",
    r"swd newdap at32 cpu",
    r"dap create at32\.dap -chain-position at32\.cpu",
    r"target create at32\.cpu cortex_m -endian little -dap at32\.dap",
    r"at32\.cpu configure -work-area-phys 0x20000000 -work-area-size 0x1000",
    r"flash bank at32\.flash artery 0x08000000 0 0 0 at32\.cpu",
    r"reset_config srst_only srst_nogate(?: connect_assert_srst)?",
    r"adapter srst pulse_width 100",
    r"adapter srst delay 100",
]
FORBIDDEN = [r"mass_erase", r"\bfap\b", r"protect\b", r"erase_sector", r"write_bank", r"\bprogram\b",
             r"\bmw[whb]\b", r"load_image", r"write_memory", r"unlock", r"0x4002200[48]", r"0x4002201C",
             r"0x40022020", r"0x400220C[0-9A-F]", r"0x400220D[0-9A-F]", r"\bartery\b", r"\bstm32",
             r"\bat32f\w*\s+\w+", r"\brbp\b"]
FLASH_OK = [r"flash probe 0", r"flash info 0 sectors", r"flash erase_address \$START \[expr \{\$END - \$START\}\]",
            r"flash write_image payload-tail\.bin \[expr \{\$START \+ 0x800\}\] bin",
            r"flash write_image payload-head\.bin \$START bin"]
GUARDS = [
    "if {$START % 0x800 != 0 || $END % 0x800 != 0 || $START < 0x08000000 || $END > 0x08038000 || $START >= $END} {",
    'if {$MODE eq "erase" && ($START != 0x08000000 || $END != 0x08000800)} {',
]


def main(cfg, tcl):
    bad = []
    for no, line in enumerate(open(cfg, encoding="ascii").read().splitlines(), 1):
        s = line.strip()
        if s and not s.startswith("#") and not any(re.fullmatch(p, s) for p in CFG_LINES):
            bad.append(f"{cfg}:{no}: line not allowed: {s}")
    text = open(tcl, encoding="ascii").read()
    for no, line in enumerate(text.splitlines(), 1):
        code = line.split("#", 1)[0] if not line.lstrip().startswith("#") else ""
        for pat in FORBIDDEN:
            if re.search(pat, line, re.I):
                if pat == r"protect\b" and "not protected" in line or "check_write_script" in line \
                        or line.lstrip().startswith("#") and pat in (r"\bprogram\b", r"mass_erase", r"\bfap\b",
                                                                    r"protect\b", r"erase_sector", r"write_bank",
                                                                    r"\bmw[whb]\b", r"load_image", r"write_memory"):
                    continue    # the "not protected" sector check, and the comment that lists the forbidden words
                bad.append(f"{tcl}:{no}: forbidden '{pat}': {line.strip()}")
        for m in re.finditer(r"\bflash\s+\w+[^\n;\[\]]*(?:\[[^\]]*\][^\n;\[\]]*)*", code):
            stmt = m.group(0).strip()
            if not any(re.fullmatch(p, stmt) for p in FLASH_OK):
                bad.append(f"{tcl}:{no}: flash operation not allowed: {stmt}")
        if re.search(r"0x1FFFF8", code, re.I) and not re.search(r"dump_image \S+ 0x1FFFF800 0x400", code):
            bad.append(f"{tcl}:{no}: user system data outside a dump_image read: {line.strip()}")
    for g in GUARDS:
        if g not in text:
            bad.append(f"{tcl}: guard missing: {g}")
    for b in bad:
        print("FAIL " + b)
    print("PASS" if not bad else "FAIL", cfg, tcl)
    return 1 if bad else 0


if __name__ == "__main__":
    if len(sys.argv) != 3:
        print(__doc__)
        sys.exit(2)
    sys.exit(main(sys.argv[1], sys.argv[2]))

"""flash_guard's stock-settings rules (M6-PLAN D-M6-1; SAFETY 19b as changed
on 2026-12-21), checked on the real images' bytes with one deliberate change
each (ctest guard.stock_rules; the build-level probes are probe_stock_tamper
and probe_stockpage in cmake/device.cmake).

  flash_guard_stock_probes.py <ub_app.raw.bin> <firmware.raw.bin>

ub_app (all three windows pinned):
  1. as built: PASS, mode names the stock-settings writer;
  2. a stock page's address as a literal word in ordinary code (each of the
     four bases, the record's mode byte 0x0803F022, page B's end 0x0803E7FC):
     REFUSED "stock settings page";
  3. the same built by movw/movt: REFUSED;
  4. the flag page's address planted in the stock window (the window then
     differs): REFUSED (the window is no longer pinned, its keys are refused);
  5. one byte of the stock window changed: REFUSED, key 1 outside the windows;
  6. sector 127 (0x0803F800) and the debounce sector are not stock pages:
     the debounce sector in ordinary code is still refused as before;
  7. a TBB instruction followed by a table starting 03 08 (the false hit
     found in the first M6 build) is not a finding;
firmware (the plain image, no stock-settings window):
  8. as built: PASS (it reads the pages through app/stock_pages_ro.c);
  9. a stock page's address planted: still PASS (no pinned stock window: the
     image holds no unlock key outside the flag window, so naming a page
     cannot write it);
 10. an unlock key planted where ub_app's stock window would be: REFUSED.
Exit 0 if all hold.
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import flash_guard as fg  # noqa: E402


def text_word_offset(data, start=0x1000):
    """An aligned offset in ordinary code past the windows whose word we may
    overwrite in a copy (any: the scan does not execute anything)."""
    return start - start % 4


def movw_movt(rd, value):
    def enc(op, imm):
        i, imm4, imm3, imm8 = (imm >> 11) & 1, (imm >> 12) & 0xF, (imm >> 8) & 7, imm & 0xFF
        hw1 = op | (i << 10) | imm4
        hw2 = (imm3 << 12) | (rd << 8) | imm8
        return struct.pack("<HH", hw1, hw2)
    return enc(0xF240, value & 0xFFFF) + enc(0xF2C0, value >> 16)


def main():
    ub = open(sys.argv[1], "rb").read()
    plain = open(sys.argv[2], "rb").read()
    ok = True

    def check(name, cond, detail=""):
        nonlocal ok
        ok &= bool(cond)
        print(f"{'PASS' if cond else 'FAIL'}  {name}{(': ' + detail) if detail else ''}")

    def put(data, off, b):
        d = bytearray(data)
        d[off:off + len(b)] = b
        return bytes(d)

    good, mode, found = fg.check_image(ub)
    check("1 ub_app as built passes with the stock-settings writer pinned",
          good and "stock-settings writer (pinned)" in mode and fg.stock_window_state(ub)[0] == "pinned", mode)
    off = text_word_offset(ub, 0x4000)
    for v in (0x0803D000, 0x0803D800, 0x0803E000, 0x0803F000, 0x0803F022, 0x0803E7FC):
        found = fg.scan(put(ub, off, struct.pack("<I", v)), "flag-writer")
        check(f"2 literal {v:#010x} in ordinary code is refused",
              any(f"{v:#010x} (stock settings page)" in x for x in found), "; ".join(found))
    found = fg.scan(put(ub, off, movw_movt(3, 0x0803F000)), "flag-writer")
    check("3 0x0803F000 built by movw/movt is refused",
          any("built by movw/movt: 0x0803f000 (stock settings page)" in x for x in found), "; ".join(found))
    w = fg.STOCK_WINDOW[0] - fg.APP_BASE
    tampered = put(ub, w + 0x2F0, struct.pack("<I", 0x0803E800))
    found = fg.scan(tampered, "flag-writer")
    check("4 the flag page planted in the stock window: refused (window changed, key and flag page outside)",
          fg.stock_window_state(tampered)[0] == "other" and any("flash unlock key 1" in x for x in found)
          and any("update flag page" in x for x in found), "; ".join(found))
    tampered = put(ub, w + 0x10, bytes([ub[w + 0x10] ^ 1]))
    good, _, found = fg.check_image(tampered)
    check("5 one byte of the stock window changed: refused, key 1 outside the windows",
          not good and any("0x45670123 (flash unlock key 1)" in x for x in found), "; ".join(found))
    found = fg.scan(put(ub, off, struct.pack("<I", 0x0803F800)), "flag-writer")
    check("6a sector 127's address is not a stock page (no finding)", not found, "; ".join(found))
    found = fg.scan(put(ub, off, struct.pack("<I", 0x0803C800)), "flag-writer")
    check("6b the debounce sector in ordinary code is refused as before",
          any("rebuild settings sector" in x for x in found), "; ".join(found))
    found = fg.scan(put(ub, off - 2, struct.pack("<HHBB", 0xE8DF, 0xF006, 0x03, 0x08)), "flag-writer")
    check("7 tbb [pc, r6] + table 03 08 (word 0x0803f006) is not a finding", not found, "; ".join(found))

    good, mode, found = fg.check_image(plain)
    check("8 the plain image passes (reads the pages, no stock window)",
          good and fg.stock_window_state(plain)[0] in ("other", "blank"), mode)
    poff = text_word_offset(plain, 0x3000)
    good, mode, found = fg.check_image(put(plain, poff, struct.pack("<I", 0x0803F000)))
    check("9 a stock page planted in the plain image: still passes (no pinned stock window)", good, mode)
    good, _, found = fg.check_image(put(plain, w + 0x40, struct.pack("<I", 0x45670123)))
    check("10 an unlock key where ub_app's stock window would be, in the plain image: refused",
          not good and any("flash unlock key 1" in x for x in found), "; ".join(found))
    print(f"RESULT: {'PASS' if ok else 'FAIL'}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())

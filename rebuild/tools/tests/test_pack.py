"""Self-test for pack.py: valid images pass, each guard refuses its case.

Uses synthetic ELF and binary data only (no stock material)."""
import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import pack  # noqa: E402


def make_elf(segments):
    """Minimal ELF32 ARM with one PT_LOAD per (paddr, filesz)."""
    phoff, phentsize = 52, 32
    hdr = struct.pack("<16sHHIIIIIHHHHHH", b"\x7fELF\x01\x01\x01" + b"\0" * 9,
                      2, 40, 1, 0x08006101, phoff, 0, 0, 52, phentsize,
                      len(segments), 40, 0, 0)
    ph = b"".join(struct.pack("<8I", 1, 0, a, a, n, n, 5, 4) for a, n in segments)
    return hdr + ph


def make_raw(size, sp=0x20018000, reset=0x08006101):
    raw = bytearray(struct.pack("<II", sp, reset))
    raw += bytes(size - len(raw))
    return bytes(raw)


GOOD_NAME = "x_artist_88x_dev.bin"


class PackTest(unittest.TestCase):
    def ok(self, elf, raw, name=GOOD_NAME):
        return pack.pack(elf, raw, name)

    def refused(self, elf, raw, name=GOOD_NAME):
        with self.assertRaises(pack.PackError):
            pack.pack(elf, raw, name)

    def test_valid_image_is_padded(self):
        out = self.ok(make_elf([(0x08006000, 1000)]), make_raw(1000))
        self.assertEqual(len(out), 1024)
        self.assertEqual(out[1000:], b"\xff" * 24)

    def test_exact_limit_passes(self):
        out = self.ok(make_elf([(0x08006000, 131072)]), make_raw(131072))
        self.assertEqual(len(out), 131072)

    def test_oversize_raw_refused(self):
        self.refused(make_elf([(0x08006000, 1000)]), make_raw(131073))

    def test_segment_past_limit_refused(self):
        self.refused(make_elf([(0x08006000, 1000), (0x08026000, 4)]), make_raw(1000))

    def test_segment_in_bootloader_refused(self):
        self.refused(make_elf([(0x08005000, 1000)]), make_raw(1000))

    def test_segment_in_settings_refused(self):
        self.refused(make_elf([(0x08006000, 1000), (0x0803E800, 2)]), make_raw(1000))

    def test_wrong_base_refused(self):
        self.refused(make_elf([(0x08006200, 1000)]), make_raw(1000))

    def test_bad_sp_refused(self):
        self.refused(make_elf([(0x08006000, 1000)]), make_raw(1000, sp=0x08001000))

    def test_arm_mode_reset_refused(self):
        self.refused(make_elf([(0x08006000, 1000)]), make_raw(1000, reset=0x08006100))

    def test_reset_outside_image_refused(self):
        self.refused(make_elf([(0x08006000, 1000)]), make_raw(1000, reset=0x08000101))

    def test_name_refused(self):
        self.refused(make_elf([(0x08006000, 1000)]), make_raw(1000), "firmware.bin")
        self.refused(make_elf([(0x08006000, 1000)]), make_raw(1000), "x_artist_25x_dev.bin")
        self.refused(make_elf([(0x08006000, 1000)]), make_raw(1000), "x_artist_88x_dev.hex")


if __name__ == "__main__":
    unittest.main()

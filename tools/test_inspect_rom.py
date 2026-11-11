"""Negative input checks: prevent bad or wrong-region input reaching codegen."""
import hashlib
from pathlib import Path
import struct
import tempfile
import unittest

from inspect_rom import inspect


class RomInputTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.path = Path(self.directory.name) / "fixture.nds"

    def test_missing_file_is_reported(self):
        result = inspect(self.path)
        self.assertFalse(result["supported"])
        self.assertTrue(result["errors"])

    def test_truncated_header_is_rejected(self):
        self.path.write_bytes(b"MP HUNTERS")
        result = inspect(self.path)
        self.assertFalse(result["supported"])
        self.assertIn("shorter", result["errors"][0])

    def test_wrong_region_identified_without_modifying_file(self):
        fixture = bytearray(1024)
        fixture[:12] = b"MP HUNTERS\0\0"
        fixture[12:16] = b"AMHP"
        fixture[30] = 1
        struct.pack_into("<4I", fixture, 0x20, 512, 0x02000000, 0x02000000, 32)
        struct.pack_into("<4I", fixture, 0x30, 544, 0x02380000, 0x02380000, 32)
        self.path.write_bytes(fixture)
        result = inspect(self.path)
        self.assertFalse(result["supported"])
        self.assertEqual(result["actual"]["game_code"], "AMHP")
        self.assertEqual(result["actual"]["revision"], 1)
        self.assertEqual(result["actual"]["sha256"], hashlib.sha256(fixture).hexdigest())
        self.assertEqual(self.path.read_bytes(), fixture)

    def test_us_header_alone_cannot_pass(self):
        fixture = bytearray(512)
        fixture[:12] = b"MP HUNTERS\0\0"
        fixture[12:16] = b"AMHE"
        struct.pack_into("<4I", fixture, 0x20, 512, 0x02000000, 0x02000000, 32)
        self.path.write_bytes(fixture)
        result = inspect(self.path)
        self.assertFalse(result["supported"])
        self.assertTrue(any("outside" in error for error in result["errors"]))
        self.assertTrue(any("sha256" in error for error in result["errors"]))


if __name__ == "__main__":
    unittest.main()

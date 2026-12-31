"""Fail-closed checks for recovered code and dispatch metadata."""
import hashlib
import json
from pathlib import Path
import tempfile
import unittest

from generate_recovered_mph_banks import verify


SOURCE = '''static const uint8_t bytes[] = {0x01u,0x00u,0xa0u,0xe3u};
static const NdsStaticValidation guard = {0x02000000u, 4u, bytes, 0, 0u};
const NdsDispatchEntry g_dispatch_sample[] = {
    {0x02000000u, 0u, function, &guard},
};
const unsigned g_dispatch_sample_len = 1u;
'''


class RecoveryVerificationTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.folder = Path(self.temp.name)
        image = bytes.fromhex('0100a0e3')
        (self.folder / 'code-with-holes.bin').write_bytes(image)
        (self.folder / 'known-bytes.bin').write_bytes(b'\x01' * 4)
        (self.folder / 'recovered.toml').write_text(
            '[program]\nload_address = 0x02000000\nsize = 4\n'
            f'[identity]\nsha1 = "{hashlib.sha1(image).hexdigest()}"\n')
        (self.folder / 'dispatch.json').write_text(json.dumps([[0x02000000, 0, 0x02000000, 4]]))

    def test_exact_range_and_dispatch(self):
        self.assertEqual(verify(SOURCE, self.folder), (1, 1))

    def test_changed_code_rejected(self):
        with self.assertRaises(AssertionError):
            verify(SOURCE.replace('0x01u', '0x02u'), self.folder)

    def test_unknown_byte_rejected(self):
        (self.folder / 'known-bytes.bin').write_bytes(b'\x01\x01\x00\x01')
        with self.assertRaisesRegex(AssertionError, 'unknown bytes'):
            verify(SOURCE, self.folder)

    def test_wrong_mode_rejected(self):
        with self.assertRaisesRegex(AssertionError, 'Dispatch differs'):
            verify(SOURCE.replace('0u, function', '1u, function'), self.folder)

    def test_missing_dispatch_rejected(self):
        with self.assertRaisesRegex(AssertionError, 'Dispatch differs'):
            verify(SOURCE.replace('    {0x02000000u, 0u, function, &guard},', ''), self.folder)

    def test_wrong_table_length_rejected(self):
        with self.assertRaisesRegex(AssertionError, 'dispatch length'):
            verify(SOURCE.replace('_len = 1u', '_len = 2u'), self.folder)

    def test_duplicate_dispatch_rejected(self):
        row = '    {0x02000000u, 0u, function, &guard},'
        with self.assertRaisesRegex(AssertionError, 'Duplicate dispatch'):
            verify(SOURCE.replace(row, row + '\n' + row), self.folder)


if __name__ == '__main__':
    unittest.main()

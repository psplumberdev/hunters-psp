import struct
import unittest

from check_m5_memory import check_memory, sfo_memsize, USER_END, LARGE_USER_END, RUNTIME_RESERVE


def elf_with_segments(segments):
    data = bytearray(52 + 32 * len(segments))
    data[:6] = b'\x7fELF\x01\x01'
    struct.pack_into('<HH', data, 16, 2, 8)
    struct.pack_into('<I', data, 28, 52)
    struct.pack_into('<HH', data, 42, 32, len(segments))
    for i, (address, memory_size) in enumerate(segments):
        # Empty file-backed data deliberately exercises BSS accounting.
        struct.pack_into('<8I', data, 52 + i * 32,
                         1, 0, address, address, 0, memory_size, 7, 4096)
    return data


class MemoryBudgetTest(unittest.TestCase):
    def test_v10_requires_explicit_large_memory(self):
        elf = elf_with_segments([(0x08900018, 29782052)])
        with self.assertRaises(ValueError):
            check_memory(elf)
        self.assertEqual(check_memory(elf, 1)['sfo_memsize'], 1)

    def test_expanded_budget_boundary(self):
        start = 0x08900000
        allowed = LARGE_USER_END - RUNTIME_RESERVE - start
        check_memory(elf_with_segments([(start, allowed)]), 1)
        with self.assertRaises(ValueError):
            check_memory(elf_with_segments([(start, allowed + 1)]), 1)

    def test_sfo_memory_request(self):
        self.assertEqual(sfo_memsize(struct.pack('<5I', 0x46535000, 0x101, 20, 20, 0)), 0)
        for value in (0, 1):
            sfo = (struct.pack('<5I', 0x46535000, 0x101, 36, 44, 1)
                   + struct.pack('<HHIII', 0, 0x404, 4, 4, 0)
                   + b'MEMSIZE\0' + struct.pack('<I', value))
            self.assertEqual(sfo_memsize(sfo), value)

    def test_exact_budget_and_one_byte_over(self):
        start = 0x08900000
        allowed = USER_END - RUNTIME_RESERVE - start
        report = check_memory(elf_with_segments([(start, allowed)]))
        self.assertEqual(report['psp_user_memory_above_elf_bytes'], RUNTIME_RESERVE)
        with self.assertRaises(ValueError):
            check_memory(elf_with_segments([(start, allowed + 1)]))

    def test_original_oversized_load(self):
        with self.assertRaises(ValueError):
            check_memory(elf_with_segments([(0x08900018, 37091396)]))

    def test_high_segment_counts_even_when_total_is_small(self):
        with self.assertRaises(ValueError):
            check_memory(elf_with_segments([(0x08900000, 4096),
                                            (USER_END - 4096, 4096)]))


if __name__ == '__main__':
    unittest.main()

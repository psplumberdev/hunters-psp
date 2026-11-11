#!/usr/bin/env python3
"""Check fixed MIPS ELF memory against the packaged SFO memory request."""
import argparse
import json
from pathlib import Path
import struct

USER_START = 0x08800000
USER_END = 0x0A000000
LARGE_USER_END = 0x0BC00000
RUNTIME_RESERVE = 3 * 1024 * 1024


def sfo_memsize(data):
    magic, version, keys, values, count = struct.unpack_from('<5I', data)
    if magic != 0x46535000 or version != 0x101:
        raise ValueError('Invalid PARAM.SFO header')
    for i in range(count):
        key, fmt, length, capacity, offset = struct.unpack_from('<HHIII', data, 20 + i * 16)
        if data[keys + key:].split(b'\0', 1)[0] == b'MEMSIZE':
            if fmt != 0x404 or length != 4 or capacity < 4:
                raise ValueError('Invalid MEMSIZE field')
            value = struct.unpack_from('<I', data, values + offset)[0]
            if value not in (0, 1):
                raise ValueError('Unsupported MEMSIZE value for this legacy build')
            return value
    return 0


def check_memory(data, memsize=0):
    user_end = LARGE_USER_END if memsize == 1 else USER_END
    if data[:6] != b'\x7fELF\x01\x01' or struct.unpack_from('<HH', data, 16) != (2, 8):
        raise ValueError('Expected a little-endian 32-bit fixed MIPS ELF')
    phoff = struct.unpack_from('<I', data, 28)[0]
    stride, count = struct.unpack_from('<HH', data, 42)
    loads = []
    for i in range(count):
        kind, offset, addr, _, size, segment_memory, _, _ = struct.unpack_from(
            '<8I', data, phoff + i * stride)
        if kind == 1:
            if size > segment_memory or offset + size > len(data):
                raise ValueError('Invalid ELF load segment')
            loads.append((addr, segment_memory))
    if not loads:
        raise ValueError('No ELF load segments')
    start = min(addr for addr, size in loads)
    end = max(addr + size for addr, size in loads)
    if start < USER_START or end > user_end - RUNTIME_RESERVE:
        raise ValueError(
            f'PSP memory budget exceeded (MEMSIZE={memsize}): load {start:#010x}..{end:#010x}; '
            f'must fit {USER_START:#010x}..{user_end - RUNTIME_RESERVE:#010x} '
            '(3 MiB runtime reserve)')
    return {'sfo_memsize': memsize, 'psp_user_memory_end': hex(user_end),
            'elf_load_memory_bytes': sum(size for addr, size in loads),
            'elf_load_end': hex(end),
            'psp_user_memory_above_elf_bytes': user_end - end}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('elf', type=Path)
    parser.add_argument('--sfo', type=Path)
    args = parser.parse_args()
    try:
        memsize = sfo_memsize(args.sfo.read_bytes()) if args.sfo else 0
        print(json.dumps(check_memory(args.elf.read_bytes(), memsize), indent=2))
    except (ValueError, struct.error) as exc:
        parser.exit(1, f'M5 memory check FAIL: {exc}\n')

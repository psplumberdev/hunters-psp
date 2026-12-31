#!/usr/bin/env python3
"""Recover guarded code from the matching official release, not RAM snapshots.

The output is private build data. Unknown image bytes are explicitly masked and
excluded from code discovery. Original capture identities are never rewritten.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import tomllib


RUNNER_SHA256 = 'f8e96d003b68aeb4473842856d70ed3827c7f3ee0d0f664256e4b9088bb3bd8d'
ROOT = Path(__file__).resolve().parents[1]
REPO = ROOT / 'vendor/MetroidPrimeHuntersRecomp'


class Elf:
    """Read the known ELF64 release's file-backed sections and exported symbols."""
    def __init__(self, path):
        self.data = path.read_bytes()
        if hashlib.sha256(self.data).hexdigest() != RUNNER_SHA256:
            raise ValueError('Not the pinned v0.7.6 Linux release runner')
        header = struct.unpack_from('<16sHHIQQQIHHHHHH', self.data)
        if header[0][:6] != b'\x7fELF\x02\x01' or header[2] != 62:
            raise ValueError('Expected little-endian x86-64 ELF')
        sections = [struct.unpack_from('<IIQQQQIIQQ', self.data,
                    header[6] + i * header[11]) for i in range(header[12])]
        self.sections = [s for s in sections if s[1] != 8 and s[5]]
        self.symbols = {}
        for section in sections:
            if section[1] != 11:  # SHT_DYNSYM
                continue
            strings = sections[section[6]]
            for offset in range(section[4], section[4] + section[5], section[9]):
                name, _, _, ndx, address, size = struct.unpack_from('<IBBHQQ', self.data, offset)
                start = strings[4] + name
                end = self.data.index(b'\0', start, strings[4] + strings[5])
                name = self.data[start:end].decode()
                if ndx and name.startswith('g_dispatch_'):
                    self.symbols[name] = address, size

    def read(self, address, size):
        for s in self.sections:
            if s[3] <= address and address + size <= s[3] + s[5]:
                offset = s[4] + address - s[3]
                return self.data[offset:offset + size]
        raise ValueError(f'Unbacked ELF range {address:x}+{size:x}')

    def unpack(self, fmt, address):
        return struct.unpack(fmt, self.read(address, struct.calcsize(fmt)))


def ranges(mask, value):
    start = None
    for i, item in enumerate(mask):
        if bool(item) == value:
            if start is None:
                start = i
        elif start is not None:
            yield start, i
            start = None
    if start is not None:
        yield start, len(mask)


def recover(elf, config):
    cfg = tomllib.loads(config.read_text())
    name = config.stem
    base, size = cfg['program']['load_address'], cfg['program']['size']
    image, mask = bytearray(size), bytearray(size)
    table, table_size = elf.symbols[f'g_dispatch_{name}']
    count_address, _ = elf.symbols[f'g_dispatch_{name}_len']
    count, = elf.unpack('<I', count_address)
    assert table_size == count * 24, (name, table_size, count)
    entries, bodies, seen = [], set(), set()
    for i in range(count):
        pc, thumb, function, validation = elf.unpack('<IB3xQQ', table + i * 24)
        assert thumb in (0, 1) and validation and function
        address, length, expected, dependencies, dep_count = elf.unpack('<IIQQI4x', validation)
        assert not dependencies and not dep_count, 'Dependency-closure ABI requires separate handling'
        assert base <= address <= pc < address + length <= base + size, (name, pc, address, length)
        assert (pc, thumb) not in seen, (name, pc, thumb)
        seen.add((pc, thumb))
        body = address, length, thumb
        if body not in bodies:
            data = elf.read(expected, length)
            offset = address - base
            for j, byte in enumerate(data, offset):
                assert not mask[j] or image[j] == byte, (name, hex(base + j), 'conflicting guards')
            image[offset:offset + length] = data
            mask[offset:offset + length] = b'\x01' * length
            bodies.add(body)
        entries.append([pc, thumb, address, length])
    assert entries, name
    return cfg, image, mask, sorted(bodies), entries


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--runner', type=Path, required=True)
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    elf = Elf(args.runner)
    configs = sorted((REPO / 'config').glob('coverage_arm*.toml'))
    configs += sorted((REPO / 'config').glob('mph_arm*_runtime.toml'))
    reports = []
    for config in configs:
        cfg, image, mask, bodies, entries = recover(elf, config)
        name = config.stem
        out = args.out / name
        out.mkdir(parents=True, exist_ok=True)
        image_hash = hashlib.sha1(image).hexdigest()
        base = cfg['program']['load_address']
        # Padding is a storage format only, never evidence of captured bytes.
        for filename, data in [('code-with-holes.bin', image), ('known-bytes.bin', mask)]:
            path = out / filename
            if path.exists() and path.read_bytes() != data:
                raise ValueError(f'Refusing to overwrite different recovery: {path}')
            path.write_bytes(data)
        (out / 'dispatch.json').write_text(json.dumps(entries) + '\n')
        report = {
            'bank': name, 'cpu': cfg['program']['cpu'],
            'original_capture_sha1': cfg['identity']['sha1'],
            'image_bytes': len(image), 'recovered_code_bytes': sum(mask),
            'unknown_bytes': len(image) - sum(mask),
            'exact_original_capture': all(mask) and image_hash == cfg['identity']['sha1'],
            'guard_bodies': len(bodies), 'dispatch_rows': len(entries),
            'code_with_holes_sha1': image_hash,
        }
        reports.append(report)
        (out / 'provenance.json').write_text(json.dumps(report, indent=2) + '\n')
        lines = [
            '# Derived guarded code; NOT the original captured RAM image.',
            '# Every unknown byte is excluded below. Do not install as a capture.',
            '[program]', f'name = "Recovered {name}"', f'id = "recovered_{name}"',
            f'load_address = 0x{base:08X}', f'size = 0x{len(image):X}',
            f'entry_pc = 0x{bodies[0][0]:08X}', 'authoritative_entry_points = true',
            '[identity]', f'sha1 = "{image_hash}"',
        ]
        for address, length, thumb in bodies:
            lines += ['[[entry_point]]', f'addr = 0x{address:08X}', f'size = 0x{length:X}',
                      f'mode = "{"thumb" if thumb else "arm"}"']
        for start, end in ranges(mask, False):
            lines += ['[[data_range]]', f'start = 0x{base+start:08X}', f'end = 0x{base+end:08X}',
                      'note = "Unknown bytes: excluded from discovery"']
        (out / 'recovered.toml').write_text('\n'.join(lines) + '\n')
    report = {
        'scope': 'Release validation bytes and dispatch metadata; not original captures or PSP integration',
        'release': 'https://github.com/mstan/MetroidPrimeHuntersRecomp/releases/tag/v0.7.6-alpha',
        'runner_sha256': RUNNER_SHA256,
        'bank_count': len(reports),
        'dispatch_rows': sum(r['dispatch_rows'] for r in reports),
        'guard_bodies': sum(r['guard_bodies'] for r in reports),
        'recovered_code_bytes': sum(r['recovered_code_bytes'] for r in reports),
        'exact_original_capture_count': sum(r['exact_original_capture'] for r in reports),
        'banks': reports,
    }
    (args.out / 'recovery-manifest.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps({k: v for k, v in report.items() if k != 'banks'}, indent=2))


if __name__ == '__main__':
    main()

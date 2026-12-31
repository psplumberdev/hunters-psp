#!/usr/bin/env python3
"""Validate the local PSP build and stage its complete private install bundle."""
import hashlib
import json
from pathlib import Path
import shutil
import struct
import zipfile
from check_m5_memory import check_memory, sfo_memsize

root = Path(__file__).resolve().parents[1]
source = root / 'm5-probe'
pbp = (source / 'EBOOT.PBP').read_bytes()
assert pbp[:4] == b'\0PBP'
# Expanded batch gate. PSP load memory is checked independently below.
assert len(pbp) < 34 * 1024 * 1024, 'Keep the expanded batch package below 34 MiB'
offsets = list(struct.unpack_from('<8I', pbp, 8)) + [len(pbp)]
assert offsets[0] == 40 and offsets == sorted(offsets)
assert b'MPH M5 Continuation v24\0' in pbp[offsets[0]:offsets[1]]
memsize = sfo_memsize(pbp[offsets[0]:offsets[1]])
assert memsize == 1, 'PSP-3000 build must request expanded memory'
assert pbp[offsets[1]:offsets[2]] == (source / 'ICON0.PNG').read_bytes()
elf = pbp[offsets[6]:offsets[7]]
assert elf[:6] == b'\x7fELF\x01\x01'
assert struct.unpack_from('<HH', elf, 16) == (2, 8)  # fixed ELF, MIPS

def segments(data):
    phoff = struct.unpack_from('<I', data, 28)[0]
    stride, count = struct.unpack_from('<HH', data, 42)
    result = []
    for i in range(count):
        kind, off, addr, _, size, memsize, flags, _ = struct.unpack_from(
            '<8I', data, phoff + i * stride)
        if kind == 1:
            assert off + size <= len(data) and size <= memsize
            result.append((addr, memsize, flags, data[off:off+size]))
    assert result
    return result

loads = segments(elf)
assert loads == segments((source / 'mph_m5.elf').read_bytes())
entry = struct.unpack_from('<I', elf, 24)[0]
assert any(addr <= entry < addr + len(data) and flags & 1
           for addr, _, flags, data in loads)
memory = check_memory(elf, memsize)
# Section GC must retain the PSP loader's module, import and export tables.
shoff = struct.unpack_from('<I', elf, 32)[0]
shstride, shcount, names_index = struct.unpack_from('<HHH', elf, 46)
sections = [struct.unpack_from('<10I', elf, shoff + i * shstride)
            for i in range(shcount)]
names_header = sections[names_index]
names = elf[names_header[4]:names_header[4] + names_header[5]]
sections = {names[s[0]:].split(b'\0', 1)[0].decode(): s for s in sections}
for name in ['.rodata.sceModuleInfo', '.lib.ent', '.lib.stub',
             '.rodata.sceResident', '.rodata.sceNid', '.sceStub.text']:
    assert sections[name][5] > 0, f'Missing PSP metadata: {name}'
module = sections['.rodata.sceModuleInfo']
assert module[5] >= 52
export_start, export_end, import_start, import_end = struct.unpack_from(
    '<4I', elf, module[4] + 36)
for name, start, end in [('.lib.ent', export_start, export_end),
                          ('.lib.stub', import_start, import_end)]:
    section = sections[name]
    assert (start, end) == (section[3], section[3] + section[5]), name
trace = (root / 'logs/m5-ime-host.txt').read_text()
assert 'VRAM_FIXTURE PASS BANKS=9/9 WRITES=36' in trace
assert 'MPH M5 Continuation v24 / BOUNDED CONTINUATION' in trace
assert 'ARM7_CALL_027E8B50 entries=1 returns=1' in trace
assert 'ARM9_CALL_020663C4 entries=1 returns=1' in trace
assert 'SAVE_SPI transfers=90 dirty=0 status=00 VOLATILE=1' in trace
assert 'BENCHMARK ' in trace and 'guest_instructions=49666989 ' in trace
assert 'STOP=UNSUPPORTED_BRANCH CPU=ARM9\n' in trace
assert 'AT_PC=02140814 ADDRESS_OR_TARGET=02140840\n' in trace
assert 'REJECTED_ENTRY=0 STARTUP_FAULTS=1' in trace
assert 'DMA starts=94 completed=94 units=5265\n' in trace
assert 'IPC SEND9=14 RECV7=14 SEND7=9 RECV9=9\n' in trace
assert 'GUARDED_CODE dispatches=556301 OVERLAYS=0,4 BYTE_GUARD=1\n' in trace
assert 'IMAGE_RESULT NO_ROM_SCREEN' in trace
assert 'ROM_SCANOUT_DUMP build/m5-rom-screens.ppm' in trace

dest = root / 'build/MPH_M5_CONTINUATION_V24'
(dest / 'data').mkdir(parents=True, exist_ok=True)
for name, size, checksum in [('arm9.bin', 0x7E6C4, 0x83E58B73),
                             ('arm7.bin', 0x28464, 0x6B12754F),
                             ('header.bin', 0x170, 0x5C94D6C0)]:
    data = (source / 'data' / name).read_bytes()
    assert len(data) == size
    actual = 2166136261
    for byte in data:
        actual = ((actual ^ byte) * 16777619) & 0xFFFFFFFF
    assert actual == checksum
    (dest / 'data' / name).write_bytes(data)
rom = source / 'data/game.nds'
assert rom.stat().st_size == 67108864
assert hashlib.sha256(rom.read_bytes()).hexdigest() == '7d0a98ff98e1b7c985d1f3d89b01730af1b2115061a4dfea847612d217a8b855'
shutil.copyfile(rom, dest / 'data/game.nds')
for name in ['EBOOT.PBP', 'INSTALL.txt']:
    shutil.copyfile(source / name, dest / name)
(dest / 'expected-host.txt').write_text(trace)
files = [dest / name for name in ['EBOOT.PBP', 'INSTALL.txt', 'expected-host.txt',
                                 'data/arm9.bin', 'data/arm7.bin', 'data/header.bin', 'data/game.nds']]
sums = {str(p.relative_to(dest)): hashlib.sha256(p.read_bytes()).hexdigest()
        for p in files}
(dest / 'SHA256SUMS').write_text(''.join(f'{sha}  {name}\n' for name, sha in sums.items()))
archive = dest.with_suffix('.zip')
with zipfile.ZipFile(archive, 'w', zipfile.ZIP_DEFLATED) as z:
    for p in files + [dest / 'SHA256SUMS']:
        z.write(p, str(p.relative_to(dest.parent)))
with zipfile.ZipFile(archive) as z:
    assert z.testzip() is None
    for name, sha in sums.items():
        assert hashlib.sha256(z.read(f'{dest.name}/{name}')).hexdigest() == sha
report = {'status': 'PASS', 'pbp_sha256': sums['EBOOT.PBP'],
          'pbp_bytes': len(pbp), 'elf_entry': hex(entry),
          **memory,
          'archive': str(archive), 'hardware': 'PENDING_OWNER_TEST'}
(root / 'logs/m5-v24-package.json').write_text(json.dumps(report, indent=2)+'\n')
print(json.dumps(report, indent=2))

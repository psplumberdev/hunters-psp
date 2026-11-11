#!/usr/bin/env python3
"""Generate original synthetic ARM9/ARM7 inputs, not ROM-derived game code."""
import hashlib
from pathlib import Path
import struct
import subprocess

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'build/dual-fixture'
# Registers supplied by test: r0=shared RAM, r1=IPC send, r4=IPC receive.
PROGRAMS = {
    9: (0x02001000, [
        0xE5902000,  # ldr r2,[r0]       (41)
        0xE2822001,  # add r2,r2,#1      (42)
        0xE5802000,  # str r2,[r0]
        0xE5812000,  # str r2,[r1]       send 42 to ARM7
        0xE5965000,  # poll: ldr r5,[r6] FIFO status
        0xE1150007,  # tst r5,r7         receive-empty bit (r7=256)
        0x1AFFFFFC,  # bne poll
        0xE5943000,  # ldr r3,[r4]       receive 43
        0xE5803004,  # str r3,[r0,#4]
        0xE12FFF1E,  # bx lr
    ]),
    7: (0x03801000, [
        0xE5965000,  # poll: ldr r5,[r6]
        0xE1150007,  # tst r5,r7
        0x1AFFFFFC,  # bne poll
        0xE5942000,  # ldr r2,[r4]       receive 42
        0xE2822001,  # add r2,r2,#1      (43)
        0xE5802008,  # str r2,[r0,#8]
        0xE5812000,  # str r2,[r1]       reply 43 to ARM9
        0xE12FFF1E,  # bx lr
    ]),
}
OUT.mkdir(parents=True, exist_ok=True)
for cpu, (base, words) in PROGRAMS.items():
    name = f'dual_arm{cpu}'
    binary = b''.join(struct.pack('<I', w) for w in words)
    path = OUT / f'{name}.bin'
    path.write_bytes(binary)
    config = OUT / f'{name}.toml'
    config.write_text(f'''[program]
name = "Synthetic dual CPU ARM{cpu}"
id = "{name}"
cpu = "arm{cpu}"
isa = "{'armv5te' if cpu == 9 else 'armv4t'}"
load_address = 0x{base:08X}
size = {len(binary)}
entry_pc = 0x{base:08X}
authoritative_entry_points = true

[identity]
sha1 = "{hashlib.sha1(binary).hexdigest()}"

[[entry_point]]
addr = 0x{base:08X}
size = {len(binary)}
mode = "arm"
kind = "runtime_generation_observed"
''')
    subprocess.run([str(ROOT / 'build/recompiler/nds_recompile'),
                    '--config', str(config), '--bin', str(path),
                    '--out', str(OUT), '--bank', name, '--shards', '1'], check=True)
    print(f'ARM{cpu}: {len(words)} synthetic instructions, entry {base:08X}')

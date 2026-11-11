#!/usr/bin/env python3
"""Lower the ROM-backed computed-branch span omitted by static discovery."""
import hashlib
from pathlib import Path
import subprocess

root = Path(__file__).resolve().parents[1]
image = (root / 'm5-probe/data/arm7.bin').read_bytes()
assert hashlib.sha1(image).hexdigest() == '87c8bf06d9f372aaf9dd871c83ec245637c86a5e'
# The ROM autoload table copies file offset 0x1B0 to guest 0x037F8000.
# This span is the straight-line unrolled division tail, followed by the
# already-generated sign correction at 0x0380796C. Keep every internal PC
# resumable: the computed branch selects an instruction within this span.
start, end = 0x038077E4, 0x0380796C
data = image[0x1B0 + start - 0x037F8000:0x1B0 + end - 0x037F8000]
assert hashlib.sha1(data).hexdigest() == '43c2dc8c6346407d737d5991e7fe2fa258aeb5f3'
work = root / 'build/m5-division'
out = work / 'out'
out.mkdir(parents=True, exist_ok=True)
(work / 'division.bin').write_bytes(data)
(work / 'division.toml').write_text(f'''[program]
name = "AMHE ARM7 division continuation"
id = "m5_division"
cpu = "arm7"
isa = "armv4t"
load_address = {start}
size = {len(data)}
entry_pc = {start}
authoritative_entry_points = true
[identity]
sha1 = "{hashlib.sha1(data).hexdigest()}"
[[entry_point]]
addr = {start}
mode = "arm"
size = {len(data)}
''')
subprocess.run([str(root / 'build/recompiler/nds_recompile'), '--config',
                str(work / 'division.toml'), '--bin', str(work / 'division.bin'),
                '--out', str(out)], check=True)
(root / 'm5-probe/division.c').write_bytes((out / 'division.c').read_bytes())

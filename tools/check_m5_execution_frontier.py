#!/usr/bin/env python3
"""Verify V32's bounded frontier/control-flow admission against captured RAM."""
import argparse
import bisect
from pathlib import Path
import re
import struct

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('before', type=Path)
p.add_argument('after', type=Path)
p.add_argument('boundary', type=Path)
a = p.parse_args()
def banks(stage):
    return {int(s,16):(int(e,16),int(t),n) for s,e,t,n in re.findall(
        r'M5_BANK\(0, 0x([0-9A-F]+)u, 0x([0-9A-F]+)u, ([01]), (\w+)\)',
        (stage/'overlay0_banks.inc').read_text())}
old, new = banks(a.before), banks(a.after)
pc = 0x02141c18
added = set(new)-set(old)
assert {pc,0x02140bc0}.issubset(added) and len(added)==35
assert all(new[s] == v for s,v in old.items())
assert new[pc] == (pc+8,0,'mph_arm9_ov000_afunc_02141C18')
data = (a.boundary/'m5-ram-at-stop.bin').read_bytes()
live = data[pc-0x02000000:pc-0x02000000+8]
assert struct.unpack('<2I',live) == (0xe3a0c001,0xea000000) # MOV r12,1; B pc+12
assert 0x02141c24 in new
offsets = [int(x) for x in re.findall(r'(\d+)u',(a.after/'overlay0_offsets.inc').read_text())]
guard = bytes(int(x,16) for x in re.findall(r'0x([0-9a-f]{2})',(a.after/'overlay0_bytes.inc').read_text()))
offset = offsets[sorted(new).index(pc)]
assert guard[offset:offset+8] == live
size = 0
for start in added:
    end = new[start][0]
    off = offsets[sorted(new).index(start)]
    assert guard[off:off+end-start] == data[start-0x02000000:end-0x02000000], hex(start)
    size += end-start
assert size == 872
text = (a.after/'overlay0.c').read_text()
matches = list(re.finditer(r'/\* 0x([0-9A-F]+)  mode=arm  end=0x[0-9A-F]+[^\n]*\*/',text))
bodies = {int(m[1],16):text[m.start():matches[i+1].start() if i+1<len(matches) else len(text)]
          for i,m in enumerate(matches)}
base = {int(s,16):int(e,16) for s,e in re.findall(
    r'M5_BANK\(0, 0x([0-9A-F]+)u, 0x([0-9A-F]+)u',
    (a.after/'startup_banks.inc').read_text())}
all_starts = sorted(set(new)|set(base))
pending, visited, dead_tails = [pc,0x02140bc0], set(), 0
while pending:
    start = pending.pop()
    if start in visited or start in base: continue
    visited.add(start)
    for kind,target in re.findall(r'NdsLinkSlot _lnk_[0-9A-Fa-f]+_([bf]) = \{0, 0u, 0x([0-9A-Fa-f]+)u, 0\}',bodies[start]):
        address = int(target,16)
        i = bisect.bisect_right(all_starts,address)-1
        assert i>=0
        owner = all_starts[i]
        if address >= (new[owner][0] if owner in new else base[owner]):
            # The upstream generator emits unreachable trailing fallthrough
            # after an unconditional BX. Verify the actual ARM word and C
            # return instead of admitting the following literal/data gap.
            instruction = struct.unpack_from('<I',data,address-0x02000000-4)[0]
            assert kind=='f' and address==new[start][0], hex(address)
            assert instruction & 0xfffffff0 == 0xe12fff10, hex(instruction)
            assert f'    return;\n    g_cpu.R[15] = 0x{address:08X}u;' in bodies[start]
            dead_tails += 1
            continue
        pending.append(owner)
state = (a.boundary/'m5-boundary-state.txt').read_text().splitlines()
assert int(state[1].split()[15],16) == pc
print(f'EXECUTION_FRONTIER PASS: {len(old)} -> {len(new)} bodies; {size} live-verified bytes; no removals')
print('0x02141C18 MOV r12,#1; 0x02141C1C B 0x02141C24 (already admitted)')
print(f'CONTROL_FLOW PASS: {len(visited)} overlay bodies; {dead_tails} proven unreachable BX tails excluded')

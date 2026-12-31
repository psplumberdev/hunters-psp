#!/usr/bin/env python3
"""Trim a stage's guarded overlay set to traced entries plus their direct-call closure.

usage: prune_overlay_banks.py IN_STAGE OUT_STAGE NAMED_TRACE

NAMED_TRACE is build/m5-executed-named.txt ("START NAME" per line).
Rewrites OUT_STAGE/overlay0.c, overlay0_banks.inc, overlay0_offsets.inc and
overlay0_bytes.inc consistently. Bodies a kept body calls directly are kept
too, as are static branch, call and fall-through targets (all listed as banks,
so every kept body stays byte-guarded).
"""
import re, sys
from pathlib import Path

src, dst, trace = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
bank_re = re.compile(r'M5_BANK\(0, 0x([0-9A-F]+)u, 0x([0-9A-F]+)u, (\d), (\w+)\)')
banks = [(int(s, 16), int(e, 16), int(t), n) for s, e, t, n in bank_re.findall((src/'overlay0_banks.inc').read_text())]
offsets = [int(x) for x in re.findall(r'(\d+)u', (src/'overlay0_offsets.inc').read_text())]
blob = bytes(int(x, 16) for x in re.findall(r'0x([0-9a-fA-F]{2})', (src/'overlay0_bytes.inc').read_text()))
assert len(offsets) >= len(banks), (len(offsets), len(banks))

text = (src/'overlay0.c').read_text()
head_re = re.compile(r'^/\* 0x[0-9A-Fa-f]+  mode=[^\n]*\*/\nvoid (\w+)\(void\) \{', re.M)
heads = list(head_re.finditer(text))
prelude = text[:heads[0].start()]
bodies = {}
for i, m in enumerate(heads):
    bodies[m.group(1)] = text[m.start():heads[i+1].start() if i+1 < len(heads) else len(text)]
ident = re.compile(r'\bmph_arm9_\w+')

wanted = set()
for line in trace.read_text().split('\n'):
    p = line.split()
    if len(p) == 2 and p[1] != 'ITCM': wanted.add(p[1])  # ITCM bodies live in itcm_extra
missing = sorted(n for n in wanted if n not in bodies)
assert not missing, f'traced bodies absent from stage: {missing[:5]}'
# Also follow static link slots (f=fall-through, c=call, b=branch): a block the
# trace never needed can still be reached on another input path.
# Overlays share load addresses (overlay 1 loads over overlay 0), so one
# address can name several bodies. A link target means the body resident when
# the branch runs: the same overlay's body when it has one at that address,
# otherwise any overlay's (all kept, so whichever is resident is guarded).
start_of = {}
for m in heads:
    start_of.setdefault(int(m.group(0)[5:15], 16), []).append(m.group(1))
overlay_of = re.compile(r'^mph_arm9_(ov\d+)_')
def link_targets(name, address):
    names = start_of.get(address, [])
    own = overlay_of.match(name)
    same = [n for n in names if own and overlay_of.match(n) and overlay_of.match(n).group(1) == own.group(1)]
    return same or names
slot = re.compile(r'NdsLinkSlot _lnk_\w+?_([fcb]) = \{0, 0u, 0x([0-9A-F]+)u')
queue = sorted(wanted)
while queue:
    name = queue.pop()
    refs = {r for r in ident.findall(bodies[name]) if r in bodies}
    for _, t in slot.findall(bodies[name]):
        refs.update(link_targets(name, int(t, 16)))
    for ref in refs - wanted:
        wanted.add(ref); queue.append(ref)

kept = [(i, b) for i, b in enumerate(banks) if b[3] in wanted]
listed = {b[3] for _, b in kept}
unlisted = sorted(wanted - listed)
assert not unlisted, f'kept bodies without a bank row: {unlisted[:5]}'
new_blob, new_offsets = bytearray(), []
for i, (start, end, thumb, name) in kept:
    new_offsets.append(len(new_blob))
    new_blob += blob[offsets[i]:offsets[i] + end - start]
dst.mkdir(parents=True, exist_ok=True)
(dst/'overlay0_banks.inc').write_text(''.join(
    f'M5_BANK(0, 0x{s:08X}u, 0x{e:08X}u, {t}, {n})\n' for _, (s, e, t, n) in kept))
(dst/'overlay0_offsets.inc').write_text(''.join(f'{o}u,\n' for o in new_offsets))
(dst/'overlay0_bytes.inc').write_text(
    '/* Exact bytes of admitted fragments only; indexed by overlay0_offsets.inc. */\n' +
    ''.join(','.join(f'0x{b:02x}' for b in new_blob[i:i+64]) + ',\n' for i in range(0, len(new_blob), 64)))
(dst/'overlay0.c').write_text(prelude + ''.join(bodies[m.group(1)] for m in heads if m.group(1) in wanted))
print(f'overlay banks kept={len(kept)} of {len(banks)} with_closure={len(wanted)} bytes={len(new_blob)}')

#!/usr/bin/env python3
"""Select verified startup overlays and their statically linked dependencies."""
import bisect
from collections import deque
import hashlib
import json
import os
from pathlib import Path
import re
import sys

root = Path(__file__).resolve().parents[1]
source = Path(os.environ.get('M5_GENERATED', root / 'vendor/MetroidPrimeHuntersRecomp/generated'))
pattern = re.compile(r'/\* 0x([0-9A-Fa-f]+)  mode=(arm|thumb)  end=0x([0-9A-Fa-f]+)[^\n]*\*/\nvoid (\w+)\(void\)')
rows = []
identities = {0: '5983749ec5c2982e54a10e5f1107ef92b86342b0',
              4: '9a5beb990abe48f91f13e91cdd6bf2098e213ea7'}
paths = [path for overlay in identities for path in
         sorted((source / 'recomp').glob(f'mph_arm9_ov{overlay:03d}_[0-9]*.c'))]
paths += sorted((source / 'recomp').glob('mph_arm9_[0-9]*.c'))
admitted = [(int(s,16),int(e,16)) for s,e in re.findall(
    r'M5_BANK\(0, 0x([0-9A-F]+)u, 0x([0-9A-F]+)u',
    (root / 'm5-probe/startup_banks.inc').read_text())]
admitted_starts = [a for a,b in admitted]
for path in paths:
    text = path.read_text()
    matches = list(pattern.finditer(text))
    for i, match in enumerate(matches):
        start, mode, end, name = match.groups()
        index = bisect.bisect_right(admitted_starts,int(start,16))-1
        if index >= 0 and int(start,16) < admitted[index][1]:
            continue
        body = text[match.start():matches[i+1].start() if i+1 < len(matches) else len(text)]
        rows.append((int(start, 16), int(end, 16), int(mode == 'thumb'), name, body))
rows.sort()
starts = [r[0] for r in rows]
metadata = [o for o in json.loads((source / 'inputs/overlays.json').read_text()) if o['id'] in identities]
base = 0x02004000
blob = bytearray(max(int(o['load_address'],16)+o['size'] for o in metadata)-base)
main = (source / 'inputs/arm9.bin').read_bytes()
assert hashlib.sha1(main).hexdigest() == 'deb43b3e59084d4f4a58fccf5bb666e3ae20ff9f'
blob[:len(main)] = main
for overlay in metadata:
    data = (source / 'inputs/overlays' / overlay['file']).read_bytes()
    assert hashlib.sha1(data).hexdigest() == identities[overlay['id']]
    offset = int(overlay['load_address'],16)-base
    blob[offset:offset+len(data)] = data
# Preserve the hardware-confirmed v17 banks, then expand breadth-first.
# Unbounded callback closure exceeds PSP memory. Deferred targets still stop
# explicitly at runtime; never substitute a return for missing code.
# Safety ceiling for PSP payloads. Host-only exploration may raise it; the
# PSP image is rebuilt from the recorded executed subset, never this set.
selection_ceiling = int(os.environ.get('M5_SELECTION_CEILING', '2600'))
seed_source = Path(os.environ.get('M5_SEED_SOURCE', root / 'm5-probe/overlay_seed_banks.inc'))
seed_starts = [int(pc,16) for pc in re.findall(r'M5_BANK\(0, 0x([0-9A-F]+)u',
    seed_source.read_text())]
launch_starts = {int(line, 16) for line in
    (root / 'm5-probe/overlay_launch_trace.txt').read_text().splitlines()}
# Previously executed paths are mandatory, not optional breadth-first finds.
# New continuation seeds must not displace them at the exploration cap.
retained_starts = launch_starts | set(seed_starts)
# Optional PSP diagnostic selection: retain only a recorded executed path.
# Missing paths still fault; native pointer dependencies are closed below.
executed_source = os.environ.get('M5_EXECUTED_SOURCE')
if executed_source:
    executed_text = Path(executed_source).read_text()
    if 'M5_BANK(' in executed_text:
        retained_starts = {int(pc,16) for pc in re.findall(r'M5_BANK\(0, 0x([0-9A-F]+)u',executed_text)}
    else:
        retained_starts = {int(line, 16) for line in executed_text.splitlines()}
    # Explicit frontier admission only; no automatic unobserved bank expansion.
    retained_starts.update(int(pc,16) for pc in os.environ.get('M5_EXTRA_STARTS','').split(',') if pc)
    launch_starts = retained_starts
    seed_starts = sorted(retained_starts)
pending = deque([0x02112F64, 0x021242B0, 0x02112F70, 0x0211C95C, 0x0213E4F4, 0x021346F0, 0x0213EEC8, 0x0212727C, 0x02126CDC, 0x02126DEC, 0x02123BB0, 0x0214DBCC,
                 0x02111260, 0x02123FF8, 0x02123E14, 0x02029778,
                 0x02123980])
selected = {bisect.bisect_left(starts,pc) for pc in retained_starts}
assert all(i<len(rows) and rows[i][0] in retained_starts for i in selected)
while pending and len(selected) < 2402:
    pc = pending.popleft()
    i = bisect.bisect_right(starts, pc) - 1
    if i < 0 or pc >= rows[i][1] or i in selected:
        continue
    selected.add(i)
    body = rows[i][4]
    pending.extend(int(x, 16) for x in re.findall(
        r'NdsLinkSlot \w+ = \{0, 0u, 0x([0-9A-Fa-f]+)u, 0\}', body))
    instructions = re.findall(r'/\* ([0-9A-F]{8})  [0-9a-f]+ A ([^*]+) \*/', body)
    # Include address-taken functions from ROM-backed ARM literal loads.
    # These are often installed in callback tables, so direct links alone
    # miss them. Only exact upstream-decoded entries are eligible.
    for pc, instruction in instructions:
        literal = re.fullmatch(r'ldr r\d+,\[r15,#(-?0x[0-9a-f]+)\]', instruction.strip())
        if literal:
            address = int(pc,16)+8+int(literal[1],16)
            if base <= address <= base+len(blob)-4 and not address&3:
                target = int.from_bytes(blob[address-base:address-base+4], 'little')
                candidate = bisect.bisect_left(starts,target&~1)
                if candidate<len(rows) and rows[candidate][0]==(target&~1) and rows[candidate][2]==(target&1):
                    pending.append(target&~1)
    for (_, previous), (pc, instruction) in zip(instructions, instructions[1:]):
        compare = re.fullmatch(r'cmps (r\d+),#0x([0-9a-f]+)', previous.strip())
        if compare and instruction.strip() == f'addls r15,r15,{compare[1]},lsl #2':
            limit = int(compare[2], 16)
            assert limit < 256
            pending.extend(int(pc, 16)+8+4*n for n in range(limit+1))
# A capped exploration queue can stop immediately after selecting a body.
# Do not thereby omit an explicit ARM B/conditional-B target in that body:
# unlike calls, it has no return boundary and is part of the selected control
# flow.  Keep this closure separately bounded so a malformed source graph
# cannot silently inflate the PSP payload.
while True:
    branch_targets = set()
    for i in selected:
        branch_targets.update(int(x, 16) for x in re.findall(
            r'NdsLinkSlot _lnk_[0-9A-Fa-f]+_b = \{0, 0u, 0x([0-9A-Fa-f]+)u, 0\}', rows[i][4]))
    additions = set()
    for pc in branch_targets:
        i = bisect.bisect_right(starts, pc) - 1
        if i >= 0 and pc < rows[i][1]:
            additions.add(i)
    additions -= selected
    if not additions:
        break
    selected.update(additions)
    assert len(selected) <= selection_ceiling, f'branch closure exceeded batch ceiling ({len(selected)} bodies)'
# Retain every hardware-confirmed v17 body and every overlay body observed
# in the v20 48,665,263-instruction startup trace. Speculative breadth-first
# additions pushed v20 above 32 MiB; omit unobserved additions for this
# launch retest. Missing paths still fault explicitly. Native pointer
# dependencies below remain mandatory even when not observed in the trace.
assert launch_starts.issubset({rows[i][0] for i in selected}), 'Trace outside verified selection'
selected = {i for i in selected if rows[i][0] in retained_starts}
# Some upstream call sites embed a native leaf-function pointer. Unlike
# guest-PC links these are mandatory linker dependencies, even at the cap.
by_name = {row[3]:i for i,row in enumerate(rows)}
native_names = set()
native_pending = list(selected)
flow_mode = os.environ.get('M5_CLOSE_CONTROL_FLOW','0')
assert flow_mode in ('0','1','new'), 'M5_CLOSE_CONTROL_FLOW must be 0, 1 or new'
close_control_flow = flow_mode != '0'
flow_seen = {int(pc,16) for pc in os.environ.get('M5_EXTRA_STARTS','').split(',') if pc}
while native_pending:
    i = native_pending.pop()
    for name in re.findall(r'runtime_inline_leaf_admit\([^,]+,\s*(\w+)\)',rows[i][4]):
        native_names.add(name)
        if name in by_name and by_name[name] not in selected:
            selected.add(by_name[name])
            native_pending.append(by_name[name])
    # Slimming above used to discard branch closure along with speculative
    # calls. Preserve exact branch/fallthrough dependencies when explicitly
    # requested; dynamic and ordinary call targets still require admission.
    if flow_mode == '1' or (flow_mode == 'new' and rows[i][0] in flow_seen):
        for target in re.findall(r'NdsLinkSlot _lnk_[0-9A-Fa-f]+_[bf] = \{0, 0u, 0x([0-9A-Fa-f]+)u, 0\}', rows[i][4]):
            pc = int(target,16)
            j = bisect.bisect_right(starts,pc)-1
            if j>=0 and pc<rows[j][1]:
                if j not in selected or (flow_mode == 'new' and rows[j][0] not in flow_seen):
                    selected.add(j); native_pending.append(j)
                flow_seen.add(rows[j][0])
        assert len(selected)<=selection_ceiling, 'Explicit control-flow closure exceeds the bounded selection ceiling'
chosen = [rows[i] for i in sorted(selected)]
for start, end, *_ in chosen:
    assert base <= start < end <= base + len(blob)
for a,b in zip(chosen,chosen[1:]):
    assert a[1] <= b[0], 'Ambiguous selected code ranges'
# Overlays that share an address range with overlay 0 (e.g. overlay 1 loads
# over its start) are admitted ONLY by explicit start lists, never by the
# address-based search above. Their guard bytes come from their own image,
# so the runtime executes them only while that overlay is resident.
guard_source = {}
extra_overlays = {1: ('2f00682eea725221318d8f5ddff6541f10e5cba4', 'M5_OVERLAY1_STARTS'),
    # Gameplay overlays (reached after LAND SHIP); explicit admission only.
    2: ('4a9a988e66776b9491651ef50efd68ab3f65e240', 'M5_OVERLAY2_STARTS'),
    3: ('747bab89f0972cedae5232c4ae543fa5d10b5558', 'M5_OVERLAY3_STARTS'),
    5: ('d9c26f36fb10847b6eb8d6706cb65f3ded72838e', 'M5_OVERLAY5_STARTS'),
    6: ('31a7f7e937b522b6dcc939bc4c7c16d44a8cbe1e', 'M5_OVERLAY6_STARTS'),
    8: ('a3abc6c9d468ca0a362e71f0d4a4a7c582395093', 'M5_OVERLAY8_STARTS'),
    9: ('d094aad7e063aeb5a2856b695d8e7916609b5ded', 'M5_OVERLAY9_STARTS'),
    10: ('d22d5c9a22f870c62f13b2122d7d62a485f4a553', 'M5_OVERLAY10_STARTS'),
    11: ('3c2695798348eea95226d266c01efc9cc942d683', 'M5_OVERLAY11_STARTS'),
    12: ('b67da6823d910939147db1c59cf945760b6495b6', 'M5_OVERLAY12_STARTS'),
    13: ('2e81e9a5b4306276655a78459b3c8090e5936882', 'M5_OVERLAY13_STARTS'),
    15: ('1c4f5ba3145dcba0a3fe2e02ff91e19f519d161e', 'M5_OVERLAY15_STARTS')}
for ov, (digest, variable) in extra_overlays.items():
    wanted = {int(pc,16) for pc in os.environ.get(variable,'').split(',') if pc}
    if not wanted:
        continue
    info = next(o for o in json.loads((source / 'inputs/overlays.json').read_text()) if o['id']==ov)
    image = (source / 'inputs/overlays' / info['file']).read_bytes()
    assert hashlib.sha1(image).hexdigest() == digest
    load = int(info['load_address'],16)
    ov_rows = {}
    for path in sorted((source / 'recomp').glob(f'mph_arm9_ov{ov:03d}_[0-9]*.c')):
        text = path.read_text(); ms = list(pattern.finditer(text))
        for i, m in enumerate(ms):
            ov_rows[int(m[1],16)] = (int(m[1],16), int(m[3],16), int(m[2]=='thumb'), m[4],
                                      text[m.start():ms[i+1].start() if i+1<len(ms) else len(text)])
    missing = wanted - set(ov_rows)
    assert not missing, f'overlay {ov} starts without generated bodies: {sorted(map(hex,missing))}'
    pending_ov = list(wanted); seen = set()
    while pending_ov:
        row = ov_rows[pending_ov.pop()]
        if row[0] in seen: continue
        seen.add(row[0]); chosen.append(row)
        assert load <= row[0] < row[1] <= load+len(image)
        guard_source[(row[0], row[3])] = image[row[0]-load:row[1]-load]
        for name in re.findall(r'runtime_inline_leaf_admit\([^,]+,\s*(\w+)\)', row[4]):
            native_names.add(name)
            match = re.fullmatch(rf'mph_arm9_ov{ov:03d}_[at]func_([0-9A-F]+)', name)
            if match and int(match[1],16) in ov_rows: pending_ov.append(int(match[1],16))
            elif name in by_name and by_name[name] not in selected:
                selected.add(by_name[name]); chosen.append(rows[by_name[name]])
chosen.sort(key=lambda r: (r[0], r[3]))
packed = bytearray()
offsets = []
for start,end,_,name,_ in chosen:
    offsets.append(len(packed))
    packed.extend(guard_source.get((start,name), blob[start-base:end-base]))
outputs = {
    'overlay0.c': '/* Selected verbatim upstream bodies; regenerate with tools/generate_m5_overlay.py. */\n#include "runtime_arm.h"\n' +
        ''.join(f'void {name}(void);\n' for name in sorted({r[3] for r in chosen}|native_names)) + ''.join(r[4] for r in chosen),
    'overlay0_banks.inc': ''.join(f'M5_BANK(0, 0x{s:08X}u, 0x{e:08X}u, {t}, {n})\n' for s,e,t,n,_ in chosen),
    'overlay0_offsets.inc': ',\n'.join(f'{offset}u' for offset in offsets) + '\n',
    'overlay0_bytes.inc': '/* Exact bytes of admitted fragments only; indexed by overlay0_offsets.inc. */\n' +
        '\n'.join(','.join(f'0x{x:02x}' for x in packed[i:i+32])+',' for i in range(0, len(packed), 32)) + '\n',
}
# ITCM code the startup banks do not cover (e.g. the FMV player's routines)
# comes from the recovered mph_arm9_fmv_runtime bank, admitted ONLY by the
# explicit M5_ITCM_STARTS list. ITCM is an autoload copy of arm9.bin at file
# offset D4BC0h; every recovered known byte there equals that slice, so guard
# bytes come from arm9.bin and the runtime runs a body only while live ITCM
# holds exactly those bytes.
itcm_base, itcm_file_offset, itcm_size = 0x01FF8000, 0xD4BC0, 0x7DC8
itcm_image = main[itcm_file_offset:itcm_file_offset+itcm_size]
itcm_wanted = {int(pc,16) for pc in os.environ.get('M5_ITCM_STARTS','').split(',') if pc}
itcm_source = Path(os.environ.get('M5_ITCM_SOURCE', root / 'build/bank-recovery-v076/recompiled'))
itcm_chosen, itcm_names = [], set()
if itcm_wanted:
    known = (itcm_source.parent / 'recovered/mph_arm9_fmv_runtime/known-bytes.bin').read_bytes()
    code = (itcm_source.parent / 'recovered/mph_arm9_fmv_runtime/code-with-holes.bin').read_bytes()
    assert all(code[i] == itcm_image[i] for i in range(itcm_size) if known[i]), 'recovered ITCM bytes differ from arm9.bin'
    itcm_rows = {}
    for path in sorted(itcm_source.glob('recovered_mph_arm9_fmv_runtime_[0-9]*.c')):
        text = path.read_text(); ms = list(pattern.finditer(text))
        for i, m in enumerate(ms):
            itcm_rows[int(m[1],16)] = (int(m[1],16), int(m[3],16), int(m[2]=='thumb'), m[4],
                                       text[m.start():ms[i+1].start() if i+1<len(ms) else len(text)])
    missing = itcm_wanted - set(itcm_rows)
    assert not missing, f'ITCM starts without recovered bodies: {sorted(map(hex,missing))}'
    pending_itcm, seen = list(itcm_wanted), set()
    while pending_itcm:
        row = itcm_rows[pending_itcm.pop()]
        if row[0] in seen: continue
        seen.add(row[0])
        assert itcm_base <= row[0] < row[1] <= itcm_base+itcm_size, f'ITCM body outside autoload image: {row[0]:08X}'
        assert all(known[row[0]-itcm_base:row[1]-itcm_base]), f'ITCM body has unrecovered bytes: {row[0]:08X}'
        itcm_chosen.append(row)
        for name in re.findall(r'runtime_inline_leaf_admit\([^,]+,\s*(\w+)\)', row[4]):
            itcm_names.add(name)
            match = re.fullmatch(r'recovered_mph_arm9_fmv_runtime_[at]func_([0-9A-F]+)', name)
            if match and int(match[1],16) in itcm_rows: pending_itcm.append(int(match[1],16))
    itcm_chosen.sort()
    for a, b in zip(itcm_chosen, itcm_chosen[1:]):
        assert a[1] <= b[0], 'Ambiguous ITCM code ranges'
itcm_packed, itcm_offsets = bytearray(), []
for start, end, *_ in itcm_chosen:
    itcm_offsets.append(len(itcm_packed)); itcm_packed.extend(itcm_image[start-itcm_base:end-itcm_base])
outputs_itcm = {
    'itcm_extra.c': '/* Selected recovered ITCM bodies; regenerate with tools/generate_m5_overlay.py. */\n#include "runtime_arm.h"\n' +
        ''.join(f'void {n}(void);\n' for n in sorted({r[3] for r in itcm_chosen}|itcm_names)) + ''.join(r[4] for r in itcm_chosen),
    'itcm_banks.inc': ''.join(f'M5_BANK(0, 0x{s:08X}u, 0x{e:08X}u, {t}, {n})\n' for s,e,t,n,_ in itcm_chosen),
    'itcm_offsets.inc': ''.join(f'{o}u,\n' for o in itcm_offsets),
    'itcm_bytes.inc': '/* Exact arm9.bin ITCM bytes of admitted bodies; indexed by itcm_offsets.inc. */\n' +
        '\n'.join(','.join(f'0x{x:02x}' for x in itcm_packed[i:i+32])+',' for i in range(0, len(itcm_packed), 32)) + '\n',
}
assert sys.argv[1:] in (['--write'], ['--check'])
outputs.update(outputs_itcm)
for name, text in outputs.items():
    path = Path(os.environ.get('M5_OUTPUT_DIR', root / 'm5-probe')) / name
    if sys.argv[1] == '--write':
        if not path.exists() or path.read_text() != text:
            path.write_text(text)
    else:
        assert path.read_text() == text, f'Regenerate {name}'
assert set(seed_starts).issubset({r[0] for r in chosen})
assert retained_starts.issubset({r[0] for r in chosen})
selection_label = 'recorded executed paths + native dependencies' if executed_source else 'v17 baseline + v20 executed paths + native dependencies'
print(f'Overlays 0/4 and main dependencies: {len(chosen)} bodies; {selection_label}')
print(f'Guard bytes: {len(packed)} packed, formerly {len(blob)}')
if itcm_chosen:
    print(f'Recovered ITCM bodies: {len(itcm_chosen)}; guard bytes {len(itcm_packed)}')
if close_control_flow:
    print(f'Control-flow closure retained: {len(chosen)-len(retained_starts)} branch/fallthrough/native dependencies beyond seeds')

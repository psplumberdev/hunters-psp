#!/usr/bin/env python3
"""Generate/check admitted ARM bank bounds from the pinned generated C."""
import re
import sys
from pathlib import Path

root = Path(__file__).resolve().parents[1]
sources = root / 'vendor/MetroidPrimeHuntersRecomp/generated/recomp'
pattern = re.compile(r'/\* 0x([0-9A-Fa-f]+)  mode=(arm|thumb)  end=0x([0-9A-Fa-f]+)[^\n]*\*/\nvoid (\w+)\(void\)')
rows = []
alias_rows = []
alias_candidates = []
alias_targets = {}
# Admit the complete upstream-decoded ARM7 WRAM service shard. These are
# already compiled, ROM-derived bodies; their entry switches still reject
# data/literal holes. This includes dynamically installed IPC callbacks and
# their command tables, avoiding a rebuild per callback. Base ranges below
# retain precedence, and PSP packaging enforces the expanded memory budget.
admitted_mainram_aliases = {
    'mph_arm7_mainram_alias_alias_027f67c0',
    'mph_arm7_mainram_alias_alias_027e1d98',
    'mph_arm7_mainram_alias_alias_027e05d8',
    'mph_arm7_mainram_alias_alias_027e1e34',
    'mph_arm7_mainram_alias_alias_027e87e4',
    'mph_arm7_mainram_alias_afunc_027E8808',
    'mph_arm7_mainram_alias_afunc_027E880C',
    'mph_arm7_mainram_alias_alias_027e8b50',
}
for cpu, source in [(0, 'mph_arm9_00.c'), (0, 'mph_arm9_04.c'), (0, 'mph_arm9_05.c'), (0, 'mph_arm9_06.c'), (0, 'mph_arm9_07.c'), (0, 'mph_arm9_08.c'), (0, 'mph_arm9_09.c'), (0, 'mph_arm9_10.c'), (0, 'mph_arm9_11.c'), (0, 'mph_arm9_12.c'), (0, 'mph_arm9_15.c'),
                    (1, 'mph_arm7_00.c'), (1, 'mph_arm7_03.c'),
                    (1, 'mph_arm7_01.c'), (1, 'mph_arm7_wram_alias_00.c'),
                    (1, 'mph_arm7_mainram_alias_00.c'),
                    (1, 'mph_arm7_mainram_alias_01.c')]:
    text = (sources / source).read_text()
    matches = list(pattern.finditer(text))
    for index, match in enumerate(matches):
        start, mode, end, name = match.groups()
        row=(cpu, int(start, 16), int(end, 16), int(mode=="thumb"), name)
        if 'alias' in source:
            alias_candidates.append(row)
            body = text[match.end():matches[index + 1].start() if index + 1 < len(matches) else len(text)]
            alias_targets[name] = {int(target, 16) for target in re.findall(
                r'NdsLinkSlot \w+ = \{0, 0u, 0x([0-9A-Fa-f]+)u, 0\}', body)}
            # Bounded ARM switch tables use CMP Rn,#limit / ADDLS PC,PC,Rn,LSL#2.
            # Their table destinations are computed, so there is no LinkSlot
            # at the switch itself. Admit only bodies decoded by upstream.
            instructions = re.findall(r'/\* ([0-9A-F]{8})  [0-9a-f]+ A ([^*]+) \*/', body)
            for (_, previous), (pc, instruction) in zip(instructions, instructions[1:]):
                compare = re.fullmatch(r'cmps (r\d+),#0x([0-9a-f]+)', previous.strip())
                if compare and instruction.strip() == f'addls r15,r15,{compare[1]},lsl #2':
                    limit = int(compare[2], 16)
                    assert limit < 256, (name, pc, limit)
                    alias_targets[name].update(int(pc,16)+8+4*case for case in range(limit+1))
        if 'wram_alias' in source:
            alias_rows.append(row)
        elif 'mainram_alias' in source:
            if name in admitted_mainram_aliases:
                alias_rows.append(row)
        else:
            rows.append(row)
for start, mode, end, name in pattern.findall((root / 'm5-probe/division.c').read_text()):
    rows.append((1, int(start, 16), int(end, 16), int(mode=="thumb"), name))
# Admit direct calls, branch targets and fall-through continuations together.
# The generated entry switches remain authoritative for valid instruction PCs.
# Only already-linked source shards are eligible; unresolved/dynamic targets
# still fail closed at runtime instead of receiving a fabricated service reply.
pending = list(alias_rows)
selected = {row[4] for row in alias_rows}
while pending:
    row = pending.pop()
    for target in sorted(alias_targets[row[4]]):
        if any(base[0] == row[0] and base[1] <= target < base[2] for base in rows):
            continue
        candidates = [candidate for candidate in alias_candidates
                      if candidate[0] == row[0] and candidate[1] <= target < candidate[2]]
        if not candidates:
            continue
        assert len(candidates) == 1, (target, candidates)
        candidate = candidates[0]
        if candidate[4] not in selected:
            selected.add(candidate[4])
            alias_rows.append(candidate)
            pending.append(candidate)
# The WRAM-alias object duplicates ordinary ARM7 banks. Admit only the
# uncovered fragments of each alias range; duplicate ranges would make
# dispatch ambiguous while alias-only fragments are required for relocated
# ARM7 execution.
base_rows = list(rows)
for alias in alias_rows:
    cursor=alias[1]
    blockers=sorted((base[1],base[2]) for base in base_rows
                    if base[0] == alias[0] and base[1] < alias[2] and alias[1] < base[2])
    for start,end in blockers:
        if cursor < start:
            rows.append((alias[0],cursor,min(start,alias[2]),alias[3],alias[4]))
        cursor=max(cursor,end)
        if cursor >= alias[2]: break
    if cursor < alias[2]:
        rows.append((alias[0],cursor,alias[2],alias[3],alias[4]))
rows.sort()
for a, b in zip(rows, rows[1:]):
    assert a[0] != b[0] or a[2] <= b[1], (a, b)
result = ('/* Generated by tools/generate_m5_banks.py from admitted ARM/Thumb banks.\n'
          '   Generated entry switches reject literal-pool holes. */\n')
result += ''.join(f'M5_BANK({cpu}, 0x{start:08X}u, 0x{end:08X}u, {thumb}, {name})\n'
                  for cpu, start, end, thumb, name in rows)
output = root / 'm5-probe/startup_banks.inc'
if sys.argv[1:] == ['--check']:
    assert output.read_text() == result, 'Regenerate startup_banks.inc'
    print(f'M5 bank inventory PASS: {len(rows)} non-overlapping ARM/Thumb banks')
elif sys.argv[1:] == ['--write']:
    output.write_text(result)
else:
    raise SystemExit('usage: generate_m5_banks.py --check|--write')

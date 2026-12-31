#!/usr/bin/env python3
"""Keep only startup bank entries seen in host traces (PSP size reduction).

usage: prune_startup_banks.py FULL_INC OUT_INC TRACE [TRACE...]
Each trace line is "<cpu> <START_HEX>" (build/m5-executed-startup.txt).
Dropped entries are no longer dispatchable: if hardware reaches one, the
runtime stops with a clean UNSUPPORTED_* record instead of running it.
The linker's --gc-sections then removes bodies nothing else references.
"""
import re, sys

full, out, *traces = sys.argv[1:]
used = set()
for t in traces:
    for line in open(t):
        cpu, start = line.split()
        used.add((int(cpu), int(start, 16)))
pat = re.compile(r'M5_BANK\((\d+), 0x([0-9A-F]+)u,')
kept = dropped = 0
lines = []
for line in open(full):
    m = pat.match(line)
    if m and (int(m[1]), int(m[2], 16)) not in used:
        dropped += 1
        continue
    kept += m is not None
    lines.append(line)
missing = used - {(int(m[1]), int(m[2], 16)) for m in map(pat.match, open(full)) if m}
assert not missing, f'trace names entries absent from {full}: {sorted(missing)[:5]}'
open(out, 'w').writelines(lines)
print(f'startup entries kept={kept} dropped={dropped}')

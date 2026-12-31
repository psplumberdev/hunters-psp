#!/usr/bin/env python3
"""native_entries.py OUT.txt [MISSLOG...] -- FILES.c...
List the PCs that code can enter from outside its own function: constant
link/branch/call/return/dispatch targets in every bank, plus the PCs from
RESUME_MISS lines in host logs. native_banks.py --entries keeps their labels."""
import re, sys
args = sys.argv[1:]
cut = args.index('--')
out, logs, files = args[0], args[1:cut], args[cut + 1:]
pats = [re.compile(p) for p in (
    r'NdsLinkSlot _lnk_\w+\[?\]? = \{0, 0u, 0x([0-9A-Fa-f]{8})u',
    r'runtime_link_call\([^;]*?0x([0-9A-Fa-f]{8})u',
    r'runtime_call_push_return\(0x([0-9A-Fa-f]{8})u',
    r'runtime_dispatch(?:_with_exchange)?\(0x([0-9A-Fa-f]{8})u',
    r'M5_BANK\(\d+, 0x([0-9A-Fa-f]{8})u',
)]
ent = set()
for f in files:
    for l in open(f, errors='replace'):
        if '0x' not in l: continue
        for p in pats:
            for m in p.finditer(l):
                ent.add(int(m[1], 16) & ~1)
for f in logs:
    for m in re.finditer(r'RESUME_MISS cpu=\d pc=([0-9A-F]{8})', open(f, errors='replace').read()):
        ent.add(int(m[1], 16) & ~1)
open(out, 'w').write('\n'.join('%08X' % e for e in sorted(ent)) + '\n')
print('entries', len(ent))

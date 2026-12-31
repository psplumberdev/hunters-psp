#!/usr/bin/env python3
"""merge_m5x.py OUT A B: union of two build_m5x_bank.py outputs (same row
order and table format as the tool: rows sorted by (start, thumb, name))."""
import re, sys
from pathlib import Path
out, A, B = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
out.mkdir(parents=True, exist_ok=True)
row_re = re.compile(r'M5X_BANK\(0x([0-9A-F]{8})u,0x([0-9A-F]{8})u,(\d),(\w+)\)')
def load(d):
    rows = [row_re.match(l).groups() for l in (d / 'm5x_banks.inc').read_text().split('\n') if l.strip()]
    offs = [int(x) for x in (d / 'm5x_offsets.inc').read_text().strip().split(',')]
    by = bytes(int(x) for x in (d / 'm5x_bytes.inc').read_text().replace('\n', '').split(',') if x.strip())
    t = (d / 'm5x_bodies.c').read_text()
    bodies = {}
    for m in re.finditer(r'^/\* 0x[0-9A-Fa-f]{8}  mode=[^\n]*\*/\nvoid (\w+)\(void\) \{\n', t, re.M):
        e = t.index('\n}\n', m.end()) + 3
        bodies[m.group(1)] = t[m.start():e]
    res = {}
    for i, (s, e, th, n) in enumerate(rows):
        s_, e_ = int(s, 16), int(e, 16)
        res[(s_, int(th), n)] = (e_, by[offs[i]:offs[i] + (e_ - s_)], bodies[n])
    return res
a, b = load(A), load(B)
m = dict(a); added = 0
for k, v in b.items():
    if k not in m: m[k] = v; added += 1
hdr = [l for l in (A / 'm5x_bodies.c').read_text().split('\n')[:10] if l.startswith('#include')]
body_c = ['/* m5x extra bank: merged by tools/merge_m5x.py from %s + %s. */' % (A, B)] + hdr
for k in sorted(m): body_c.append('void %s(void);' % k[2])
rows, offs, by = [], [], bytearray()
for k in sorted(m):
    e, g, text = m[k]
    body_c.append(text); offs.append(len(by)); by += g
    rows.append('M5X_BANK(0x%08Xu,0x%08Xu,%d,%s)' % (k[0], e, k[1], k[2]))
(out / 'm5x_bodies.c').write_text('\n'.join(body_c) + '\n')
(out / 'm5x_banks.inc').write_text('\n'.join(rows) + '\n')
(out / 'm5x_offsets.inc').write_text(','.join(map(str, offs)) + '\n')
(out / 'm5x_bytes.inc').write_text(',\n'.join(','.join(str(x) for x in by[i:i + 64]) for i in range(0, len(by), 64)) + '\n')
print('rows A=%d B=%d merged=%d added=%d bytes=%d' % (len(a), len(b), len(m), added, len(by)))

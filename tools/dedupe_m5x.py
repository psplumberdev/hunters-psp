#!/usr/bin/env python3
"""Drop m5x bodies that are byte-identical copies of bodies already linked.

usage: dedupe_m5x.py M5X_DIR OUT_DIR LINKED.c [LINKED.c ...]

build_m5x_bank.py copies generated bodies verbatim and renames them m5x_<name>.
Many of them (V48: 1674 bodies, 5.4 MB of PSP code) are the same text as a
body the PSP set already links under <name>. That pushed V48 past the PSP's
load limit (black screen, power-off). For each m5x body whose text, with every
removed m5x_ name mapped back, equals the linked body of the same name, this
removes the copy and points its M5X_BANK row (and every reference from the
remaining m5x bodies) at the linked function. Same code runs, same guard
bytes and offsets: dispatch_m5x is unchanged.

Writes OUT_DIR/m5x_bodies.c and m5x_banks.inc; copies m5x_bytes.inc and
m5x_offsets.inc unchanged. Prints counts.
"""
import re, shutil, sys
from pathlib import Path

src, out = Path(sys.argv[1]), Path(sys.argv[2])
linked = [Path(p) for p in sys.argv[3:]]
out.mkdir(parents=True, exist_ok=True)

def_re = re.compile(r'^void (\w+)\(void\) \{\n', re.M)

def bodies(text):
    """name -> (start, end) of 'void name(void) {' .. closing '\n}\n'."""
    res = {}
    for m in def_re.finditer(text):
        e = text.find('\n}\n', m.start())
        res[m.group(1)] = (m.start(), e + 3)
    return res

linked_text = {}
for p in linked:
    t = p.read_text()
    for n, (a, b) in bodies(t).items():
        linked_text[n] = t[a:b]

mt = (src / 'm5x_bodies.c').read_text()
mb = bodies(mt)
cand = {n for n in mb if n.startswith('m5x_') and n[4:] in linked_text}

# Iterate: a copy is removable if its text equals the linked body once every
# removable m5x_ name inside it is mapped to the plain name. Start from all
# candidates and drop any that fail until stable.
name_re = re.compile(r'\bm5x_\w+')
removed = set(cand)
while True:
    bad = set()
    for n in removed:
        a, b = mb[n]
        body = name_re.sub(lambda m: m.group(0)[4:] if m.group(0) in removed else m.group(0), mt[a:b])
        if body != linked_text[n[4:]]:
            bad.add(n)
    if not bad:
        break
    removed -= bad

# Rebuild the file: drop removed bodies and their prototypes, rename references.
spans = sorted(mb[n] for n in removed)
parts, pos = [], 0
for a, b in spans:
    parts.append(mt[pos:a]); pos = b
parts.append(mt[pos:])
nt = ''.join(parts)
nt = re.sub(r'^void (m5x_\w+)\(void\);\n', lambda m: '' if m.group(1) in removed else m.group(0), nt, flags=re.M)
nt = name_re.sub(lambda m: m.group(0)[4:] if m.group(0) in removed else m.group(0), nt)
# Prototypes for linked functions the remaining bodies now call.
idents = set(re.findall(r'\w+', nt))
used = sorted(n[4:] for n in removed if n[4:] in idents)
hdr_end = nt.find('\nvoid ')
nt = nt[:hdr_end + 1] + ''.join('void %s(void);\n' % u for u in used) + nt[hdr_end + 1:]
(out / 'm5x_bodies.c').write_text(nt)

bt = (src / 'm5x_banks.inc').read_text()
bt = name_re.sub(lambda m: m.group(0)[4:] if m.group(0) in removed else m.group(0), bt)
(out / 'm5x_banks.inc').write_text(bt)
for f in ('m5x_bytes.inc', 'm5x_offsets.inc'):
    shutil.copy(src / f, out / f)

size = sum(mb[n][1] - mb[n][0] for n in removed)
print('m5x bodies %d, copies of linked bodies %d, removed %d (%d source bytes), kept %d'
      % (len(mb), len(cand), len(removed), size, len(mb) - len(removed)))

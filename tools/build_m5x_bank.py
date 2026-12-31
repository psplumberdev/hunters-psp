#!/usr/bin/env python3
"""Build the m5x extra bank: translated bodies for guest code the PSP build
still interprets (Fast mode item 3, V48).

usage: build_m5x_bank.py OUTDIR RAM.bin LOG [LOG...] [--fresh FRESH.c]

LOG: run logs with INTERP_ENTRY lines (PSP or host). RAM.bin: a main-RAM
dump from the same game situation (m5-ram-at-stop.bin), used only to tell
which overlay is resident at an address. FRESH.c: nds_recompile output for
the ARM9 main binary seeded with the addresses no upstream body covers.

For every interpreted ARM9 address the tool takes the generated body that
contains it as an entry label: an upstream body (build/v33/gen/recomp, the
same generated code the PSP set is cut from) of the resident overlay or the
main binary, else a body from FRESH.c. Bodies are copied verbatim, renamed
m5x_<name> so they never collide with the PSP set's copy of the same body.
Every body is guarded by its original bytes (the overlay or main binary
image), checked against resident RAM before it runs, as overlay0 bodies are.

Writes OUTDIR/m5x_bodies.c, m5x_banks.inc (M5X_BANK(start,end,thumb,fn)),
m5x_bytes.inc, m5x_offsets.inc and m5x_report.txt. Run lean_banks.py on
m5x_bodies.c afterwards, as for the other banks.
"""
import bisect, re, sys
from pathlib import Path

root = Path('/home/pspdev/hunters-psp')
gen = root / 'build/v33/gen/recomp'
inputs = root / 'vendor/MetroidPrimeHuntersRecomp/generated/inputs'
OV = {0: 0x02102220, 1: 0x02102220, 2: 0x02102220, 3: 0x0212C600, 4: 0x0214C860, 5: 0x0219DC20,
      6: 0x0219DC20, 8: 0x0212C600, 9: 0x02133060, 10: 0x0214C940, 11: 0x02133060, 12: 0x02133060,
      13: 0x02133060, 15: 0x02168B20}
MAIN_BASE = 0x02004000

args = sys.argv[1:]
fresh = None
if '--fresh' in args:
    k = args.index('--fresh'); fresh = Path(args[k + 1]); del args[k:k + 2]
itcm_fresh = None   # nds_recompile output for the ITCM autoload (arm9.bin+0xD4BC0 at 0x01FF8000)
if '--itcm' in args:
    k = args.index('--itcm'); itcm_fresh = Path(args[k + 1]); del args[k:k + 2]
fresh_ov = {}   # --fresh-ov N:FILE.c (repeatable): nds_recompile output for overlay N
while '--fresh-ov' in args:
    k = args.index('--fresh-ov'); n, f = args[k + 1].split(':', 1); fresh_ov[int(n)] = Path(f); del args[k:k + 2]
any_logs = []   # --any-overlay LOG (repeatable): a log without RAM dumps (owner hardware run); for
while '--any-overlay' in args:   # its addresses keep every overlay whose image spans the body (byte guard picks)
    k = args.index('--any-overlay'); any_logs.append(Path(args[k + 1])); del args[k:k + 2]
any_pcs = set()
any_ov = False
ITCM_BASE, ITCM_FILE_OFF, ITCM_SIZE = 0x01FF8000, 0xD4BC0, 0x7DC8
out, ramf, logs = Path(args[0]), Path(args[1]), [Path(a) for a in args[2:]]
out.mkdir(parents=True, exist_ok=True)
rams = [Path(x).read_bytes() for x in str(ramf).split(',')]  # RAM.bin may be a comma list

head_re = re.compile(r'^/\* 0x([0-9A-Fa-f]{8})  mode=(arm|thumb)  end=0x([0-9A-Fa-f]{8})[^\n]*\*/\nvoid (\w+)\(void\) \{\n', re.M)

def bodies_of(paths):
    """(start, end, thumb, name, text) for every body in the files."""
    rows = []
    for p in paths:
        t = p.read_text()
        for m in head_re.finditer(t):
            e = t.index('\n}\n', m.end()) + 3
            rows.append((int(m[1], 16), int(m[3], 16), m[2] == 'thumb', m[4], t[m.start():e]))
    rows.sort()
    return rows

def covering(rows, pc, thumb):
    """Bodies containing pc as their start or a resume label, nearest first."""
    starts = [r[0] for r in rows]
    i = bisect.bisect_right(starts, pc) - 1
    found = []
    while i >= 0 and rows[i][0] + 0x1000 > pc:
        s, e, th, name, text = rows[i]
        if th == thumb and s <= pc < e and (s == pc or f'case 0x{pc:08X}u:' in text):
            found.append(rows[i])
        i -= 1
    return found

images = {('main', None): (MAIN_BASE, (inputs / 'arm9.bin').read_bytes())}
images[('itcm', None)] = (ITCM_BASE, images[('main', None)][1][ITCM_FILE_OFF:ITCM_FILE_OFF + ITCM_SIZE])
for ov, load in OV.items():
    p = inputs / f'overlays/arm9_overlay_{ov:03d}.bin'
    if p.exists(): images[('ov', ov)] = (load, p.read_bytes())

def resident(key, s, e):
    load, im = images[key]
    if not (load <= s and e <= load + len(im)): return False
    if key[0] == 'itcm': return True   # guarded against ITCM at run time
    if any_ov and key[0] == 'ov': return True
    return any(r[s - 0x02000000:e - 0x02000000] == im[s - load:e - load] for r in rams)

main_rows = bodies_of(sorted(gen.glob('mph_arm9_[0-9]*.c')))
ov_rows = {ov: bodies_of(sorted(gen.glob(f'mph_arm9_ov{ov:03d}_[0-9]*.c'))) for ov in OV}
fresh_rows = bodies_of([fresh]) if fresh else []
itcm_rows = bodies_of([itcm_fresh]) if itcm_fresh else []
fresh_ov_rows = {ov: bodies_of([f]) for ov, f in fresh_ov.items()}

pcs = set()
for lg in any_logs:
    for m in re.finditer(r'INTERP_ENTRY cpu=0 pc=([0-9A-F]+)', lg.read_text()):
        any_pcs.add(int(m[1], 16)); pcs.add(int(m[1], 16))
for lg in logs:
    for m in re.finditer(r'INTERP_ENTRY cpu=0 pc=([0-9A-F]+)', lg.read_text()):
        pcs.add(int(m[1], 16))

chosen = {}   # (start, thumb, name) -> (end, text, image key)
report, missing = [], []
for raw in sorted(pcs):
    pc, thumb = raw & ~1, bool(raw & 1)
    any_ov = raw in any_pcs
    pick = None
    # Every overlay resident at pc in some dump gets its body (overlays share
    # load addresses; the byte guard picks the right one at run time).
    for ov in OV:
        if ('ov', ov) not in images: continue
        for s, e, th, name, text in covering(ov_rows[ov], pc, thumb):
            if resident(('ov', ov), s, e):
                if pick: chosen[(s, th, name)] = (e, text, ('ov', ov)); report.append(f'{raw:08X} +> {name} {s:08X}-{e:08X} ov{ov}')
                else: pick = (s, e, th, name, text, ('ov', ov))
                break
    if not pick:   # no upstream overlay body: fresh overlay bodies, same rule
        for ov, rows in fresh_ov_rows.items():
            for s, e, th, name, text in covering(rows, pc, thumb):
                if resident(('ov', ov), s, e):
                    if pick: chosen[(s, th, name)] = (e, text, ('ov', ov)); report.append(f'{raw:08X} +> {name} {s:08X}-{e:08X} fresh ov{ov}')
                    else: pick = (s, e, th, name, text, ('ov', ov))
                    break
    if not pick and MAIN_BASE <= pc < MAIN_BASE + len(images[('main', None)][1]):
        for rows, tag in ((main_rows, 'main'), (fresh_rows, 'fresh')):
            for s, e, th, name, text in covering(rows, pc, thumb):
                if resident(('main', None), s, e): pick = (s, e, th, name, text, ('main', None)); break
            if pick: break
    if not pick and ITCM_BASE <= pc < ITCM_BASE + ITCM_SIZE:
        for s, e, th, name, text in covering(itcm_rows, pc, thumb):
            pick = (s, e, th, name, text, ('itcm', None)); break
    if not pick:
        missing.append(raw); continue
    s, e, th, name, text, key = pick
    chosen[(s, th, name)] = (e, text, key)
    report.append(f'{raw:08X} -> {name} {s:08X}-{e:08X} {key}')

body_c, rows_inc, bytes_out, offsets = [], [], bytearray(), []
body_c.append('/* m5x extra bank: generated by tools/build_m5x_bank.py; verbatim generated bodies, renamed. */')
body_c.append('#include "runtime_arm.h"')
seen_names = set()
for (s, th, name) in sorted(chosen):
    e, text, key = chosen[(s, th, name)]
    nn = 'm5x_' + name
    if nn in seen_names: continue
    seen_names.add(nn)
    body_c.append(f'void {nn}(void);')
for (s, th, name) in sorted(chosen):
    e, text, key = chosen[(s, th, name)]
    nn = 'm5x_' + name
    text = text.replace(f'void {name}(void) {{', f'void {nn}(void) {{', 1)
    # The m5 runtime's runtime_inline_leaf_admit() never inlines (returns 0
    # without reading the pointer); drop the leaf reference so a body never
    # needs a body the PSP set leaves out.
    text = re.sub(r'runtime_inline_leaf_admit\((&\w+), \w+\)', r'runtime_inline_leaf_admit(\1, 0)', text)
    body_c.append(text)
    load, im = images[key]
    offsets.append(len(bytes_out))
    bytes_out += im[s - load:e - load]
    rows_inc.append(f'M5X_BANK(0x{s:08X}u,0x{e:08X}u,{1 if th else 0},{nn})')
(out / 'm5x_bodies.c').write_text('\n'.join(body_c) + '\n')
(out / 'm5x_banks.inc').write_text('\n'.join(rows_inc) + '\n')
(out / 'm5x_offsets.inc').write_text(','.join(str(o) for o in offsets) + '\n')
(out / 'm5x_bytes.inc').write_text(',\n'.join(','.join(str(b) for b in bytes_out[i:i + 64]) for i in range(0, len(bytes_out), 64)) + '\n')
(out / 'm5x_report.txt').write_text('\n'.join(report) + '\nmissing ' + ' '.join(f'{x:08X}' for x in missing) + '\n')
print(f'pcs={len(pcs)} bodies={len(rows_inc)} bytes={len(bytes_out)} missing={len(missing)}')

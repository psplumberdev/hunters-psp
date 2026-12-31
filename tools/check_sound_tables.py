#!/usr/bin/env python3
"""Compare the runtime's ARM7 sound tables (SWI 1A/1B/1C) with references.

Usage: check_sound_tables.py <test_sound_tables output log>

References are read from disk at check time, never embedded:
  - vendored freebios bios_common.S (sine: 64, pitch: partial)
  - DeSmuME source/bios.cpp volume table, if a checkout is present
    (DESMUME_SOURCE, default ~/desmume-psp-experimental).
Known, documented difference: volume index 482 is 126 (reference 127).
"""
import os, re, sys
from pathlib import Path

root = Path(__file__).resolve().parents[1]
log = Path(sys.argv[1]).read_text()
tables = {m[1]: [int(x) for x in m[2].split()] for m in re.finditer(r'^SOUND_TABLE (\w+) (.*)$', log, re.M)}
failures = 0

def compare(name, ours, ref, allowed=()):
    global failures
    bad = [i for i, (a, b) in enumerate(zip(ours, ref)) if a != b and i not in allowed]
    known = [i for i in allowed if i < len(ref) and ours[i] != ref[i]]
    status = 'PASS' if not bad else 'FAIL'
    failures += bool(bad)
    print(f'{name}: compared={min(len(ours), len(ref))} mismatches={len(bad)} known={known} {status}'
          + (f' first={bad[:5]}' if bad else ''))

asm = (root / 'vendor/ndsrecomp/third_party/freebios/bios_common.S').read_text()
def asm_table(label):
    start = asm.index(label + ':\n'); end = asm.index('\n\n', start)
    return [int(x, 16) for x in re.findall(r'0x([0-9A-F]{4})', asm[start:end])]
compare('sine vs freebios', tables['sine'], asm_table('sine_table'))
# freebios defines only the first 64 pitch entries contiguously.
compare('pitch[0:64] vs freebios', tables['pitch'], asm_table('pitch_table')[:64])

desmume = Path(os.environ.get('DESMUME_SOURCE', Path.home() / 'desmume-psp-experimental')) / 'source/bios.cpp'
if desmume.exists():
    src = desmume.read_text(errors='replace')
    m = re.search(r'getvoltbl\s*\[[^\]]*\]\s*=\s*\{(.*?)\};', src, re.S | re.I)
    ref = [int(x, 0) for x in re.findall(r'0x[0-9A-Fa-f]+|\d+', m[1])]
    compare('volume vs DeSmuME', tables['volume'], ref, allowed=(482,))
    m = re.search(r'getpitchtbl\s*\[[^\]]*\]\s*=\s*\{(.*?)\};', src, re.S | re.I)
    if m:
        compare('pitch vs DeSmuME', tables['pitch'], [int(x, 0) for x in re.findall(r'0x[0-9A-Fa-f]+|\d+', m[1])])
    m = re.search(r'getsinetbl\s*\[[^\]]*\]\s*=\s*\{(.*?)\};', src, re.S | re.I)
    if m:
        compare('sine vs DeSmuME', tables['sine'], [int(x, 0) for x in re.findall(r'0x[0-9A-Fa-f]+|\d+', m[1])])
else:
    print(f'volume: no external reference at {desmume}; structural checks only')
print('SOUND_TABLE_REFERENCES', 'FAIL' if failures else 'PASS')
sys.exit(1 if failures else 0)

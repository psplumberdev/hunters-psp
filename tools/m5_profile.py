#!/usr/bin/env python3
"""Map build/m5-profile.txt samples (from M5_PROFILE=1) to symbols.
usage: m5_profile.py BINARY PROFILE [TOP]"""
import os, bisect, subprocess, sys
exe, prof = sys.argv[1], sys.argv[2]
top = int(sys.argv[3]) if len(sys.argv) > 3 else 40
syms = []
for line in subprocess.run(['nm', '-n', '--defined-only', exe], capture_output=True, text=True).stdout.splitlines():
    p = line.split()
    if len(p) == 3 and p[1] in 'tTwW':
        syms.append((int(p[0], 16), p[2]))
addrs = [a for a, _ in syms]
main_addr = dict((n, a) for a, n in syms)['main']
counts, total, base = {}, 0, 0
for line in open(prof):
    p = line.split()
    if p[0] == 'BASE': base = int(p[2], 16) - main_addr; continue
    if p[0] == 'LOST': print('lost', p[1]); continue
    pc, n = int(p[0], 16) - base, int(p[1]); total += n
    i = bisect.bisect_right(addrs, pc) - 1
    name = syms[i][1] if i >= 0 else '?'
    if os.environ.get('M5_PROFILE_GUEST'): pass
    elif name.startswith(('mph_arm9_', 'mph_arm7_', 'nds_')) and not name.startswith('nds_busf'):
        name = '[game code ' + ('ARM7' if 'arm7' in name else 'ARM9') + ']'
    counts[name] = counts.get(name, 0) + n
print(f'samples {total}')
for name, n in sorted(counts.items(), key=lambda kv: -kv[1])[:top]:
    print(f'{100*n/total:6.2f}% {n:8d} {name}')

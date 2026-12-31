#!/usr/bin/env python3
"""V33 host frontier loop: admit missing ARM9 bodies until the run gets past them.

Each iteration runs the host runtime, reads the explicit STOP target, admits the
verbatim upstream body that contains it (plus a bounded static neighbourhood of
calls/branches/literal pointers), compiles ONLY the newly admitted bodies into an
extra object, relinks, and reruns. No guest PC is patched; missing code still
stops explicitly. Host-only tool: the PSP image is rebuilt separately from the
recorded executed-body list.
"""
import bisect, os, re, subprocess, sys
from collections import deque
from pathlib import Path

root = Path(__file__).resolve().parents[1]
work = Path(os.environ.get('V33_WORK', root / 'build/v33'))
vendor_gen = root / 'vendor/MetroidPrimeHuntersRecomp/generated'
gen = work / 'gen'          # symlinked copy of vendor generated/, ov0/ov4 regenerated locally
src = gen / 'recomp'
tool = work / 'recomp-tool/nds_recompile'
OVERLAYS = {0: (0x02102220, 'arm9_overlay_000.bin', 32), 1: (0x02102220, 'arm9_overlay_001.bin', 4),
            4: (0x0214C860, 'arm9_overlay_004.bin', 32),
            2: (0x02102220, 'arm9_overlay_002.bin', 32), 3: (0x0212C600, 'arm9_overlay_003.bin', 4),
            5: (0x0219DC20, 'arm9_overlay_005.bin', 4), 6: (0x0219DC20, 'arm9_overlay_006.bin', 16),
            8: (0x0212C600, 'arm9_overlay_008.bin', 4), 9: (0x02133060, 'arm9_overlay_009.bin', 16),
            10: (0x0214C940, 'arm9_overlay_010.bin', 16), 11: (0x02133060, 'arm9_overlay_011.bin', 4),
            12: (0x02133060, 'arm9_overlay_012.bin', 8), 13: (0x02133060, 'arm9_overlay_013.bin', 4),
            15: (0x02168B20, 'arm9_overlay_015.bin', 8)}
# Overlays admitted by explicit list only (they overlap overlay 0 or 4, or
# are the gameplay overlays loaded after LAND SHIP).
SHARED = (1, 2, 3, 5, 6, 8, 9, 10, 11, 12, 13, 15)
frames = os.environ.get('V33_FRAMES', '1200')
budget = int(os.environ.get('V33_NEIGHBOURHOOD', '160'))
iterations = int(sys.argv[1]) if len(sys.argv) > 1 else 10

pattern = re.compile(r'/\* 0x([0-9A-Fa-f]+)  mode=(arm|thumb)  end=0x([0-9A-Fa-f]+)[^\n]*\*/\nvoid (\w+)\(void\)')
admitted = [(int(s,16),int(e,16)) for s,e in re.findall(r'M5_BANK\(0, 0x([0-9A-F]+)u, 0x([0-9A-F]+)u',
            (root/'m5-probe/startup_banks.inc').read_text())]
astarts = [a for a,_ in admitted]
def load_rows(directory):
    out = []
    paths = [p for ov in (0,4) for p in sorted(directory.glob(f'mph_arm9_ov{ov:03d}_[0-9]*.c'))]
    paths += sorted(directory.glob('mph_arm9_[0-9]*.c'))
    for path in paths:
        text = path.read_text()
        ms = list(pattern.finditer(text))
        for i, m in enumerate(ms):
            s = int(m[1],16)
            k = bisect.bisect_right(astarts,s)-1
            if k >= 0 and s < admitted[k][1]:
                continue
            out.append((s, int(m[3],16), m[2]=='thumb', m[4], text[m.start():ms[i+1].start() if i+1<len(ms) else len(text)]))
    out.sort()
    return out
def load_shared(directory, ov):
    out = []
    for path in sorted(directory.glob(f'mph_arm9_ov{ov:03d}_[0-9]*.c')):
        text = path.read_text(); ms = list(pattern.finditer(text))
        for i, m in enumerate(ms):
            out.append((int(m[1],16), int(m[3],16), m[2]=='thumb', m[4], text[m.start():ms[i+1].start() if i+1<len(ms) else len(text)]))
    return sorted(out)
vendor_bodies = {r[3]: r[4] for r in load_rows(vendor_gen/'recomp')}
rows = load_rows(src); starts = [r[0] for r in rows]
shared = {ov: load_shared(src, ov) for ov in SHARED}
# Recovered ITCM bodies (FMV runtime bank), admitted by explicit list only.
ITCM_BASE, ITCM_SIZE = 0x01FF8000, 0x7DC8
itcm_src = root / 'build/bank-recovery-v076/recompiled'
itcm_rows = []
for path in sorted(itcm_src.glob('recovered_mph_arm9_fmv_runtime_[0-9]*.c')):
    text = path.read_text(); ms = list(pattern.finditer(text))
    for i, m in enumerate(ms):
        if ITCM_BASE <= int(m[1],16) < ITCM_BASE+ITCM_SIZE:
            itcm_rows.append((int(m[1],16), int(m[3],16), m[2]=='thumb', m[4], text[m.start():ms[i+1].start() if i+1<len(ms) else len(text)]))
itcm_rows.sort()

def ram_image():
    return (work/'run/build/m5-ram-at-stop.bin').read_bytes()
def resident(ov, pc, ram):
    """True when the 4 KiB page around pc holds this overlay's exact bytes."""
    load, binname, _ = OVERLAYS[ov]
    image = (vendor_gen/'inputs/overlays'/binname).read_bytes()
    if not load <= pc < load+len(image): return False
    lo, hi = max(load, pc & ~0xFFF), min(load+len(image), (pc & ~0xFFF)+0x1000)
    return ram[lo-0x02000000:hi-0x02000000] == image[lo-load:hi-load]

def add_entry(target, thumb):
    """Add a missing guest entry to the local overlay config when live RAM
    proves the overlay is resident, then regenerate that bank verbatim."""
    global rows, starts
    ram = ram_image()
    for ov, (load, binname, shards) in OVERLAYS.items():
        if not resident(ov, target, ram):
            continue
        cfg = gen/f'config/mph_arm9_ov{ov:03d}.toml'
        cfg.write_text(cfg.read_text() + f'\n[[entry_point]]\naddr = 0x{target:08X}\nmode = "{"thumb" if thumb else "arm"}"\nkind = "runtime_observed"\n# v33 frontier loop: indirect target absent from upstream seeds\n')
        bank = f'mph_arm9_ov{ov:03d}'
        for f in src.glob(f'{bank}*'): f.unlink()
        r = subprocess.run([str(tool),'--config',str(cfg),'--bin',str(vendor_gen/'inputs/overlays'/binname),'--out',str(src),'--bank',bank,
                            '--shards',str(shards),'--stable-address-shards','--max-function-bytes','512','--validate-live-bytes'],capture_output=True,text=True)
        if r.returncode: print(r.stdout[-2000:], r.stderr[-2000:]); raise SystemExit('regeneration failed')
        rows = load_rows(src); starts = [r[0] for r in rows]
        for k in SHARED: shared[k] = load_shared(src, k)
        print(f'ENTRY {target:08X} added to overlay {ov} and bank regenerated', flush=True)
        return True
    return False
def row_of(pc):
    i = bisect.bisect_right(starts, pc)-1
    return i if i >= 0 and pc < rows[i][1] else None

def neighbourhood(pc, have):
    """Bounded BFS over static links from the frontier body."""
    out, queue = [], deque([pc])
    while queue and len(out) < budget:
        i = row_of(queue.popleft())
        if i is None or rows[i][0] in have or rows[i][0] in out:
            continue
        out.append(rows[i][0])
        body = rows[i][4]
        queue.extend(int(x,16) for x in re.findall(r'NdsLinkSlot \w+ = \{0, 0u, 0x([0-9A-Fa-f]+)u, 0\}', body))
    return out

def shared_neighbourhood(ov, pc, have):
    """Bounded BFS inside one shared overlay; links leaving its range are
    left to later stops (they resolve through the address-based rows)."""
    table = shared[ov]; st = [r[0] for r in table]
    load, binname, _ = OVERLAYS[ov]
    end = load + len((vendor_gen/'inputs/overlays'/binname).read_bytes())
    out, queue = [], deque([pc])
    while queue and len(out) < budget:
        q = queue.popleft()
        if not load <= q < end: continue
        i = bisect.bisect_right(st, q)-1
        if i < 0 or q >= table[i][1] or table[i][0] in have or table[i][0] in out: continue
        out.append(table[i][0])
        queue.extend(int(x,16) for x in re.findall(r'NdsLinkSlot \w+ = \{0, 0u, 0x([0-9A-Fa-f]+)u, 0\}', table[i][4]))
    return out

extras_file = work / 'extra_starts.txt'
extras = [int(x,16) for x in extras_file.read_text().split()] if extras_file.exists() else []
shared_files = {ov: work/f'extra_ov{ov:03d}_starts.txt' for ov in SHARED}
shared_extras = {ov: ([int(x,16) for x in f.read_text().split()] if f.exists() else []) for ov, f in shared_files.items()}
itcm_file = work/'extra_itcm_starts.txt'
itcm_extras = [int(x,16) for x in itcm_file.read_text().split()] if itcm_file.exists() else []
def itcm_neighbourhood(pc, have):
    st = [r[0] for r in itcm_rows]; out, queue = [], deque([pc])
    while queue and len(out) < budget:
        q = queue.popleft()
        if not ITCM_BASE <= q < ITCM_BASE+ITCM_SIZE: continue
        i = bisect.bisect_right(st, q)-1
        if i < 0 or q >= itcm_rows[i][1] or itcm_rows[i][0] in have or itcm_rows[i][0] in out: continue
        out.append(itcm_rows[i][0])
        queue.extend(int(x,16) for x in re.findall(r'NdsLinkSlot \w+ = \{0, 0u, 0x([0-9A-Fa-f]+)u, 0\}', itcm_rows[i][4]))
    return out
cached = set(subprocess.run(['nm','--defined-only',str(root/'build/m5-link/overlay0.o')],capture_output=True,text=True).stdout.split())

def overlay_object():
    """Cached overlay0.o with any body that regeneration changed weakened, so
    the freshly compiled body overrides the stale one."""
    changed = sorted(r[3] for r in rows if r[3] in cached and vendor_bodies.get(r[3]) != r[4])
    out = work/'overlay0-weak.o'
    stamp = work/'overlay0-weak.txt'
    if not out.exists() or not stamp.exists() or stamp.read_text() != '\n'.join(changed):
        subprocess.run(['objcopy',*[f'-W{n}' for n in changed],str(root/'build/m5-link/overlay0.o'),str(out)],check=True)
        stamp.write_text('\n'.join(changed))
    return out, set(changed)

def build():
    stage = work/'stage-loop'
    subprocess.run(['cp','-a',str(work/'stage-full')+'/.',str(stage)],check=True) if not stage.exists() else None
    env = dict(os.environ, M5_GENERATED=str(gen), M5_EXECUTED_SOURCE=str(work/'full/overlay0_banks.inc'),
               M5_EXTRA_STARTS=','.join(f'{x:08X}' for x in extras), M5_CLOSE_CONTROL_FLOW='0', M5_ITCM_STARTS=','.join(f'{x:08X}' for x in itcm_extras), M5_SELECTION_CEILING=os.environ.get('M5_SELECTION_CEILING','20000'),
               M5_OUTPUT_DIR=str(stage))
    env.update({f'M5_OVERLAY{ov}_STARTS': ','.join(f'{x:08X}' for x in shared_extras[ov]) for ov in SHARED})
    print(subprocess.run([sys.executable,str(root/'tools/generate_m5_overlay.py'),'--write'],env=env,check=True,capture_output=True,text=True).stdout.strip())
    text = (stage/'overlay0.c').read_text()
    prelude = text[:text.index('/* 0x', text.index('#include'))]
    chosen = set(re.findall(r'M5_BANK\(0, 0x[0-9A-F]+u, 0x[0-9A-F]+u, \d, (\w+)\)',(stage/'overlay0_banks.inc').read_text()))
    itcm_chosen = set(re.findall(r'M5_BANK\(0, 0x[0-9A-F]+u, 0x[0-9A-F]+u, \d, (\w+)\)',(stage/'itcm_banks.inc').read_text()))
    itext = (stage/'itcm_extra.c').read_text()
    itcm_prelude = itext[:itext.index('/* 0x')] if '/* 0x' in itext else itext
    by_name = {r[3]: r for r in rows}
    for k in SHARED: by_name.update({r[3]: r for r in shared[k]})
    by_name.update({r[3]: r for r in itcm_rows})
    weak_obj, changed = overlay_object()
    new = sorted(n for n in chosen if n not in cached or n in changed) + sorted(itcm_chosen)
    objdir = work/'extra-objs'; objdir.mkdir(exist_ok=True)
    flags = ['-std=gnu99','-O1','-g0','-ffunction-sections','-fdata-sections','-fsanitize=undefined','-fno-sanitize-recover=all',
             f'-I{root}/vendor/ndsrecomp/recompiler/armv4t', f'-I{root}/vendor/ndsrecomp/external/arm-recomp-core/common']
    objs = []
    import hashlib
    from concurrent.futures import ThreadPoolExecutor
    def compile_one(n):
        o = objdir/f'{n}.o'
        h = objdir/f'{n}.sum'
        digest = hashlib.sha1(by_name[n][4].encode()).hexdigest()
        if not o.exists() or not h.exists() or h.read_text() != digest:
            c = objdir/f'{n}.c'
            c.write_text((itcm_prelude if n in itcm_chosen else prelude) + by_name[n][4])
            subprocess.run(['gcc',*flags,'-c',str(c),'-o',str(o)],check=True)
            c.unlink(); h.write_text(digest)
        return str(o)
    # Bodies compile independently; use every core (cached ones are skipped).
    with ThreadPoolExecutor(max_workers=int(os.environ.get('V33_JOBS', os.cpu_count() or 1))) as pool:
        objs = list(pool.map(compile_one, new))
    out = work/'host-loop'; out.mkdir(exist_ok=True)
    subprocess.run(['gcc',*flags,'-DPROBE_HOST_TEST',*os.environ.get('M5_MAIN_CFLAGS','').split(),'-c',str(stage/'main.c'),'-o',str(out/'main.o')],check=True)
    base = [str(root/f'build/m5-link/{n}.o') for n in 'arm9 arm9_04 arm9_05 arm9_06 arm9_07 arm9_08 arm9_09 arm9_10 arm9_11 arm9_12 arm9_15 arm7 arm7_03 arm7_01 arm7_wram_alias arm7_mainram_alias_00 arm7_mainram_alias_01'.split()] + [str(weak_obj)]
    subprocess.run(['gcc',*flags,'-Wl,--gc-sections,--no-keep-memory,--reduce-memory-overheads',str(out/'main.o'),*base,str(work/'host-full/division.o'),*objs,'-o',str(out/'main')],check=True)
    print(f'BUILD bodies={len(chosen)} extra_compiled={len(new)}')
    return out/'main'

for it in range(iterations):
    exe = build()
    log = work/f'loop-{len(extras)+sum(map(len,shared_extras.values()))+len(itcm_extras):05d}.txt'
    with open(log,'w') as f:
        subprocess.run(['timeout','3000',str(exe),'--frames',frames],cwd=work/'run',stdout=f,stderr=subprocess.STDOUT)
    out = log.read_text()
    stop = re.search(r'STOP=(\S+) CPU=(\S+)\nAT_PC=([0-9A-F]+) ADDRESS_OR_TARGET=([0-9A-F]+)', out)
    disp = re.search(r'DISPLAY frames=(\d+)', out)
    print(f'ITER {it} frames={disp and disp[1]} stop={stop and stop.groups()}', flush=True)
    if not stop or not (stop[1].startswith('UNSUPPORTED_') or stop[1] == 'OVERLAY_CODE_MISMATCH') or stop[2] != 'ARM9':
        print('Loop ends: stop is not an admissible ARM9 frontier'); break
    target = int(stop[4],16)
    ram = ram_image()
    if ITCM_BASE <= (target & ~1) < ITCM_BASE+ITCM_SIZE:
        add = itcm_neighbourhood(target & ~1, set(itcm_extras))
        if not add:
            print(f'Loop ends: ITCM target {target:08X} has no recovered body (or is already admitted)'); break
        itcm_extras += add
        itcm_file.write_text(''.join(f'{x:08X}\n' for x in itcm_extras))
        print(f'ADMIT ITCM {target:08X} +{len(add)} bodies', flush=True)
        continue
    shared_hit = next((ov for ov in SHARED if resident(ov, target & ~1, ram)), None)
    if shared_hit is not None:
        table = shared[shared_hit]; st = [r[0] for r in table]
        i = bisect.bisect_right(st, target & ~1)-1
        if (i < 0 or (target & ~1) >= table[i][1]) and not add_entry(target & ~1, stop[1] == 'UNSUPPORTED_EXCHANGE' and target & 1):
            print(f'Loop ends: overlay {shared_hit} target {target:08X} could not be generated'); break
        add = shared_neighbourhood(shared_hit, target & ~1, set(shared_extras[shared_hit]))
        if not add:
            print(f'Loop ends: overlay {shared_hit} target {target:08X} already admitted'); break
        shared_extras[shared_hit] += add
        shared_files[shared_hit].write_text(''.join(f'{x:08X}\n' for x in shared_extras[shared_hit]))
        print(f'ADMIT overlay {shared_hit} {target:08X} +{len(add)} bodies', flush=True)
        continue
    have = set(re.findall(r'M5_BANK\(0, 0x([0-9A-F]+)u',(work/'full/overlay0_banks.inc').read_text()))
    have = {int(x,16) for x in have} | set(extras)
    add = neighbourhood(target, have)
    if not add and row_of(target) is None and add_entry(target & ~1, stop[1] == 'UNSUPPORTED_EXCHANGE' and target & 1):
        add = neighbourhood(target & ~1, have)
    if not add:
        print(f'Loop ends: target {target:08X} has no generated ov0/ov4/main body (or is already admitted)'); break
    extras += add
    extras_file.write_text(''.join(f'{x:08X}\n' for x in extras))
    print(f'ADMIT {target:08X} +{len(add)} bodies', flush=True)

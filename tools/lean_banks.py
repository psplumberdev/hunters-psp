#!/usr/bin/env python3
"""Fast mode, item 1: write a lean copy of generated bank C for the PSP build.

usage: lean_banks.py CPU IN.c OUT.c        (CPU: 9 or 7)

The vendored generated/ files are never modified; this writes a transformed
copy. Per guest instruction the generator emits exact-timing bookkeeping
(insn counter, trace hooks, per-access cycle classes, cycle combine, an
interrupt/slice poll). The lean copy keeps guest semantics and every resume
label, and:
  * drops the trace hook, insn counter and trace events (no-ops in the PSP
    performance runtime);
  * replaces code/data cycle classes with 1 per access (the m5 runtime's own
    slow-path costs) so each instruction's cost folds to a constant;
  * replaces runtime_tick(...) with a plain add of that constant;
  * keeps the slice/IRQ poll only where control can loop or enter: function
    entry and targets of backward gotos. Straight-line and forward code runs
    to the next poll without checking.
Timing becomes approximate (Fast mode); behaviour, labels and dispatch are
unchanged.
"""
import os, re, shutil, sys
from pathlib import Path

cpu, src, dst = sys.argv[1], sys.argv[2], sys.argv[3]
# CPU 'L': IN.c is already a lean copy; apply only pass 2 (local cycles).
relean = cpu == 'L'
arm9 = cpu == '9'
text = open(src).read()

label_re = re.compile(r'^L_([0-9A-F]{8}):$')
goto_re = re.compile(r'goto L_([0-9A-F]{8});')
func_re = re.compile(r'^void (\w+)\(void\) \{$')

lines = text.split('\n')
# Pass 1: per function, label line numbers and goto sources -> loop heads.
keep_poll = set()          # (function start line, label) that keep the poll
func_start = None
labels = {}
gotos = []
def close_function():
    for line_no, target in gotos:
        if target in labels and labels[target] <= line_no:
            keep_poll.add((func_start, target))
for n, line in enumerate(lines):
    if func_re.match(line):
        if func_start is not None: close_function()
        func_start, labels, gotos = n, {}, []
        first_label = True
        continue
    m = label_re.match(line)
    if m and func_start is not None:
        labels[m[1]] = n
        # (The entry poll is now emitted at the top of every body; see below.)
        continue
    for m in goto_re.finditer(line):
        gotos.append((n, m[1]))
if func_start is not None: close_function()

tick_combine = re.compile(r'^(\s*)runtime_tick\(g_nds_active == NDS_ARM9 \? arm9_cycle_combine\((\w+), (\w+), (\w+), [^)]*\) : arm7_cycle_combine\((\w+), [^;]*\);$')
tick_refill = re.compile(r'^(\s*)runtime_tick\(g_nds_active == NDS_ARM9 \? arm9_refill_cycles\([^)]*\) : arm7_refill_cycles\([^)]*\)\);$')
memcyc = re.compile(r'^(\s*)\{ uint32_t _m = runtime_mem_cycles\([^;]*\); (_cyc_\w+) \+= _m; (_data_\w+) \+= _m; \}$')
tick_any = re.compile(r'^(\s*)runtime_tick\(g_nds_active == NDS_ARM9 \? .*\);$')
numc = re.compile(r'^(\s*uint32_t _code_\w+ = )nds_code_numc\(.*\);$')
out = [] if not relean else list(lines)
func_start = None
current_label = None
stats = dict(poll_kept=0, poll_dropped=0, ticks=0, other_ticks=0)
for n, line in enumerate(lines if not relean else []):
    if func_re.match(line):
        func_start = n
        # Poll once at EVERY dispatch entry, mid-body entries included: guest
        # loops that cross bodies (B/BL/return into the middle of another
        # body) never pass a function start or a local backward goto, and
        # without this they would never see a pending IRQ or the slice end
        # (V47 first build: unbounded native recursion in the idle loop).
        out.append(line)
        out.append('    if (runtime_should_yield()) return;')
        stats['poll_kept'] += 1
        continue
    m = label_re.match(line)
    if m:
        current_label = m[1]
    s = line.strip()
    if s == 'if (g_insn_hook_armed) runtime_insn_slow();' or s == '++g_insn_count[g_nds_active];':
        continue
    if s.startswith('runtime_trace_event(') and s.endswith(');'):
        continue
    if s == 'if (runtime_should_yield()) return;':
        if (func_start, current_label) in keep_poll:
            stats['poll_kept'] += 1
            out.append(line)
        else:
            stats['poll_dropped'] += 1
        continue
    m = numc.match(line)
    if m:
        out.append(m[1] + '1u;'); continue
    m = memcyc.match(line)
    if m:
        out.append(f'{m[1]}{{ {m[2]} += 1u; {m[3]} += 1u; }}'); continue
    m = tick_combine.match(line)
    if m:
        stats['ticks'] += 1
        expr = f'{m[2]} + {m[3]} + {m[4]}' if arm9 else m[5]
        out.append(f'{m[1]}g_runtime_cycles += (uint32_t)({expr});'); continue
    m = tick_refill.match(line)
    if m:
        stats['ticks'] += 1
        out.append(f'{m[1]}g_runtime_cycles += {"1u" if arm9 else "3u"};'); continue
    m = tick_any.match(line)
    if m:
        # Remaining shapes (refill folded into combine, literal combines):
        # a taken branch or PC write; charge a refill-sized constant.
        stats['other_ticks'] += 1
        out.append(f'{m[1]}g_runtime_cycles += {"2u" if arm9 else "3u"};'); continue
    out.append(line)
# Pass 2 (V48, M5_LEAN_LOCAL=1, default): per guest instruction block
# (from its L_ label to the next label or the end of the function), a block
# that makes no real call (only the inline flag/condition macros of
# lean_prelude.h), never reads the guest PC and never returns except through
# its trailing unwinding check is "plain": nothing outside the function can
# observe the guest PC, the cycle count or the unwinding flag while it runs.
# Plain blocks drop their R[15] stores and unwinding check and add their
# cycles to a function-local _lc; every other block, every poll and the
# function end first add _lc to g_runtime_cycles (and polls store the PC they
# resume at). The same totals reach the global at the same observation points.
PURE_CALLS = {'cpsr_c', 'arm_cond_passes_i', 'arm_set_nzcv_sub', 'arm_set_nzcv_add',
              'arm_set_nzc_logic', 'runtime_mul_cycles', 'runtime_unwinding',
              'runtime_live_transfer', 'if', 'switch', 'while', 'for', 'sizeof'}
call_re = re.compile(r'\b([A-Za-z_]\w*)\s*\(')
pc_store_re = re.compile(r'^\s*g_cpu\.R\[15\] = 0x[0-9A-F]{8}u;$')
cyc_re = re.compile(r'^(\s*)g_runtime_cycles \+= (.*);$')
UNW = 'if (runtime_unwinding()) return;'
SYNC = 'g_runtime_cycles += _lc; _lc = 0u;'
def code_of(line):
    return re.sub(r'/\*.*?\*/', '', line)
def block_plain(blk):
    for i, line in enumerate(blk):
        c = code_of(line)
        st = c.strip()
        if not st: continue
        if st == UNW:
            if i != len(blk) - 1 and not all(not code_of(x).strip() or code_of(x).strip().startswith('goto L_') for x in blk[i+1:]):
                pass
            continue
        if pc_store_re.match(c): continue
        if 'R[15]' in c: return False
        if 'return' in c: return False
        if st.startswith('if (runtime_should_yield())'): return False
        for m in call_re.finditer(c):
            if m[1] not in PURE_CALLS: return False
    return True
def local_pass(lines):
    res = []
    st = dict(plain=0, other=0)
    i = 0; n = len(lines)
    in_func = False
    while i < n:
        line = lines[i]
        if func_re.match(line):
            in_func = True
            res.append(line); res.append('    uint32_t _lc = 0u;')
            i += 1; continue
        if in_func and line == '}':
            res.append('    ' + SYNC); res.append(line); in_func = False
            i += 1; continue
        m = label_re.match(line)
        if not (in_func and m):
            res.append(line); i += 1; continue
        j = i + 1
        while j < n and not label_re.match(lines[j]) and lines[j] != '}' and not func_re.match(lines[j]):
            j += 1
        blk = lines[i+1:j]
        res.append(line)
        if block_plain(blk):
            st['plain'] += 1
            res.append('    ;')  # old GCC: a label may not precede a declaration
            for b in blk:
                c = code_of(b).strip()
                if pc_store_re.match(code_of(b)) or c == UNW: continue
                mc = cyc_re.match(b)
                if mc: res.append(f'{mc[1]}_lc += {mc[2]};'); continue
                res.append(b)
        else:
            st['other'] += 1
            res.append('    ' + SYNC)
            for b in blk:
                if b.strip() == 'if (runtime_should_yield()) return;':
                    # The poll may take an IRQ with R[15] as the return PC.
                    res.append(f'    g_cpu.R[15] = 0x{m[1]}u; if (runtime_should_yield()) return;'); continue
                res.append(b)
        i = j
    return res, st
if os.environ.get('M5_LEAN_LOCAL', '1') == '1':
    out, st2 = local_pass(out)
    stats.update(st2)
if os.environ.get('M5_LEAN_DIRECT_MEM', '1') == '1' and not relean:
    # Item 2: direct memory access (m5-probe/lean_prelude.h, copied next to dst).
    k = out.index('#include "runtime_arm.h"')
    out.insert(k + 1, '#include "lean_prelude.h"')
    shutil.copy2(Path(__file__).resolve().parents[1] / 'm5-probe/lean_prelude.h', Path(dst).parent / 'lean_prelude.h')
# An inline MSR may unmask a pending IRQ: m5_update_fast_limit() lets a masked
# pending IRQ keep the fast yield path, so drop the fast limit after it.
_msr = re.compile(r'(g_cpu\.cpsr = \(g_cpu\.cpsr & ~0x[0-9A-F]+u\) \| \(_msrv_[0-9A-F]+ & 0x[0-9A-F]+u\);)$')
out = [_msr.sub(r'\1 g_nds_fast_limit = 0; /* m5: an MSR may unmask a pending IRQ */', l) for l in out]
open(dst, 'w').write('\n'.join(out))
print(f'{src.split("/")[-1]}: ' + ' '.join(f'{k}={v}' for k, v in stats.items()))

#!/usr/bin/env python3
"""Native pass (step 1 of the "shed the DS emulation" plan, 2026-12-28).

usage: native_banks.py IN.c OUT.c [--stats]

Input: a lean bank file (tools/lean_banks.py pass 2 output: lean2/, ov0_p*,
itcm_p*, m5x_bodies). Output: the same functions, rewritten so the C compiler
can treat guest code like native code:

  * ARM registers R0-R15 and the CPSR flags live in C locals (R_n, F_N..F_V,
    R_CPSR) instead of g_cpu. They are written back (spilled) only where the
    runtime can look at them: calls out (link/dispatch/SWI/MSR/coproc), polls,
    and returns. Bus accesses never look at guest registers.
  * Branches to a label in the same function become plain gotos. Before,
    every forward branch went through runtime_link_branch: a dispatcher call
    that re-entered the function from the top through its entry switch.
  * Resume labels are kept only where execution can actually resume: the
    function entry, goto targets, the instruction after a call/SWI/MSR/
    coprocessor op, and poll points. The entry switch lists only those;
    any other PC is handed to the interpreter until its next branch
    (m5n_resume_miss), which is what the runtime already does for PCs it has
    no code for.
  * Per-instruction "if (runtime_unwinding()) return;" checks are dropped
    except right after calls out (bus accesses do not unwind; a halt or fault
    raised by one is seen at the next poll, which now also checks unwinding).
  * Cycle counts accumulate in the local _lc and reach g_runtime_cycles at
    spills and polls.
  * runtime_inline_leaf_admit() is constant 0 in this runtime: the inlined
    leaf copies are dropped as dead code.

A poll is added before every converted backward goto, so every loop still
yields to the scheduler (verify mode: before every converted goto).
"""
import re
import sys

src, dst = sys.argv[1], sys.argv[2]
stats = '--stats' in sys.argv
# --verify: change only where registers/flags live and how in-function
# branches jump. Keep every label, every unwinding check, the cycle updates
# where they were, and a poll at every converted branch target (the old path
# polled at the function entry it re-entered). Runs must then match the lean
# build byte for byte.
verify = '--verify' in sys.argv
# --entries FILE: hex PCs that other code can enter (call/branch/return
# targets found in all banks, plus resume misses seen in host runs). Their
# labels are kept so the dispatcher can resume there.
entries = set()
# --hand FILE: entry PCs with a hand-written body M5H_<PC>() in
# m5-probe/native_hand.h, run at the entry in fast mode only.
hand = set()
if '--hand' in sys.argv and not verify:
    for w in open(sys.argv[sys.argv.index('--hand') + 1]).read().split():
        if not w.startswith('#'): hand.add('%08X' % int(w, 16))
if '--entries' in sys.argv:
    for w in open(sys.argv[sys.argv.index('--entries') + 1]).read().split():
        entries.add('%08X' % int(w, 16))
text = open(src).read()
lines = text.split('\n')

func_re = re.compile(r'^void (\w+)\(void\) \{$')
label_re = re.compile(r'^L_([0-9A-F]{8}):$')
goto_re = re.compile(r'goto L_([0-9A-F]{8});')
case_re = re.compile(r'^\s*case 0x([0-9A-F]{8})u: goto L_([0-9A-F]{8});$')
reg_re = re.compile(r'g_cpu\.R\[(\d+)\]')
slot_re = re.compile(r'\{ static NdsLinkSlot (_lnk_\w+_[bf]) = \{0, 0u, 0x([0-9A-F]{8})u, 0\};$')

# Calls that hand control to the runtime and may read or change guest state.
WRAP = ('runtime_link_call(', 'runtime_link_branch(', 'runtime_link_fallthrough(',
        'runtime_dispatch_with_exchange(', 'runtime_dispatch(', 'runtime_swi(',
        'runtime_coproc_write(', 'runtime_coproc_cdp(', 'runtime_msr_cpsr(',
        'runtime_write_user_reg(', 'runtime_read_user_reg(', 'runtime_exception_return(',
        'runtime_msr_spsr(')
direct_call_re = re.compile(r'^\s*(?:mph|m5x)_\w+\(\);\s*$')
# Wrapped calls after which execution can resume inside this function.
RESUMING = ('runtime_link_call(', 'runtime_swi(', 'runtime_coproc_write(', 'runtime_coproc_cdp(',
            'runtime_msr_cpsr(', 'runtime_write_user_reg(')

ldr_re = re.compile(r'\{ uint32_t _w = bus_read_u32\((\w+) & ~3u\); uint32_t _rot = \((\w+) & 3u\) \* 8u; (\w+) = \(_rot == 0u\) \? _w : \(\(_w >> _rot\) \| \(_w << \(32u - _rot\)\)\); \}')
ldrh_re = re.compile(r'\{ uint32_t _h = bus_read_u16\((\w+) & ~1u\); if \((\w+) & 1u\) (\w+) = \(\(_h >> 8\) \| \(_h << 24\)\); else \3 = _h; \}()')
kbase_re = re.compile(r'^\s*uint32_t _base_(\w+) = 0x([0-9A-F]+)u;$')
koff_re = re.compile(r'^\s*_off_(\w+) = 0x([0-9A-F]+)u;$')
kea_re = re.compile(r'^\s*uint32_t _ea_(\w+) = _base_(\w+) ([+-]) _off_(\w+);$')
kconst = {}
str_re = re.compile(r'bus_write_u32\((\w+) & ~3u, ')
strh_re = re.compile(r'bus_write_u16\((\w+) & ~1u, ')

def is_wrapped(line):
    return any(w in line for w in WRAP) or bool(direct_call_re.match(line))

out = []
nstat = dict(funcs=0, labels_in=0, labels_kept=0, gotos_new=0, polls_new=0, unw_dropped=0)

LEAF_MAX = 6  # ARM instructions: tiny leaves (OS_DisableInterrupts and the like)
def small_leaf_inline(body, maxn):
    """Keep the pasted leaf copy only where the leaf is at most maxn ARM
    instructions (V55/V56 hardware: big pasted copies cost more in the
    instruction cache than the call saves; tiny ones save a whole linked
    call). The others become '0 && ...' as before."""
    out = list(body)
    ins = re.compile(r'uint32_t _cyc_[0-9A-F]{8} = ')
    for i, l in enumerate(out):
        if 'runtime_inline_leaf_admit(' not in l or '0 && runtime_inline_leaf_admit(' in l:
            continue
        ind = len(l) - len(l.lstrip())
        cnt = 0
        for j in range(i + 1, min(len(out), i + 4000)):
            t = out[j]
            if t.strip().startswith('} else {') and len(t) - len(t.lstrip()) <= ind:
                break
            if ins.search(t):
                cnt += 1
        if maxn == 0 or cnt > maxn:
            out[i] = l.replace('runtime_inline_leaf_admit(', '0 && runtime_inline_leaf_admit(')
        else:
            nstat['leaf_inlined'] = nstat.get('leaf_inlined', 0) + 1
    return out

IRQ_LEAVES = {'020882E0': 'DISABLE_IRQ', '020882F4': 'RESTORE_IRQ', '020882CC': 'ENABLE_IRQ'}
slotdef_re = re.compile(r'static NdsLinkSlot (_lnk_\w+) = \{0, 0u, 0x([0-9A-F]{8})u, 0\};')

def share_exits(o):
    """Fast mode: every exit that spills and leaves (return, return-dispatch,
    link fall-through/branch) jumps to one shared block per function instead
    of repeating the register spill (the spill stores the same locals at
    every site). Same operations in the same order: only code size changes."""
    used = set()
    out = []
    rets = []
    cl = re.compile(r'M5N_SP\(\); runtime_link_call\((&_lnk_[0-9A-F]{8}_[a-z]+)\); M5N_RLC\(\);')
    ms = re.compile(r'M5N_SP\(\); runtime_msr_cpsr\(([^;]*), 1u\); M5N_RL\(\);')
    dx = re.compile(r'M5N_SP\(\); runtime_dispatch_with_exchange\(([^;]*)\);( return;)? M5N_RL\(\);')
    lk = re.compile(r'M5N_SP\(\); runtime_link_(fallthrough|branch)\((&_lnk_[0-9A-F]{8}_[a-z]+)\); M5N_RL\(\);')
    n = len(o)
    # V63 fused calls: "push return hint; spill; runtime_link_call; reload;
    # if unwinding return; if R15 != ret cancel hint and return" becomes one
    # main.c helper call m5n_call(slot, ret, T) in the shared call block (same
    # operations, same order; the reload has no side effects). The push line
    # and the two check lines at the call site are dropped.
    fuse = '--no-fused-calls' not in sys.argv and '--no-shared-calls' not in sys.argv
    fused = {}
    if fuse:
        o = list(o)
        pr = re.compile(r'^\s*m5n_push_return\(R_CPSR, 0x([0-9A-F]{8})u\);$')
        for i, l in enumerate(o):
            m = cl.search(l) if l is not None else None
            if not m or i + 2 >= n: continue
            j = i - 1
            while j >= 0 and i - j <= 8 and not (o[j] is not None and pr.match(o[j])): j -= 1
            if j < 0 or i - j > 8: continue
            ret = pr.match(o[j])[1]
            if any(o[k] is None or cl.search(o[k]) or 'goto' in o[k] or 'return' in o[k] or re.match(r'^L_', o[k]) for k in range(j + 1, i)):
                continue
            if o[i + 1].strip() != 'if (runtime_unwinding()) return;': continue
            if o[i + 2].strip() != 'if (R_15 != 0x%su) { runtime_call_cancel_return(0x%su); return; }' % (ret, ret): continue
            fused[i] = ret
            o[j] = None; o[i + 1] = None; o[i + 2] = None
        nstat['fused_calls'] = nstat.get('fused_calls', 0) + len(fused)
    for i, l in enumerate(o):
        if l is None: continue
        nxt = o[i + 1].strip() if i + 1 < n and o[i + 1] is not None else ''
        m = dx.search(l)
        if m and (m[2] or nxt == 'return;'):
            l = l[:m.start()] + '_m5dx = (%s); goto M5N_X_DX;' % m[1] + l[m.end():]
            used.add('DX')
        m = lk.search(l)
        if m and nxt == 'return;':
            k = 'FT' if m[1] == 'fallthrough' else 'BR'
            l = l[:m.start()] + '_m5ls = %s; goto M5N_X_%s;' % (m[2], k) + l[m.end():]
            used.add(k)
        if 'M5N_SP(); return;' in l:
            l = l.replace('M5N_SP(); return;', 'goto M5N_X_RET;')
            used.add('RET')
        if '--no-shared-calls' not in sys.argv:
            m = cl.search(l)
            sm = slotdef_re.search(o[i - 1]) if (m and i in fused and i > 0 and o[i - 1] is not None) else None
            leaf = IRQ_LEAVES.get(sm[2]) if (sm and sm[1] == m[1][1:] and '--no-irq-leaves' not in sys.argv) else None
            if m and i in fused and leaf:
                # V64: OS_DisableIrq/RestoreIrq/EnableIrq at a BL site run
                # inline (native_hand.h M5H_SITE_*) when admitted, else the call.
                k = len(rets); rets.append(k)
                l = l[:m.start()] + ('if (M5N_LEAF_ADMIT(%s, mph_arm9_coverage_020882cc) && M5H_SITE_OK()) { M5H_SITE_%s(0x%su); } '
                     'else { _m5dx = 0x%su; _m5ls = %s; _m5ra = &&M5N_R%d; goto M5N_X_FCALL; } M5N_R%d:;') % (m[1], leaf, fused[i], fused[i], m[1], k, k) + l[m.end():]
                used.add('FCALL')
                nstat['irq_leaf_sites'] = nstat.get('irq_leaf_sites', 0) + 1
            elif m and i in fused:
                k = len(rets); rets.append(k)
                l = l[:m.start()] + '_m5dx = 0x%su; _m5ls = %s; _m5ra = &&M5N_R%d; goto M5N_X_FCALL; M5N_R%d:;' % (fused[i], m[1], k, k) + l[m.end():]
                used.add('FCALL')
            elif m:
                k = len(rets); rets.append(k)
                l = l[:m.start()] + '_m5ls = %s; _m5ra = &&M5N_R%d; goto M5N_X_CALL; M5N_R%d:;' % (m[1], k, k) + l[m.end():]
                used.add('CALL')
            m = ms.search(l)
            if m:
                k = len(rets); rets.append(k)
                l = l[:m.start()] + '_m5dx = (%s); _m5ra = &&M5N_R%d; goto M5N_X_MSR; M5N_R%d:;' % (m[1], k, k) + l[m.end():]
                used.add('MSR')
        out.append(l)
    # V63 fused return: "if the return hint matches, spill and return, else
    # spill and dispatch" -> one shared block: spill, then the hint lookup,
    # then dispatch if it missed. The lookup now runs after the spill, so it
    # sees the T bit the BX set (what the lean code passed it).
    if 'DX' in used and 'RET' in used and '--no-fused-returns' not in sys.argv:
        bx = re.compile(r'^(\s*)_m5dx = \((.*)\); goto M5N_X_DX;$')
        k = 0
        while k + 1 < len(out):
            if out[k].strip() == 'if (runtime_call_should_return(R_15)) { goto M5N_X_RET; }':
                m = bx.match(out[k + 1])
                if m:
                    out[k] = '%s_m5dx = (%s); goto M5N_X_BX;' % (m[1], m[2])
                    del out[k + 1]
                    used.add('BX')
                    nstat['fused_returns'] = nstat.get('fused_returns', 0) + 1
            k += 1
    if not used:
        return out
    # declarations right after the entry locals
    for i, l in enumerate(out):
        if 'M5N_FLAG_LOCALS(); M5N_MEM_LOCALS();' in l:
            out[i] = l + ' uint32_t _m5dx; NdsLinkSlot *_m5ls; void *_m5ra;'
            break
    out.append('    return;')
    if 'RET' in used: out.append('M5N_X_RET: M5N_SP(); return;')
    if 'BX' in used: out.append('M5N_X_BX: M5N_SP(); if (!runtime_call_should_return(R_15)) runtime_dispatch_with_exchange(_m5dx); return;')
    if 'DX' in used: out.append('M5N_X_DX: M5N_SP(); runtime_dispatch_with_exchange(_m5dx); return;')
    if 'FT' in used: out.append('M5N_X_FT: M5N_SP(); runtime_link_fallthrough(_m5ls); return;')
    if 'BR' in used: out.append('M5N_X_BR: M5N_SP(); runtime_link_branch(_m5ls); return;')
    if 'FCALL' in used: out.append('M5N_X_FCALL: M5N_SPNC(); if (M5N_FCALL()) return; _lc = 0u; M5N_RLC(); goto *_m5ra;')
    if 'CALL' in used: out.append('M5N_X_CALL: M5N_SP(); runtime_link_call(_m5ls); M5N_RLC(); goto *_m5ra;')
    if 'MSR' in used: out.append('M5N_X_MSR: M5N_SP(); runtime_msr_cpsr(_m5dx, 1u); M5N_RL(); goto *_m5ra;')
    nstat['shared_exits'] = nstat.get('shared_exits', 0) + 1
    return out

def process(name, body):
    """body: list of lines between the function's '{' and '}' (exclusive)."""
    nstat['funcs'] += 1
    # Drop inlined leaf copies: the admit call is constant 0 here.
    # Fast mode (step 4): leaf bodies pasted in at call sites run when
    # runtime_inline_leaf_admit() accepts them; verify mode keeps the calls.
    # Off by default (V55 hardware: smaller code wins; the pasted copies
    # make a bank ~12% bigger); --leaf-inline turns them on in fast mode.
    if verify or '--leaf-inline' not in sys.argv:
        body = small_leaf_inline(body, 0 if verify else LEAF_MAX)
    # Labels and their positions.
    labels = {}
    for i, l in enumerate(body):
        m = label_re.match(l)
        if m: labels[m[1]] = i
    nstat['labels_in'] += len(labels)
    # 1. Intra-function branches/fall-throughs -> goto.
    i = 0
    nb = []
    while i < len(body):
        l = body[i]
        m = slot_re.search(l)
        if m and i + 1 < len(body) and m[2] in labels and ('runtime_link_branch(&' + m[1] + ')' in body[i + 1] or 'runtime_link_fallthrough(&' + m[1] + ')' in body[i + 1]):
            indent = l[:len(l) - len(l.lstrip())]
            # The old path re-entered the function through its entry poll.
            # Verify mode keeps that poll on every converted branch; perf mode
            # only on backward ones (loops), so every loop still yields.
            if verify or labels[m[2]] <= i:
                nb.append(indent + 'g_cpu.R[15] = 0x%su; if (runtime_should_yield()) return; /*m5npoll*/' % m[2])
                nstat['polls_new'] += 1
            nb.append(indent + 'goto L_%s; /*m5n*/' % m[2])
            nstat['gotos_new'] += 1
            i += 2
            continue
        nb.append(l)
        i += 1
    body = nb
    converted = set()
    for l in body:
        mm = re.match(r'^\s*goto L_([0-9A-F]{8});$', l)
    labels = {}
    for i, l in enumerate(body):
        m = label_re.match(l)
        if m: labels[m[1]] = i
    # 2. Which labels are needed.
    order = sorted(labels, key=lambda k: labels[k])
    keep = set()
    if order: keep.add(order[0])
    backward = set()
    for i, l in enumerate(body):
        if case_re.match(l):
            continue
        for m in goto_re.finditer(l):
            t = m[1]
            if t not in labels: continue
            # a goto to the label that immediately follows is a no-op
            j = i + 1
            while j < len(body) and body[j].strip() in ('', ';'): j += 1
            if j < len(body) and label_re.match(body[j]) and label_re.match(body[j])[1] == t and l.strip() == 'goto L_%s;' % t:
                continue
            keep.add(t)
            if labels[t] <= i: backward.add(t)
    # label of each line (block start), to find "next label" after resuming calls
    cur = None
    line_label = []
    for l in body:
        m = label_re.match(l)
        if m: cur = m[1]
        line_label.append(cur)
    resume_after = set()
    for i, l in enumerate(body):
        if any(w in l for w in RESUMING) or direct_call_re.match(l):
            resume_after.add(line_label[i])
        if 'runtime_should_yield()' in l and line_label[i] and '/*m5npoll*/' not in l:
            keep.add(line_label[i])
    for k, lab in enumerate(order):
        if lab in resume_after and k + 1 < len(order):
            keep.add(order[k + 1])
    # explicit return-address constants of calls are resume points too
    for l in body:
        m = re.search(r'runtime_call_push_return\(0x([0-9A-F]{8})u\)', l)
        if m and m[1] in labels: keep.add(m[1])
    keep |= entries & set(labels)
    keep |= hand & set(labels)
    conv_targets = set(re.findall(r'goto L_([0-9A-F]{8}); /\*m5n\*/', '\n'.join(body)))
    if verify:
        keep = set(labels)
    nstat['labels_kept'] += len(keep)
    has_poll = set()
    for i, l in enumerate(body):
        if 'runtime_should_yield()' in l and line_label[i]: has_poll.add(line_label[i])

    # 3. Registers used / written, flags written.
    used = set(); written = set(); flags_w = False
    for l in body:
        for m in reg_re.finditer(l): used.add(int(m[1]))
        for m in re.finditer(r'g_cpu\.R\[(\d+)\]\s*(?:[-+*/&|^]|<<|>>)?=(?!=)', l): written.add(int(m[1]))
        if 'arm_set_' in l or 'g_cpu.cpsr |=' in l or 'g_cpu.cpsr &=' in l or 'g_cpu.cpsr = ' in l: flags_w = True
    used.add(15); written.add(15)
    # V64: an inline IRQ leaf (share_exits) writes r0-r2 as the callee would
    if not verify and '--no-irq-leaves' not in sys.argv and any(
            slotdef_re.search(l) and slotdef_re.search(l)[2] in IRQ_LEAVES for l in body):
        used |= {0, 1, 2}; written |= {0, 1, 2}
    sp = ''.join('g_cpu.R[%d] = R_%d, ' % (r, r) for r in sorted(written))
    if flags_w: sp += 'g_cpu.cpsr = M5N_CPSR_VAL, '
    sp += 'g_runtime_cycles += _lc, _lc = 0u'
    rl = ''.join('R_%d = g_cpu.R[%d], ' % (r, r) for r in sorted(used)) + 'M5N_LOAD_FLAGS(), M5N_MEM_RELOAD()'
    decl = 'uint32_t ' + ', '.join('R_%d = g_cpu.R[%d]' % (r, r) for r in sorted(used)) + '; M5N_FLAG_LOCALS(); M5N_MEM_LOCALS();'
    o = []
    o.append('#define M5N_SP() (%s)' % sp)
    # spill without the cycle flush (the fused call adds _lc itself)
    # and without the CPSR store: m5n_callf packs and stores the flags
    o.append('#define M5N_SPNC() (%s)' % (sp.replace(', g_runtime_cycles += _lc, _lc = 0u', '').replace('g_runtime_cycles += _lc, _lc = 0u', '(void)0').replace(', g_cpu.cpsr = M5N_CPSR_VAL', '').replace('g_cpu.cpsr = M5N_CPSR_VAL', '(void)0')))
    if flags_w:
        o.append('#define M5N_FCALL() m5n_callf(_m5ls, _m5dx, _lc, R_CPSR, F_N, F_Z, F_C, F_V)')
    else:
        o.append('#define M5N_FCALL() m5n_call(_m5ls, _m5dx, (R_CPSR & CPSR_T_BIT) ? 1u : 0u, _lc)')
    o.append('#define M5N_RL() (%s)' % rl)
    # After a guest call (BL/BLX through runtime_link_call) the callee has
    # restored r4-r11 (AAPCS callee-saved; the SDK's code and its OS context
    # switch keep them), so fast mode reloads only r0-r3, r12-r15 and flags.
    rlc = ''.join('R_%d = g_cpu.R[%d], ' % (r, r) for r in sorted(used) if r <= 3 or r >= 12) + 'M5N_LOAD_FLAGS(), M5N_MEM_RELOAD()'
    o.append('#define M5N_RLC() (%s)' % (rl if verify else rlc))
    o.append('void %s(void) {' % name)
    clean = False
    in_switch = False
    decl_done = False
    for i, l in enumerate(body):
        s = l.strip()
        if s == 'uint32_t _lc = 0u;':
            o.append(l); continue
        if not decl_done and (s == 'if (runtime_should_yield()) return;' and not in_switch):
            # entry poll: g_cpu already holds the whole state, no spill needed
            o.append(l); o.append('    ' + decl); decl_done = True; continue
        if not decl_done and (s.startswith('if (g_cpu.R[15] != ') or label_re.match(l)):
            o.append('    ' + decl); decl_done = True
        if s.startswith('switch (g_cpu.R[15])'):
            in_switch = True; o.append(l); continue
        if in_switch:
            m = case_re.match(l)
            if m:
                if m[2] in keep: o.append(l)
                continue
            if s.startswith('default: runtime_dispatch_bad_entry'):
                o.append(l.replace('runtime_dispatch_bad_entry(g_cpu.R[15]); return;', 'm5n_resume_miss(g_cpu.R[15]); return;'))
                in_switch = False
                continue
            o.append(l); continue
        m = label_re.match(l)
        if m:
            clean = False
            if m[1] in hand:  # any path reaching this PC runs the hand body
                o.append(l)
                o.append('    M5H_%s();' % m[1])
                nstat['hand'] = nstat.get('hand', 0) + 1
                continue
            if m[1] not in keep:
                continue
            o.append(l)
            continue
        mg = re.match(r'^goto L_([0-9A-F]{8});(?: /\*m5n\*/)?$', s)
        if mg and mg[1] not in keep:
            continue  # fall-through to the next instruction, whose label is gone
        if s == 'g_runtime_cycles += _lc; _lc = 0u;' and not verify:
            continue
        if s.startswith('runtime_live_transfer('):
            continue
        if s == 'if (runtime_unwinding()) return;':
            if clean: o.append(l)
            elif verify: o.append(l.replace('return;', '{ M5N_SP(); return; }'))
            else: nstat['unw_dropped'] += 1
            continue
        if not verify: l = l.replace('g_runtime_cycles += ', '_lc += ')
        if not verify and 'if (runtime_inline_leaf_admit(' in l and '--no-irq-leaves' not in sys.argv:
            l = l.replace('if (runtime_inline_leaf_admit(', 'if (M5N_LEAF_ADMIT(')
        if not verify:
            mk = re.match(r'^\s*(?:uint32_t )?_(base|off)_(\w+)\b', l)
            if mk: kconst.pop(mk[1][0] + mk[2], None)  # any other value: not constant
            mk = kbase_re.match(l)
            if mk: kconst['b' + mk[1]] = int(mk[2], 16)
            mk = koff_re.match(l)
            if mk: kconst['o' + mk[1]] = int(mk[2], 16)
            mk = kea_re.match(l)
            if mk: kconst.pop('e' + mk[1], None)
            if mk and mk[1] == mk[2] == mk[4] and 'b' + mk[1] in kconst and 'o' + mk[1] in kconst:
                b, f = kconst.pop('b' + mk[1]), kconst.pop('o' + mk[1])
                kconst['e' + mk[1]] = (b + f if mk[3] == '+' else b - f) & 0xFFFFFFFF
        if not verify and '--no-mem-helpers' not in sys.argv and 'bus_' in l:
            # V63: an LDR from a constant main-RAM address (literal pool):
            # m5_ram segment symbol + small offset (lui + lw on the PSP).
            def kld(m):
                e = kconst.get('e' + m[1][4:]) if m[1].startswith('_ea_') else None
                if m[1] != m[2] or e is None or e & 3 or not (0x02000000 <= e < 0x02400000):
                    return m[0]
                o = e - 0x02000000
                nstat['kram_loads'] = nstat.get('kram_loads', 0) + 1
                return '%s = M5N_KLD(%d, 0x%04X);' % (m[3], o >> 15, o & 0x7FFF)
            if '--no-kld' not in sys.argv:
                l = ldr_re.sub(kld, l)
            # V63: the ARM unaligned-access rules (LDR rotate, LDRH rotate,
            # STR/STRH address masking) move into the access helpers
            # (native_prelude.h M5N_LDR32...): one call per access in the
            # generated code instead of the call plus the rotate.
            l = ldr_re.sub(lambda m: '%s = M5N_LDR32(%s);' % (m[3], m[1]) if m[1] == m[2] else m[0], l)
            l = ldrh_re.sub(lambda m: '%s = M5N_LDRH(%s);' % (m[3], m[1]) if m[1] == m[2] else m[0], l)
            l = str_re.sub(lambda m: 'M5N_STR32(%s, ' % m[1], l)
            l = strh_re.sub(lambda m: 'M5N_STRH(%s, ' % m[1], l)
        l = reg_re.sub(lambda mm: 'R_%s' % mm[1], l)
        l = re.sub(r'g_cpu\.cpsr = ([^;]+);', r'M5N_SET_CPSR(\1);', l)
        l = l.replace('g_cpu.cpsr |=', 'R_CPSR |=').replace('g_cpu.cpsr &=', 'R_CPSR &=')
        l = l.replace('g_cpu.cpsr', 'M5N_CPSR_VAL')
        if not verify: l = l.replace('g_nds_fast_limit = 0; /* m5: an MSR may unmask', 'M5N_MSR_LIMIT(); /* m5: an MSR may unmask')
        l = l.replace('runtime_call_push_return(', 'm5n_push_return(R_CPSR, ')
        if 'if (runtime_should_yield()) return;' in l:
            l = l.replace('if (runtime_should_yield()) return;', 'if (M5N_YIELD()) return;')
            o.append(l); continue
        if 'if (runtime_slice_yield())' in l:
            l = l.replace('if (runtime_slice_yield())', 'if (M5N_SLICE_YIELD())').replace('return; }', 'M5N_SP(); return; }')
            o.append(l); continue
        if is_wrapped(l):
            indent = l[:len(l) - len(l.lstrip())]
            core = l.strip()
            trailer = ''
            if core.endswith('}') and not core.startswith('{'):
                # "runtime_link_call(&slot); }" closing the slot block
                core, trailer = core[:-1].rstrip(), ' }'
            o.append(indent + 'M5N_SP(); ' + core + (' M5N_RLC();' if core.startswith('runtime_link_call(') else ' M5N_RL();') + trailer)
            clean = True
            continue
        if clean and s.startswith('if (g_cpu.R[15] != ') and 'runtime_call_cancel_return' in s:
            o.append(l); continue
        if s == '}' or s == '':
            o.append(l); continue
        if 'return;' in l:
            if clean and s == 'return;':
                o.append(l); continue
            l = l.replace('return;', '{ M5N_SP(); return; }')
            o.append(l); clean = False; continue
        clean = False
        o.append(l)
    o.append('    M5N_SP();')
    if not verify and '--no-shared-exits' not in sys.argv:
        o = share_exits(o)
    o.append('}')
    o.append('#undef M5N_SP')
    o.append('#undef M5N_SPNC')
    o.append('#undef M5N_FCALL')
    o.append('#undef M5N_RL')
    o.append('#undef M5N_RLC')
    return o

i = 0
n = len(lines)
while i < n:
    l = lines[i]
    m = func_re.match(l)
    if m:
        j = i + 1
        while j < n and lines[j] != '}': j += 1
        out.extend(process(m[1], lines[i + 1:j]))
        i = j + 1
        continue
    if l.strip() == '#include "lean_prelude.h"':
        out.append(l)
        if not verify: out.append('#define M5N_PERF 1')
        out.append('#include "native_prelude.h"'); i += 1; continue
    out.append(l)
    i += 1

open(dst, 'w').write('\n'.join(out))
if stats:
    print(src, nstat)

#!/usr/bin/env python3
"""hand_gen.py BANK.c FUNC START END NAME
Emit an M5H_<NAME>() body (native_hand.h style) for a straight-line ARM run
START..END (inclusive) of the generated function FUNC in BANK.c (a native
stage file). Cycles per instruction (code + data + int) are read from the
generated C, so the body charges _lc exactly as the generated code does.
Supported: push/pop (stm/ldm r13!), add/sub/mov/orr/adds/cmps with
immediates or shifted registers, ldr/str [rn,#imm], smull/smlal, and the
condition codes eq/ne on those. The last instruction may be a conditional
bx r14 (the body returns; when the condition fails it jumps to the label
named by --else LABEL)."""
import re, sys

bank, func, start, end, name = sys.argv[1:6]
els = sys.argv[sys.argv.index('--else') + 1] if '--else' in sys.argv else None
start, end = int(start, 16), int(end, 16)
src = open(bank).read()
body = src[src.index('void %s(void) {' % func):]
body = body[:body.index('\n}\n')]

ins = []
for m in re.finditer(r'/\* ([0-9A-F]{8})  [0-9a-f]{8} A ([^*]*?) \*/', body):
    a = int(m.group(1), 16)
    if start <= a <= end:
        ins.append((a, m.group(2).strip()))

def cyc(a):
    t = '%08X' % a
    i = re.findall(r'_int_%s = (\d+)u;' % t, body)
    d = len(re.findall(r'_data_%s \+= 1u' % t, body))
    return 1 + d + (int(i[-1]) if i else 0)

def R(r):
    r = r.strip()
    return {'r13': 'R_13', 'r14': 'R_14', 'r15': 'R_15', 'sp': 'R_13', 'lr': 'R_14'}.get(r, 'R_' + r[1:])

def op2(s):
    s = s.strip()
    if s.startswith('#'):
        return '0x%08Xu' % (int(s[1:], 0) & 0xFFFFFFFF)
    m = re.match(r'(r\d+),(lsl|lsr|asr) #(\d+)$', s)
    if m:
        r, k, n = R(m.group(1)), m.group(2), int(m.group(3))
        if k == 'lsl': return '(%s << %d)' % (r, n)
        if k == 'lsr': return '(%s >> %d)' % (r, n)
        return '(uint32_t)((int32_t)%s >> %d)' % (r, n)
    return R(s)

out = []
total = 0
for k, (a, t) in enumerate(ins):
    c = cyc(a)
    last = k == len(ins) - 1
    line = None
    m = re.match(r'smull raw=0x([0-9a-f]{8})$', t) or re.match(r'smlal raw=0x([0-9a-f]{8})$', t)
    if m:
        w = int(m.group(1), 16)
        hi, lo, rs, rm = (w >> 16) & 15, (w >> 12) & 15, (w >> 8) & 15, w & 15
        acc = 'smlal' in t
        p = '(int64_t)(int32_t)R_%d * (int64_t)(int32_t)R_%d' % (rm, rs)
        if acc:
            line = '{ uint64_t _p = ((uint64_t)R_%d << 32 | R_%d) + (uint64_t)(%s); R_%d = (uint32_t)_p; R_%d = (uint32_t)(_p >> 32); }' % (hi, lo, p, lo, hi)
        else:
            line = '{ uint64_t _p = (uint64_t)(%s); R_%d = (uint32_t)_p; R_%d = (uint32_t)(_p >> 32); }' % (p, lo, hi)
        out.append('    %s _lc += %du; \\' % (line, c)); total += c; continue
    m = re.match(r'(ldr|str)(eq|ne)? (r\d+),\[(r\d+)(?:,#(0x[0-9a-f]+|\d+))?\]$', t)
    if m:
        o, cc, rd, rn, off = m.groups()
        ea = '(%s + 0x%Xu)' % (R(rn), int(off, 0) if off else 0)
        s = ('%s = bus_read_u32(%s & ~3u);' % (R(rd), ea)) if o == 'ldr' else ('bus_write_u32(%s & ~3u, %s);' % (ea, R(rd)))
        assert not cc
        out.append('    %s _lc += %du; \\' % (s, c)); total += c; continue
    m = re.match(r'(stm|ldm)(eq|ne)? r13!,\{([r0-9,]+)\}$', t)
    if m:
        o, cc, regs = m.groups(); regs = regs.split(',')
        n = len(regs)
        if o == 'stm':
            s = 'uint32_t _b = R_13 - %du; ' % (4 * n) + ' '.join('bus_write_u32((_b + %du) & ~3u, %s);' % (4 * i, R(r)) for i, r in enumerate(regs)) + ' R_13 = _b;'
        else:
            s = 'uint32_t _b = R_13; ' + ' '.join('%s = bus_read_u32((_b + %du) & ~3u);' % (R(r), 4 * i) for i, r in enumerate(regs)) + ' R_13 = _b + %du;' % (4 * n)
        s = '{ ' + s + ' }'
        if cc:
            z = 'F_Z' if cc == 'eq' else '!F_Z'
            out.append('    if (%s) { %s _lc += %du; } else _lc += 1u; \\' % (z, s, c))
        else:
            out.append('    %s _lc += %du; \\' % (s, c)); total += c
        continue
    m = re.match(r'(add|sub|orr|mov|cmp)(eq|ne)?(s)? (.*)$', t)
    if m:
        o, cc, sf, args = m.groups()
        # "rd,rn,op2": op2 may be "rm,lsl #n"
        parts = args.split(',')
        if o in ('mov',):
            rd = R(parts[0]); e = op2(','.join(parts[1:])); s = '%s = %s;' % (rd, e)
            assert not sf
        elif o == 'cmp':
            s = 'M5H_CMP(%s, %s);' % (R(parts[0]), op2(','.join(parts[1:])))
        else:
            rd, rn = R(parts[0]), R(parts[1]); e = op2(','.join(parts[2:]))
            sym = {'add': '+', 'sub': '-', 'orr': '|'}[o]
            if sf:
                assert o == 'add'
                s = '{ uint32_t _x = %s, _y = %s, _r = _x + _y; F_N = _r >> 31; F_Z = _r == 0u; F_C = _r < _x; F_V = (~(_x ^ _y) & (_x ^ _r)) >> 31; %s = _r; }' % (rn, e, rd)
            else:
                s = '%s = %s %s %s;' % (rd, rn, sym, e)
        if cc:
            z = 'F_Z' if cc == 'eq' else '!F_Z'
            out.append('    if (%s) %s _lc += %du; \\' % (z, s, c))
        else:
            out.append('    %s _lc += %du; \\' % (s, c)); total += c
        continue
    m = re.match(r'bx(eq|ne)? r14$', t)
    if m and last:
        cc = m.group(1)
        z = 'F_Z' if cc == 'eq' else '!F_Z'
        out.append('    if (%s) { _lc += 1u; M5H_BX_LR(); } \\' % z)
        out.append('    _lc += 1u; goto %s; \\' % els if els else '    _lc += 1u; \\')
        continue
    sys.exit('unsupported: %08X %s' % (a, t))

print('/* %s %08X..%08X: generated by tools/hand_gen.py from %s (%d instructions) */' % (name, start, end, func, len(ins)))
print('#define M5H_%s() do { \\' % name)
print('\n'.join(out))
print('    } while (0)')

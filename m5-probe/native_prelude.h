/* native_prelude.h: helpers for bank files rewritten by tools/native_banks.py
   (step 1 of the native plan). Included after runtime_arm.h and lean_prelude.h.

   Guest registers and flags are C locals inside each generated function:
     R_0..R_15   ARM registers (only those the function uses)
     R_CPSR      CPSR without N/Z/C/V (mode, T, I, F, Q bits)
     F_N F_Z F_C F_V   flags as 0/1
   Each function defines M5N_SP() (write the locals it changes back to g_cpu
   and flush _lc) and M5N_RL() (reload after a call out). */
#ifndef M5_NATIVE_PRELUDE_H
#define M5_NATIVE_PRELUDE_H

#define M5N_FLAG_LOCALS() \
    uint32_t R_CPSR = g_cpu.cpsr, F_N = (R_CPSR >> 31) & 1u, F_Z = (R_CPSR >> 30) & 1u, \
             F_C = (R_CPSR >> 29) & 1u, F_V = (R_CPSR >> 28) & 1u; (void)F_N; (void)F_Z; (void)F_C; (void)F_V
#define M5N_LOAD_FLAGS() (R_CPSR = g_cpu.cpsr, F_N = (R_CPSR >> 31) & 1u, F_Z = (R_CPSR >> 30) & 1u, \
    F_C = (R_CPSR >> 29) & 1u, F_V = (R_CPSR >> 28) & 1u)
/* Inline same-mode MSR: the runtime sees the new I/F bits at once. */
#define M5N_SET_CPSR(v) do { uint32_t _nc = (v); g_cpu.cpsr = _nc; R_CPSR = _nc; F_N = (_nc >> 31) & 1u; \
    F_Z = (_nc >> 30) & 1u; F_C = (_nc >> 29) & 1u; F_V = (_nc >> 28) & 1u; } while (0)
#define M5N_CPSR_VAL ((R_CPSR & 0x0FFFFFFFu) | (F_N << 31) | (F_Z << 30) | (F_C << 29) | (F_V << 28))

/* Condition codes over the flag locals. */
#undef arm_cond_passes_i
#define arm_cond_passes_i(c) m5n_cond((c), F_N, F_Z, F_C, F_V)
static inline __attribute__((always_inline)) int m5n_cond(unsigned c, uint32_t n, uint32_t z, uint32_t cf, uint32_t v) {
    switch (c & 0xFu) {
        case 0x0: return z;                 case 0x1: return !z;
        case 0x2: return cf;                case 0x3: return !cf;
        case 0x4: return n;                 case 0x5: return !n;
        case 0x6: return v;                 case 0x7: return !v;
        case 0x8: return cf && !z;          case 0x9: return !cf || z;
        case 0xA: return n == v;            case 0xB: return n != v;
        case 0xC: return !z && n == v;      case 0xD: return z || n != v;
        case 0xE: return 1;                 default: return 0;
    }
}
#undef cpsr_c
#define cpsr_c() (F_C)
#undef arm_set_nzcv_sub
#undef arm_set_nzcv_add
#undef arm_set_nzc_logic
#define arm_set_nzcv_sub(a, b, r) do { uint32_t _fa = (a), _fb = (b), _fr = (r); \
    F_N = _fr >> 31; F_Z = _fr == 0u; F_C = _fa >= _fb; F_V = ((_fa ^ _fb) & (_fa ^ _fr)) >> 31; } while (0)
#define arm_set_nzcv_add(a, b, r) do { uint32_t _fa = (a), _fb = (b), _fr = (r); \
    F_N = _fr >> 31; F_Z = _fr == 0u; F_C = _fr < _fa; F_V = (~(_fa ^ _fb) & (_fa ^ _fr)) >> 31; } while (0)
#define arm_set_nzcv_adc(a, b, c, r) do { uint32_t _fa = (a), _fb = (b), _fc = (c) & 1u, _fr = (r); \
    F_N = _fr >> 31; F_Z = _fr == 0u; F_C = _fc ? (_fr <= _fa) : (_fr < _fa); F_V = (~(_fa ^ _fb) & (_fa ^ _fr)) >> 31; } while (0)
#define arm_set_nzcv_sbc(a, b, c, r) do { uint32_t _fa = (a), _fb = (b), _fc = (c) & 1u, _fr = (r); \
    F_N = _fr >> 31; F_Z = _fr == 0u; F_C = _fc ? (_fa >= _fb) : (_fa > _fb); F_V = ((_fa ^ _fb) & (_fa ^ _fr)) >> 31; } while (0)
#define arm_set_nzc_logic(r, c) do { uint32_t _fr = (r), _fc = (c); F_N = _fr >> 31; F_Z = _fr == 0u; F_C = _fc ? 1u : 0u; } while (0)

/* Polls. Both flush _lc first. M5N_YIELD writes the state back before the
   slow check (it may take an IRQ, which saves R15/CPSR); it also yields when
   a bus access raised unwinding (halt, fault) since the last check. */
#define M5N_YIELD() (g_runtime_cycles += _lc, _lc = 0u, \
    g_runtime_cycles >= g_nds_fast_limit && (M5N_SP(), g_nds_unwinding || runtime_should_yield_slow()))
#define M5N_SLICE_YIELD() (g_runtime_cycles += _lc, _lc = 0u, \
    g_runtime_cycles >= g_nds_fast_limit && (g_nds_unwinding || (runtime_slice_yield)()))

/* After an inline same-mode MSR (R_CPSR holds the new value): the fast
   limit must drop to 0 only when the MSR leaves IRQs unmasked while one is
   pending. Every other limit input (slice end, timers, card, IE/IF/IME via
   irq_recompute) is unchanged by an MSR, so the slow check that a reset
   would force does nothing. */
extern uint32_t m5_irq_pending[2];
extern int m5_msr_exact;
#define M5N_MSR_LIMIT() do { if (m5_msr_exact || (!(R_CPSR & 0x80u) && m5_irq_pending[NDS_STATIC_CPU])) g_nds_fast_limit = 0; } while (0)

/* V64: a resolved slot whose leader is the expected body admits without the
   runtime_inline_leaf_admit call (it set fn and key itself). */
#define M5N_LEAF_ADMIT(s, f) (((s)->key == (s)->target_pc && (s)->fn == (f)) || runtime_inline_leaf_admit((s), (f)))
void m5n_resume_miss(uint32_t pc);           /* main.c: entry at a PC with no resume label */
/* V63 fused call (native_banks.py share_exits): add the caller's pending
   cycles (after its register spill), push the return hint, run
   runtime_link_call, then 1 if the caller must return (unwinding, or the
   callee came back elsewhere: hint cancelled), else 0. */
int m5n_call(NdsLinkSlot *s, uint32_t ret, uint32_t thumb, uint32_t lc);
/* The same with the CPSR store of the spill: g_cpu.cpsr = cpsr (flag bits
   cleared) | N/Z/C/V given as 0/1, before the cycle flush. */
int m5n_callf(NdsLinkSlot *s, uint32_t ret, uint32_t lc, uint32_t cpsr, uint32_t n, uint32_t z, uint32_t c, uint32_t v);
/* V63: an aligned word read at a compile-time constant address in the low
   4 MB of main RAM (PC-relative literal-pool loads, ~40% of word reads in
   the generated code) reads m5_ram directly. Same result as the bus: main.c
   checks once that the DTCM window never overlaps 02000000-023FFFFF
   (M5_KRAM_DTCM_OVERLAP in the log otherwise). */
#if defined(NDS_STATIC_CPU) && NDS_STATIC_CPU == 0 && !defined(M5N_NO_KRAM)
#define M5N_KRAM(a) (__builtin_constant_p(a) && (uint32_t)(a) - 0x02000000u < 0x00400000u && !((uint32_t)(a) & 3u))
#else
#define M5N_KRAM(a) 0
#endif
#define M5N_KRAM_R32(a, other) (M5N_KRAM(a) ? m5_ram[((uint32_t)(a) & 0x3FFFFFu) >> 2] : (other))
void m5n_push_return_t(uint32_t pc, uint32_t thumb);
#define m5n_push_return(cpsr, pc) m5n_push_return_t((pc), ((cpsr) & CPSR_T_BIT) ? 1u : 0u)


#ifndef M5N_PERF
#define M5N_MEM_LOCALS() do {} while (0)
#define M5N_MEM_RELOAD() 0
#endif

#ifdef M5N_PERF
/* Fast mode memory path. Every generated word access is aligned (the
   generator masks with ~3), DTCM is 16 KB at a 16 KB-aligned base (CP15
   region; main.c checks), and its window bounds are function locals reloaded
   after every call out (only a CP15 write, itself a call out, moves them).
   DTCM writes no longer bump a page generation: nothing reads DTCM's. */
extern uint32_t m5_ram[0x400000 / 4], m5_dtcm[], m5_ram_page_gen[];
#define M5N_RAM_GEN(o) do { uint32_t _g = m5_ram_page_gen[(o) >> 12] + 1u; m5_ram_page_gen[(o) >> 12] = _g + (_g == 0u); } while (0)
#if NDS_STATIC_CPU == 0
#define M5N_MEM_LOCALS() uint32_t M_DB = g_busf_dtcm_base, M_DL = g_busf_dtcm_limit
#define M5N_MEM_RELOAD() (M_DB = g_busf_dtcm_base, M_DL = g_busf_dtcm_limit)
#define M5N_IN_DTCM(a) ((uint32_t)((a) - M_DB) < M_DL)
#else
#define M5N_MEM_LOCALS() do {} while (0)
#define M5N_MEM_RELOAD() 0
#define M5N_IN_DTCM(a) 0
#endif
#define M5N_IN_RAM(a) (((a) >> 24) == 2u)
#define M5N_R(T, a, slow) ({ uint32_t _a = (a); T _v; \
    if (_a & (sizeof(T) - 1u)) _v = slow(_a); /* unaligned: the slow bus (folds away when aligned) */ \
    else if (M5N_IN_DTCM(_a)) _v = *(T *)((uint8_t *)m5_dtcm + (_a & 0x3FFFu)); \
    else if (M5N_IN_RAM(_a)) _v = *(T *)((uint8_t *)m5_ram + (_a << 10 >> 10)); \
    else _v = slow(_a); _v; })
#define M5N_W(T, a, v, slow) do { uint32_t _a = (a); T _v = (T)(v); \
    if (_a & (sizeof(T) - 1u)) slow(_a, _v); \
    else if (M5N_IN_DTCM(_a)) *(T *)((uint8_t *)m5_dtcm + (_a & 0x3FFFu)) = _v; \
    else if (M5N_IN_RAM(_a)) { uint32_t _o = _a << 10 >> 10; *(T *)((uint8_t *)m5_ram + _o) = _v; M5N_RAM_GEN(_o); } \
    else slow(_a, _v); } while (0)
#undef bus_read_u32
#undef bus_read_u16
#undef bus_read_u8
#undef bus_write_u32
#undef bus_write_u16
#undef bus_write_u8
#define bus_read_u32(a) M5N_KRAM_R32((a), M5N_R(uint32_t, (a), m5n_slow_r32))
#define bus_read_u16(a) M5N_R(uint16_t, (a), m5n_slow_r16)
#define bus_read_u8(a) M5N_R(uint8_t, (a), m5n_slow_r8)
#define bus_write_u32(a, v) M5N_W(uint32_t, (a), (v), m5n_slow_w32)
#define bus_write_u16(a, v) M5N_W(uint16_t, (a), (v), m5n_slow_w16)
#define bus_write_u8(a, v) M5N_W(uint8_t, (a), (v), m5n_slow_w8)
#if NDS_STATIC_CPU == 0
/* ARM9: not RAM/DTCM means the slow bus (ITCM, I/O, VRAM...). */
#define m5n_slow_r32(a) bus_read_u32_slow(a)
#define m5n_slow_r16(a) bus_read_u16_slow(a)
#define m5n_slow_r8(a) bus_read_u8_slow(a)
#define m5n_slow_w32(a, v) bus_write_u32_slow((a), (v))
#define m5n_slow_w16(a, v) bus_write_u16_slow((a), (v))
#define m5n_slow_w8(a, v) bus_write_u8_slow((a), (v))
#else
/* ARM7: the lean helpers (its WRAM window, then the slow bus). */
#define m5n_slow_r32(a) m5l_r32(a)
#define m5n_slow_r16(a) m5l_r16(a)
#define m5n_slow_r8(a) m5l_r8(a)
#define m5n_slow_w32(a, v) m5l_w32((a), (v))
#define m5n_slow_w16(a, v) m5l_w16((a), (v))
#define m5n_slow_w8(a, v) m5l_w8((a), (v))
#endif
#endif

/* Direct memory for ARM9 word accesses: main RAM and DTCM are plain arrays at
   link-time addresses (main.c m5_ram/m5_dtcm); a write bumps its 4 KB page
   generation like the lean path (code guards depend on it). Same results as
   m5l_r32/m5l_w32: ITCM stays on the slow bus (g_busf_itcm_limit is 0). */
#if defined(NDS_STATIC_CPU) && NDS_STATIC_CPU == 0 && !defined(M5N_PERF)
extern uint32_t m5_ram[], m5_dtcm[], m5_ram_page_gen[], m5_dtcm_page_gen[];
M5L_INLINE uint32_t m5n_r32(uint32_t a) {
    const uint32_t d = a - g_busf_dtcm_base;
    if (d < g_busf_dtcm_limit) { if (!(d & 3u)) return m5_dtcm[d >> 2]; return bus_read_u32_slow(a); }
    if (a - 0x02000000u < 0x01000000u && !(a & 3u)) return m5_ram[(a & 0x3FFFFFu) >> 2];
    return bus_read_u32_slow(a);
}
M5L_INLINE void m5n_w32(uint32_t a, uint32_t v) {
    const uint32_t d = a - g_busf_dtcm_base;
    if (d < g_busf_dtcm_limit && !(d & 3u)) {
        uint32_t g; m5_dtcm[d >> 2] = v; g = m5_dtcm_page_gen[d >> 12] + 1u; m5_dtcm_page_gen[d >> 12] = g ? g : 1u; return;
    }
    if (d >= g_busf_dtcm_limit && a - 0x02000000u < 0x01000000u && !(a & 3u)) {
        const uint32_t o = a & 0x3FFFFFu; uint32_t g;
        m5_ram[o >> 2] = v; g = m5_ram_page_gen[o >> 12] + 1u; m5_ram_page_gen[o >> 12] = g ? g : 1u; return;
    }
    bus_write_u32_slow(a, v);
}
#undef bus_read_u32
#undef bus_write_u32
#define bus_read_u32(a) m5n_r32(a)
#define bus_write_u32(a, v) m5n_w32((a), (v))
#endif

#endif

#if defined(M5N_PERF) && defined(M5N_OOL) && defined(NDS_STATIC_CPU) && NDS_STATIC_CPU == 0
/* -DM5N_OOL (ARM9): memory accesses through main.c's shared helpers. */
uint32_t m5o_r32(uint32_t), m5o_r16(uint32_t), m5o_r8(uint32_t);
void m5o_w32(uint32_t, uint32_t), m5o_w16(uint32_t, uint32_t), m5o_w8(uint32_t, uint32_t);
#undef bus_read_u32
#undef bus_read_u16
#undef bus_read_u8
#undef bus_write_u32
#undef bus_write_u16
#undef bus_write_u8
#define bus_read_u32(a) M5N_KRAM_R32((a), m5o_r32(a))
#define bus_read_u16(a) ((uint16_t)m5o_r16(a))
#define bus_read_u8(a) ((uint8_t)m5o_r8(a))
#define bus_write_u32(a, v) m5o_w32((a), (uint32_t)(v))
#define bus_write_u16(a, v) m5o_w16((a), (uint32_t)(v))
#define bus_write_u8(a, v) m5o_w8((a), (uint32_t)(v))
#endif
#if defined(M5N_PERF) && defined(M5N_OOL) && defined(NDS_STATIC_CPU) && NDS_STATIC_CPU == 1
/* -DM5N_OOL (ARM7): memory accesses through main.c's shared helpers. */
uint32_t m5o7_r32(uint32_t), m5o7_r16(uint32_t), m5o7_r8(uint32_t);
void m5o7_w32(uint32_t, uint32_t), m5o7_w16(uint32_t, uint32_t), m5o7_w8(uint32_t, uint32_t);
#undef bus_read_u32
#undef bus_read_u16
#undef bus_read_u8
#undef bus_write_u32
#undef bus_write_u16
#undef bus_write_u8
#define bus_read_u32(a) m5o7_r32(a)
#define bus_read_u16(a) ((uint16_t)m5o7_r16(a))
#define bus_read_u8(a) ((uint8_t)m5o7_r8(a))
#define bus_write_u32(a, v) m5o7_w32((a), (uint32_t)(v))
#define bus_write_u16(a, v) m5o7_w16((a), (uint32_t)(v))
#define bus_write_u8(a, v) m5o7_w8((a), (uint32_t)(v))
#endif
/* V63 (native_banks.py): ARM LDR/LDRH/STR/STRH address rules as one
   operation. Generic forms: exactly the code the generator used to paste
   (LDR rotates an unaligned word, LDRH rotates by 8, stores mask the
   address). ARM9 -DM5N_OOL: one main.c helper call per access. */
/* M5N_KLD(seg, off): the word at main RAM byte offset seg*0x8000+off, for
   a constant-address LDR the generator resolved (literal pools). On the PSP
   each 32 KB segment is its own symbol (main.c m5_ram_kN), so GCC 4.3 emits
   lui + lw instead of building m5_ram + a large offset. */
#if defined(M5N_PERF) && defined(M5N_OOL) && defined(NDS_STATIC_CPU) && NDS_STATIC_CPU == 0 && defined(__mips__)
extern uint32_t m5_ram_k0[], m5_ram_k1[], m5_ram_k2[], m5_ram_k3[], m5_ram_k4[], m5_ram_k5[], m5_ram_k6[],
    m5_ram_k7[], m5_ram_k8[], m5_ram_k9[], m5_ram_k10[], m5_ram_k11[], m5_ram_k12[], m5_ram_k13[], m5_ram_k14[],
    m5_ram_k15[], m5_ram_k16[], m5_ram_k17[], m5_ram_k18[], m5_ram_k19[], m5_ram_k20[], m5_ram_k21[],
    m5_ram_k22[], m5_ram_k23[], m5_ram_k24[], m5_ram_k25[], m5_ram_k26[], m5_ram_k27[], m5_ram_k28[],
    m5_ram_k29[], m5_ram_k30[], m5_ram_k31[], m5_ram_k32[], m5_ram_k33[], m5_ram_k34[], m5_ram_k35[],
    m5_ram_k36[], m5_ram_k37[], m5_ram_k38[], m5_ram_k39[], m5_ram_k40[], m5_ram_k41[], m5_ram_k42[],
    m5_ram_k43[], m5_ram_k44[], m5_ram_k45[], m5_ram_k46[], m5_ram_k47[], m5_ram_k48[], m5_ram_k49[],
    m5_ram_k50[], m5_ram_k51[], m5_ram_k52[], m5_ram_k53[], m5_ram_k54[], m5_ram_k55[], m5_ram_k56[],
    m5_ram_k57[], m5_ram_k58[], m5_ram_k59[], m5_ram_k60[], m5_ram_k61[], m5_ram_k62[], m5_ram_k63[],
    m5_ram_k64[], m5_ram_k65[], m5_ram_k66[], m5_ram_k67[], m5_ram_k68[], m5_ram_k69[], m5_ram_k70[],
    m5_ram_k71[], m5_ram_k72[], m5_ram_k73[], m5_ram_k74[], m5_ram_k75[], m5_ram_k76[], m5_ram_k77[],
    m5_ram_k78[], m5_ram_k79[], m5_ram_k80[], m5_ram_k81[], m5_ram_k82[], m5_ram_k83[], m5_ram_k84[],
    m5_ram_k85[], m5_ram_k86[], m5_ram_k87[], m5_ram_k88[], m5_ram_k89[], m5_ram_k90[], m5_ram_k91[],
    m5_ram_k92[], m5_ram_k93[], m5_ram_k94[], m5_ram_k95[], m5_ram_k96[], m5_ram_k97[], m5_ram_k98[],
    m5_ram_k99[], m5_ram_k100[], m5_ram_k101[], m5_ram_k102[], m5_ram_k103[], m5_ram_k104[], m5_ram_k105[],
    m5_ram_k106[], m5_ram_k107[], m5_ram_k108[], m5_ram_k109[], m5_ram_k110[], m5_ram_k111[], m5_ram_k112[],
    m5_ram_k113[], m5_ram_k114[], m5_ram_k115[], m5_ram_k116[], m5_ram_k117[], m5_ram_k118[], m5_ram_k119[],
    m5_ram_k120[], m5_ram_k121[], m5_ram_k122[], m5_ram_k123[], m5_ram_k124[], m5_ram_k125[], m5_ram_k126[],
    m5_ram_k127[];
#define M5N_KLD(seg, off) (m5_ram_k##seg[(off) >> 2])
#else
#define M5N_KLD(seg, off) (m5_ram[((seg) * 0x8000u + (off)) >> 2])
#endif
#define M5N_LDR32_GEN(a) ({ uint32_t _la = (a); uint32_t _w = bus_read_u32(_la & ~3u); uint32_t _rot = (_la & 3u) * 8u; \
    (_rot == 0u) ? _w : ((_w >> _rot) | (_w << (32u - _rot))); })
#define M5N_LDRH_GEN(a) ({ uint32_t _la = (a); uint32_t _h = bus_read_u16(_la & ~1u); (_la & 1u) ? ((_h >> 8) | (_h << 24)) : _h; })
#if defined(M5N_PERF) && defined(M5N_OOL) && defined(NDS_STATIC_CPU) && NDS_STATIC_CPU == 0
uint32_t m5o_ldr32(uint32_t), m5o_ldrh(uint32_t);
void m5o_str32(uint32_t, uint32_t), m5o_strh(uint32_t, uint32_t);
#define M5N_LDR32(a) M5N_KRAM_R32((a), m5o_ldr32(a))
#define M5N_LDRH(a) m5o_ldrh(a)
#define M5N_STR32(a, v) m5o_str32((a), (uint32_t)(v))
#define M5N_STRH(a, v) m5o_strh((a), (uint32_t)(v))
#else
#define M5N_LDR32(a) M5N_LDR32_GEN(a)
#define M5N_LDRH(a) M5N_LDRH_GEN(a)
#define M5N_STR32(a, v) bus_write_u32((a) & ~3u, v)
#define M5N_STRH(a, v) bus_write_u16((a) & ~1u, v)
#endif
#ifdef M5N_PERF
#include "native_hand.h"
#endif

/* lean_prelude.h: Fast mode item 2, direct memory access for the lean bank
   copies written by tools/lean_banks.py (included right after runtime_arm.h).

   Same results as runtime_arm.h's bus_read_* / bus_write_* fast paths under
   the m5 runtime, with three facts of this runtime folded in:
     - g_runtime_deep_trace is never set (m5 has no deep trace);
     - runtime_note_live_write() is a no-op;
     - performance builds keep page generations only (NDS_BUSF_PAGE_GEN_ONLY).
   The window lookup is forced inline and word/halfword accesses use a direct
   load when aligned, instead of a memcpy call per access (the old PSP
   compiler does not inline memcpy at -Os). Anything not in a fast window
   still goes to the runtime's slow path, so I/O and VRAM behave as before. */
#ifndef M5_LEAN_PRELUDE_H
#define M5_LEAN_PRELUDE_H

#define M5L_INLINE static inline __attribute__((always_inline))

/* Inline only the hot windows: ARM9 DTCM (stack) and main RAM; ARM7 main
   RAM and its own WRAM. Everything else takes the runtime's slow path, which
   resolves the same windows (ITCM, shared WRAM) and all I/O. */
M5L_INLINE uint8_t *m5l_hot(uint32_t addr, uint32_t width, const NdsBusFastWin **win, uint32_t *offp) {
    const NdsBusFastWin *w; uint32_t off;
    if (g_nds_active == NDS_ARM9) {
        if (addr < g_busf_itcm_limit) return 0;
        { const uint32_t d = addr - g_busf_dtcm_base;
          if (d < g_busf_dtcm_limit) { w = &g_busf_dtcm; off = d; goto hit; } }
    }
    if (addr - 0x02000000u < 0x01000000u) { w = &g_busf_main; off = addr & w->mask; goto hit; }
    if (g_nds_active != NDS_ARM9 && addr - 0x03800000u < 0x00800000u) { w = &g_busf_wram_hi[g_nds_active]; off = addr & w->mask; goto hit; }
    return 0;
hit:
    if (!w->data || off + width > w->mask + 1u) return 0;
    *win = w; *offp = off;
    return w->data + off;
}
M5L_INLINE void m5l_note(const NdsBusFastWin *w, uint32_t off, uint32_t width) {
    const uint32_t first = off >> 12u, last = (off + width - 1u) >> 12u;
    uint32_t page;
    for (page = first; page <= last; ++page) { const uint32_t g = w->gen[page] + 1u; w->gen[page] = g ? g : 1u; }
}
M5L_INLINE uint32_t m5l_r32(uint32_t a) {
    const NdsBusFastWin *w; uint32_t off; uint8_t *p = m5l_hot(a, 4u, &w, &off);
    if (p && !((uintptr_t)p & 3u)) return *(const uint32_t *)p;
    return bus_read_u32_slow(a);
}
uint16_t m5l_r16(uint32_t a); /* out of line: main.c (M5_LEAN_HELPERS) */
uint8_t m5l_r8(uint32_t a); /* out of line: main.c (M5_LEAN_HELPERS) */
void m5l_w32(uint32_t a, uint32_t v); /* out of line: main.c (M5_LEAN_HELPERS) */
void m5l_w16(uint32_t a, uint16_t v); /* out of line: main.c (M5_LEAN_HELPERS) */
void m5l_w8(uint32_t a, uint8_t v); /* out of line: main.c (M5_LEAN_HELPERS) */
#ifdef M5_LEAN_DEFINE_HELPERS
/* One out-of-line copy each, compiled into main.c (any CPU at run time). */
uint16_t m5l_r16(uint32_t a) {
    const NdsBusFastWin *w; uint32_t off; uint8_t *p = m5l_hot(a, 2u, &w, &off);
    if (p && !((uintptr_t)p & 1u)) return *(const uint16_t *)p;
    return bus_read_u16_slow(a);
}
uint8_t m5l_r8(uint32_t a) {
    const NdsBusFastWin *w; uint32_t off; uint8_t *p = m5l_hot(a, 1u, &w, &off);
    if (p) return *p;
    return bus_read_u8_slow(a);
}
void m5l_w32(uint32_t a, uint32_t v) {
    const NdsBusFastWin *w; uint32_t off; uint8_t *p = m5l_hot(a, 4u, &w, &off);
    if (p && !((uintptr_t)p & 3u)) { *(uint32_t *)p = v; m5l_note(w, off, 4u); return; }
    bus_write_u32_slow(a, v);
}
void m5l_w16(uint32_t a, uint16_t v) {
    const NdsBusFastWin *w; uint32_t off; uint8_t *p = m5l_hot(a, 2u, &w, &off);
    if (p && !((uintptr_t)p & 1u)) { *(uint16_t *)p = v; m5l_note(w, off, 2u); return; }
    bus_write_u16_slow(a, v);
}
void m5l_w8(uint32_t a, uint8_t v) {
    const NdsBusFastWin *w; uint32_t off; uint8_t *p = m5l_hot(a, 1u, &w, &off);
    if (p) { *p = v; m5l_note(w, off, 1u); return; }
    bus_write_u8_slow(a, v);
}
#else
#define bus_read_u32(a) m5l_r32(a)
#define bus_read_u16(a) m5l_r16(a)
#define bus_read_u8(a) m5l_r8(a)
#define bus_write_u32(a, v) m5l_w32((a), (v))
#define bus_write_u16(a, v) m5l_w16((a), (v))
#define bus_write_u8(a, v) m5l_w8((a), (v))
/* The rest of the per-instruction machinery the lean copy keeps. */
#define runtime_unwinding() (g_nds_unwinding != 0u)
#define runtime_should_yield() (g_runtime_cycles >= g_nds_fast_limit && runtime_should_yield_slow())
/* Backward-branch check, gated the same way: below the fast limit
   should_yield_common(0) does nothing (a pending unmasked IRQ, a fault or
   unwinding zero the limit; card.irq never outlives card_update or a card
   write, which zeroes it too). The inner name is not re-expanded. */
#ifndef M5_LEAN_DEFINE_HELPERS
#define runtime_slice_yield() (g_runtime_cycles >= g_nds_fast_limit && runtime_slice_yield())
#endif
/* V48: flag and condition helpers forced inline. The bank files are built
   with -Os and NDS_COMPACT_RUNTIME, under which runtime_arm.h's "inline"
   helpers stayed calls (arm_cond_passes_i 1.2% and arm_set_nzcv_sub 1.0%
   of a gameplay frame as separate functions); the flag setters are extern
   in main.c. Same results as main.c's set_flags() and the header's
   arm_cond_passes_i (CPSR N=31 Z=30 C=29 V=28). */
M5L_INLINE int m5l_cond(unsigned cond) {
    const uint32_t p = g_cpu.cpsr;
    const uint32_t n = (p >> 31) & 1u, z = (p >> 30) & 1u, c = (p >> 29) & 1u, v = (p >> 28) & 1u;
    switch (cond & 0xFu) {
        case 0x0: return z != 0;                 case 0x1: return z == 0;
        case 0x2: return c != 0;                 case 0x3: return c == 0;
        case 0x4: return n != 0;                 case 0x5: return n == 0;
        case 0x6: return v != 0;                 case 0x7: return v == 0;
        case 0x8: return (c != 0) && (z == 0);   case 0x9: return (c == 0) || (z != 0);
        case 0xA: return n == v;                 case 0xB: return n != v;
        case 0xC: return (z == 0) && (n == v);   case 0xD: return (z != 0) || (n != v);
        case 0xE: return 1;                      default:  return 0;
    }
}
M5L_INLINE void m5l_flags(uint32_t r, uint32_t c, uint32_t v) {
    g_cpu.cpsr = (g_cpu.cpsr & 0x0FFFFFFFu) | (r & 0x80000000u) | (r ? 0u : 0x40000000u) | (c ? 0x20000000u : 0u) | (v ? 0x10000000u : 0u);
}
M5L_INLINE void m5l_nzcv_sub(uint32_t a, uint32_t b, uint32_t r) { m5l_flags(r, a >= b, ((a ^ b) & (a ^ r)) >> 31); }
M5L_INLINE void m5l_nzcv_add(uint32_t a, uint32_t b, uint32_t r) { m5l_flags(r, (uint32_t)(((uint64_t)a + b) >> 32), (~(a ^ b) & (a ^ r)) >> 31); }
M5L_INLINE void m5l_nzc_logic(uint32_t r, uint32_t c) {
    g_cpu.cpsr = (g_cpu.cpsr & 0x1FFFFFFFu) | (r & 0x80000000u) | (r ? 0u : 0x40000000u) | (c ? 0x20000000u : 0u);
}
#define arm_cond_passes_i(c) m5l_cond(c)
#define cpsr_c() ((g_cpu.cpsr >> 29) & 1u)
#define arm_set_nzcv_sub(a, b, r) m5l_nzcv_sub((a), (b), (r))
#define arm_set_nzcv_add(a, b, r) m5l_nzcv_add((a), (b), (r))
#define arm_set_nzc_logic(r, c) m5l_nzc_logic((r), (c))
#define runtime_mul_cycles(v, s, e) ((uint32_t)(e) + 1u)
#define runtime_live_transfer(a, b, t) do { if (g_runtime_live_transfer_trace) runtime_live_transfer_slow((a), (b), (t)); } while (0)
#endif /* M5_LEAN_DEFINE_HELPERS */
#endif

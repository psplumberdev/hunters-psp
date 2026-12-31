// interp_glue.cpp: run guest code that has no translated body through the
// vendored ARM/THUMB reference interpreter (arm-recomp-core/common), one
// instruction at a time, against the m5 runtime's bus and CPU state.
//
// Same idea as ndsrecomp's tier3.cpp, cut down for m5: the C side
// (main.c, m5_interp_*) owns every decision (call/return hints, SWI, IRQ,
// slice end, hand-back to a translated body). This file only decodes and
// steps. It never models any game routine.
#include <cstdint>
#include "arm_decode.h"
#include "thumb_decode.h"
#include "interpreter.h"

using namespace armv4t;

extern "C" {
uint32_t m5i_r32(uint32_t a);
uint16_t m5i_r16(uint32_t a);
uint8_t  m5i_r8(uint32_t a);
void m5i_w32(uint32_t a, uint32_t v);
void m5i_w16(uint32_t a, uint16_t v);
void m5i_w8(uint32_t a, uint8_t v);
void m5i_cpw(uint32_t cp, uint32_t op1, uint32_t crn, uint32_t crm, uint32_t op2, uint32_t v);
uint32_t m5i_cpr(uint32_t cp, uint32_t op1, uint32_t crn, uint32_t crm, uint32_t op2);
/* State words: R[16], cpsr, sp[6], lr[6], spsr[6], r8_12_user[5], r8_12_fiq[5]. */
void m5i_get(uint32_t *st);
void m5i_put(const uint32_t *st);
void m5i_put_core(const uint32_t *r, uint32_t cpsr); /* R0-R15 and CPSR only */
uint32_t m5i_pc(void);
/* Called after every step with the new state already put. Returns nonzero
   to leave the interpreter. kind: 0 normal, 1 branched, 2 swi, 3 bad. */
int m5i_after(uint32_t pc, unsigned thumb, unsigned kind, unsigned is_call,
              unsigned swi_imm, uint32_t raw);
int m5i_run(void);
void __cxa_pure_virtual(void) { for(;;) {} }
}

namespace {
struct M5Bus final : Bus {
    uint8_t  read8 (uint32_t a) override { return m5i_r8(a); }
    uint16_t read16(uint32_t a) override { return m5i_r16(a); }
    uint32_t read32(uint32_t a) override { return m5i_r32(a); }
    void write8 (uint32_t a, uint8_t v)  override { m5i_w8(a, v); }
    void write16(uint32_t a, uint16_t v) override { m5i_w16(a, v); }
    void write32(uint32_t a, uint32_t v) override { m5i_w32(a, v); }
    void coproc_write(uint32_t cp, uint32_t op1, uint32_t crn, uint32_t crm,
                      uint32_t op2, uint32_t v) override { m5i_cpw(cp, op1, crn, crm, op2, v); }
    uint32_t coproc_read(uint32_t cp, uint32_t op1, uint32_t crn, uint32_t crm,
                         uint32_t op2) override { return m5i_cpr(cp, op1, crn, crm, op2); }
};

void unpack(CPUState &c, const uint32_t *st) {
    for (int i = 0; i < 16; ++i) c.R[i] = st[i];
    uint32_t p = st[16];
    c.cpsr.n = (p >> 31) & 1; c.cpsr.z = (p >> 30) & 1;
    c.cpsr.c = (p >> 29) & 1; c.cpsr.v = (p >> 28) & 1;
    c.cpsr.q = (p >> 27) & 1;
    c.cpsr.i = (p >> 7) & 1;  c.cpsr.f = (p >> 6) & 1;
    c.cpsr.t = (p >> 5) & 1;  c.cpsr.mode = p & 0x1Fu;
    c.thumb = c.cpsr.t;
    for (int i = 0; i < 6; ++i) {
        c.banked_sp[i] = st[17 + i];
        c.banked_lr[i] = st[23 + i];
        c.banked_spsr[i] = st[29 + i];
    }
    for (int i = 0; i < 5; ++i) { c.r8_12_user[i] = st[35 + i]; c.r8_12_fiq[i] = st[40 + i]; }
}
void pack(uint32_t *st, const CPUState &c, uint32_t old_cpsr) {
    for (int i = 0; i < 16; ++i) st[i] = c.R[i];
    /* Keep the CPSR bits the structured form does not hold (bits 8-26). */
    st[16] = (old_cpsr & 0x07FFFF00u) |
             ((uint32_t)c.cpsr.n << 31) | ((uint32_t)c.cpsr.z << 30) |
             ((uint32_t)c.cpsr.c << 29) | ((uint32_t)c.cpsr.v << 28) |
             ((uint32_t)c.cpsr.q << 27) | ((uint32_t)c.cpsr.i << 7) |
             ((uint32_t)c.cpsr.f << 6) | ((uint32_t)c.cpsr.t << 5) | c.cpsr.mode;
    for (int i = 0; i < 6; ++i) {
        st[17 + i] = c.banked_sp[i];
        st[23 + i] = c.banked_lr[i];
        st[29 + i] = c.banked_spsr[i];
    }
    for (int i = 0; i < 5; ++i) { st[35 + i] = c.r8_12_user[i]; st[40 + i] = c.r8_12_fiq[i]; }
}
}  // namespace

/* V48: the interpreter's state stays in `ic` across steps. After a step that
   cannot have touched banked registers or the SPSR (no mode change, no MSR,
   no user-bank/SPSR block transfer, no branch, no SWI), only R0-R15 and the
   CPSR are written back (m5i_put_core); otherwise the whole state, as
   before. m5i_after only rewrites g_cpu.R[15] when it returns 0 (branch
   hand-back), so that is the one word reloaded. Decoded instructions are
   cached by address and checked against the instruction word fetched for
   every step, so rewritten code is decoded again. */
namespace {
struct M5DecodeEntry { uint32_t key, raw; Instr in; };
M5DecodeEntry m5_decode_cache[512];
}
extern "C" int m5i_run(void) {
    M5Bus bus;
    uint32_t st[45];
    CPUState ic;
    m5i_get(st);
    unpack(ic, st);
    uint32_t cpsr_word = st[16];
    for (;;) {
        const uint32_t pc = ic.R[15] & ~1u;
        const bool thumb = ic.cpsr.t;
        const uint32_t raw = thumb ? (uint32_t)bus.read16(pc) : bus.read32(pc & ~3u);
        const uint32_t key = (thumb ? pc : (pc & ~3u)) | (thumb ? 1u : 0u);
        M5DecodeEntry &e = m5_decode_cache[(pc >> 1) & 511u];
        if (e.key != key || e.raw != raw) {
            e.in = thumb ? ThumbDecoder::decode((uint16_t)raw, pc) : ArmDecoder::decode(raw, pc & ~3u);
            e.key = key; e.raw = raw;
        }
        const Instr &in = e.in;
        const uint32_t mode0 = ic.cpsr.mode;
        uint32_t cyc = 1;
        Interpreter::Result r = Interpreter::step(ic, bus, in, &cyc);
        unsigned kind = 0;
        switch (r) {
            case Interpreter::Result::Normal: kind = 0; break;
            case Interpreter::Result::Branched: kind = 1; break;
            case Interpreter::Result::Swi: kind = 2; break;
            default: kind = 3; break;
        }
        const bool full = kind != 0 || ic.cpsr.mode != mode0 || in.op == IrOp::MSR ||
                          ((in.op == IrOp::LDM || in.op == IrOp::STM) && in.block.s_bit);
        if (full) {
            pack(st, ic, cpsr_word);
            m5i_put(st);
            cpsr_word = st[16];
        } else {
            cpsr_word = (cpsr_word & 0x07FFFF00u) |
                ((uint32_t)ic.cpsr.n << 31) | ((uint32_t)ic.cpsr.z << 30) |
                ((uint32_t)ic.cpsr.c << 29) | ((uint32_t)ic.cpsr.v << 28) |
                ((uint32_t)ic.cpsr.q << 27) | ((uint32_t)ic.cpsr.i << 7) |
                ((uint32_t)ic.cpsr.f << 6) | ((uint32_t)ic.cpsr.t << 5) | ic.cpsr.mode;
            m5i_put_core(ic.R, cpsr_word);
        }
        const unsigned is_call = (r == Interpreter::Result::Branched && in.is_call &&
                                  in.op != IrOp::BL_prefix) ? 1u : 0u;
        if (m5i_after(pc, thumb ? 1u : 0u, kind, is_call, in.swi_imm, in.raw)) return (int)kind;
        if (kind == 1) ic.R[15] = m5i_pc();
    }
}
// No C++ runtime is linked: the Bus adapter lives on the stack, so these
// are never called, but the virtual destructor references them.
void operator delete(void *) noexcept {}
void operator delete(void *, unsigned int) noexcept {}

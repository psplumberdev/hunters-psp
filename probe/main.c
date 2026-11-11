#ifndef PROBE_HOST_TEST
#include <pspkernel.h>
#include <pspdebug.h>
#endif
#include <stdio.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>
#define NDS_RUNTIME_ABI_SHIMS 1
#include "runtime_arm.h"

#ifndef PROBE_HOST_TEST
PSP_MODULE_INFO("MPH_ENTRY_AUDIT", 0, 1, 2);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER);
#endif

extern void mph_arm9_ov002_afunc_02120460(void);
extern void mph_arm9_ov002_afunc_021025AC(void);
extern void mph_arm9_ov002_afunc_0210329C(void);
extern void mph_arm9_ov002_afunc_021042EC(void);
extern void mph_arm9_ov002_afunc_02104AA0(void);
extern void mph_arm7_afunc_027E8A8C(void);

ArmCpuState g_cpu;
NdsCpu g_nds_active = NDS_ARM9;
NdsBusFastWin g_busf_main, g_busf_itcm, g_busf_dtcm;
NdsBusFastWin g_busf_wram_lo[2], g_busf_wram_hi[2];
uint32_t g_busf_itcm_limit, g_busf_dtcm_base, g_busf_dtcm_limit;
uint32_t g_last_data_addr[2], g_memt_itcm_limit, g_memt_dtcm_base, g_memt_dtcm_size;
uint8_t g_cp15_dcache_page[1u << 17], g_cp15_icache_page[1u << 17];
uint32_t g_cp15_class_ready, g_cp15_timing_generation, g_arm9_code_pub_gen;
uint32_t g_arm9_code_class_shift, g_arm9_itcm_code_limit;
uint64_t g_insn_count[2];
unsigned long long g_runtime_cycles;
uint32_t g_insn_hook_armed, g_runtime_deep_trace, g_runtime_live_transfer_trace;
uint32_t g_last_code_pc[2];
unsigned long long g_nds_fast_limit;
unsigned char g_nds_unwinding;

static uint8_t scratch[1 << 20];
static uint8_t vram[1 << 17];
static uint32_t vram_writes;
static uint32_t write_trace_addr[16], write_trace_width[16], write_trace_count;
static void trace_write(uint32_t a, uint32_t w) { if (write_trace_count < 16) { write_trace_addr[write_trace_count] = a; write_trace_width[write_trace_count] = w; } ++write_trace_count; }
static uint32_t faults, fault_addr, return_stack[16], return_depth;
static uint32_t native_dispatch_count, rejected_dispatch_count;
static const char *fault_reason;
static FILE *result_log;
#define RETURN_PC 0x020FF000u
#define STORE_PC 0x02104AA0u
#define TEST_ADDR 0x02000100u
#define ARM7_ENTRY 0x027E8A8Cu
#define ARM7_RETURN 0x0200F000u

static void report(const char *fmt, ...) {
    char line[256];
    va_list args;
    va_start(args, fmt);
    vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
#ifdef PROBE_HOST_TEST
    fputs(line, stdout);
#else
    pspDebugScreenPrintf("%s", line);
#endif
    if (result_log) { fputs(line, result_log); fflush(result_log); }
}

static void fault(const char *reason, uint32_t addr) {
    if (!faults) { fault_reason = reason; fault_addr = addr; }
    ++faults;
    g_nds_unwinding = 1;
}

/* Deliberately small test windows, NOT a full DS memory/VRAM model.
   Reject unknown and crossing accesses; never alias them into scratch. */
static uint8_t *mem_ptr(uint32_t a, uint32_t width) {
    if (a >= 0x02000000u && a - 0x02000000u <= sizeof(scratch) - width)
        return scratch + (a - 0x02000000u);
    if (a >= 0x06000000u && a - 0x06000000u <= sizeof(vram) - width)
        return vram + (a - 0x06000000u);
    fault("UNMAPPED_MEMORY", a);
    return NULL;
}
static uint32_t read_value(uint32_t a, uint32_t width) {
    uint8_t *p = mem_ptr(a, width);
    uint32_t v = 0, i;
    if (p) for (i = 0; i < width; ++i) v |= (uint32_t)p[i] << (i * 8);
    return v;
}
static void write_value(uint32_t a, uint32_t width, uint32_t value) {
    uint8_t *p = mem_ptr(a, width);
    uint32_t i;
    if (!p) return;
    trace_write(a, width);
    if (a >= 0x06000000u && a < 0x06020000u) ++vram_writes;
    for (i = 0; i < width; ++i) p[i] = (uint8_t)(value >> (i * 8));
}
uint8_t bus_read_u8_slow(uint32_t a) { return (uint8_t)read_value(a,1); }
uint16_t bus_read_u16_slow(uint32_t a) { return (uint16_t)read_value(a,2); }
uint32_t bus_read_u32_slow(uint32_t a) { return read_value(a,4); }
void bus_write_u32_slow(uint32_t a, uint32_t v) { write_value(a,4,v); }
void bus_write_u16_slow(uint32_t a, uint16_t v) { write_value(a,2,v); }
void bus_write_u8_slow(uint32_t a, uint8_t v) { write_value(a,1,v); }
uint32_t runtime_mem_cycles_slow(uint32_t a, uint32_t w, uint32_t s) { (void)a; (void)w; (void)s; return 1; }
uint32_t runtime_mem_cycles(uint32_t a, uint32_t w, uint32_t s) { return runtime_mem_cycles_slow(a,w,s); }
uint32_t runtime_mul_cycles(uint32_t v, uint32_t signed_variant, uint32_t extra) { (void)v; (void)signed_variant; return extra + 1; }
uint32_t runtime_code_cycles(uint32_t pc) { (void)pc; return 1; }
uint32_t arm9_refill_cycles(uint32_t pc) { (void)pc; return 1; }
uint32_t arm7_refill_cycles(uint32_t pc) { (void)pc; return 3; }
uint32_t arm7_cycle_combine(uint32_t flat, uint32_t data, uint32_t load, uint32_t internal) {
    (void)data; (void)load; (void)internal; return flat;
}
void arm_set_nzc_logic(uint32_t r, uint32_t c) { g_cpu.cpsr = (g_cpu.cpsr & ~(CPSR_N_BIT|CPSR_Z_BIT|CPSR_C_BIT)) | (r & 0x80000000u) | (r ? 0 : CPSR_Z_BIT) | (c ? CPSR_C_BIT : 0); }
void arm_set_nzcv_sub(uint32_t a, uint32_t b, uint32_t r) { uint32_t c = a >= b, v = ((a ^ b) & (a ^ r) & 0x80000000u) != 0; g_cpu.cpsr = (g_cpu.cpsr & ~(CPSR_N_BIT|CPSR_Z_BIT|CPSR_C_BIT|CPSR_V_BIT)) | (r & 0x80000000u) | (r ? 0 : CPSR_Z_BIT) | (c ? CPSR_C_BIT : 0) | (v ? CPSR_V_BIT : 0); }
void arm_set_nzcv_add(uint32_t a, uint32_t b, uint32_t r) { uint32_t c = r < a, v = (~(a ^ b) & (a ^ r) & 0x80000000u) != 0; g_cpu.cpsr = (g_cpu.cpsr & ~(CPSR_N_BIT|CPSR_Z_BIT|CPSR_C_BIT|CPSR_V_BIT)) | (r & 0x80000000u) | (r ? 0 : CPSR_Z_BIT) | (c ? CPSR_C_BIT : 0) | (v ? CPSR_V_BIT : 0); }
bool runtime_slice_yield(void) { return runtime_should_yield_slow(); }
void runtime_dispatch(uint32_t pc) { fault("UNSUPPORTED_DISPATCH", pc); }
void runtime_dispatch_with_exchange(uint32_t pc) { fault("UNSUPPORTED_EXCHANGE", pc); }
void runtime_link_branch(NdsLinkSlot *s) { fault("UNSUPPORTED_BRANCH", s->target_pc); }
int runtime_call_should_return(uint32_t pc) {
    uint32_t key = (pc & ~1u) | ((g_cpu.cpsr & CPSR_T_BIT) ? 1u : 0u);
    if (return_depth && return_stack[return_depth - 1] == key) {
        --return_depth;
        return 1;
    }
    return 0;
}
void runtime_exception_return(uint32_t pc) { fault("UNSUPPORTED_EXCEPTION", pc); }
void runtime_dispatch_bad_entry(uint32_t pc) { fault("BAD_ENTRY", pc); }
void runtime_insn_slow(void) {}
void runtime_link_call(NdsLinkSlot *s) { fault("UNSUPPORTED_CALL", s->target_pc); }
void runtime_link_fallthrough(NdsLinkSlot *s) { fault("UNSUPPORTED_FALLTHROUGH", s->target_pc); }
int runtime_inline_leaf_admit(const NdsLinkSlot *s, void (*expected)(void)) {
    (void)s; (void)expected; return 0;
}
void runtime_live_transfer_slow(uint32_t a,uint32_t b,uint32_t c){(void)a;(void)b;(void)c;}
void runtime_note_code_write(void) {}
void runtime_note_live_write(uint32_t a,uint32_t b,uint32_t c,uint32_t d){(void)a;(void)b;(void)c;(void)d;}
void runtime_msr_cpsr(uint32_t v,uint32_t m){(void)v;(void)m;fault("UNSUPPORTED_MSR",g_cpu.R[15]);}
void runtime_write_user_reg(uint32_t r,uint32_t v){(void)r;(void)v;fault("UNSUPPORTED_BANKED_REG",g_cpu.R[15]);}
void runtime_call_push_return(uint32_t p){
    if(return_depth==16){fault("RETURN_STACK_FULL",p);return;}
    return_stack[return_depth++]=(p&~1u)|((g_cpu.cpsr&CPSR_T_BIT)?1u:0u);
}
void runtime_call_cancel_return(uint32_t p){
    if(return_depth && (return_stack[return_depth-1]&~1u)==(p&~1u)) --return_depth;
}
void runtime_tick_slow(uint32_t c){g_runtime_cycles+=c;}
bool runtime_should_yield_slow(void){
    if(g_insn_count[NDS_ARM9]>=128 && !faults) fault("INSTRUCTION_LIMIT",g_cpu.R[15]);
    return faults != 0;
}
void runtime_trace_event_slow(uint32_t a,uint32_t b,uint32_t c,uint32_t d,uint32_t e){(void)a;(void)b;(void)c;(void)d;(void)e;}
void runtime_coproc_cdp(uint32_t a,uint32_t b,uint32_t c,uint32_t d,uint32_t e){(void)a;(void)b;(void)c;(void)d;(void)e;fault("UNSUPPORTED_COPROC",g_cpu.R[15]);}

static void reset_case(void) {
    memset(&g_cpu, 0, sizeof(g_cpu));
    memset(scratch, 0, sizeof(scratch));
    memset(vram, 0, sizeof(vram));
    memset(g_insn_count, 0, sizeof(g_insn_count));
    g_cpu.cpsr = 0x1Fu;
    g_nds_active = NDS_ARM9;
    g_nds_unwinding = 0;
    g_runtime_cycles = g_nds_fast_limit = 0;
    faults = fault_addr = return_depth = 0;
    fault_reason = "NONE";
    write_trace_count = vram_writes = 0;
    native_dispatch_count = rejected_dispatch_count = 0;
}

/* M1 uses a provenance-aware PC table. This is a real generated Hunters
   entry, rather than an address-free function-pointer call. */
static void dispatch_real_arm9(uint32_t pc) {
    if (pc == STORE_PC) {
        ++native_dispatch_count;
        g_cpu.R[15] = pc;
        mph_arm9_ov002_afunc_02104AA0();
        return;
    }
    ++rejected_dispatch_count;
    runtime_dispatch_bad_entry(pc);
}

static void dispatch_real_arm7(uint32_t pc) {
    if (pc == ARM7_ENTRY) {
        ++native_dispatch_count;
        g_cpu.R[15] = pc;
        mph_arm7_afunc_027E8A8C();
        return;
    }
    ++rejected_dispatch_count;
    runtime_dispatch_bad_entry(pc);
}

static int execution_ok(uint16_t expected) {
    return !faults && !g_nds_unwinding &&
        g_insn_count[NDS_ARM9] == 4 && write_trace_count == 1 &&
        write_trace_addr[0] == TEST_ADDR && write_trace_width[0] == 2 &&
        g_cpu.R[15] == RETURN_PC && return_depth == 0 &&
        read_value(TEST_ADDR, 2) == expected;
}

int main(void) {
    void (*old_entries[])(void) = {
        mph_arm9_ov002_afunc_02120460, mph_arm9_ov002_afunc_021025AC,
        mph_arm9_ov002_afunc_0210329C, mph_arm9_ov002_afunc_021042EC
    };
    unsigned i;
    int ok = 1, good;
    NdsLinkSlot unknown = {0, 0, 0x02001234u, 0};
#ifndef PROBE_HOST_TEST
    pspDebugScreenInit();
    result_log = fopen("mph_execution.log", "w");
#endif
    report("MPH ENTRY AUDIT v1\n");
    report("Controlled execution test; no game graphics.\n");
    for (i = 0; i < 4; ++i) {
        reset_case();
        scratch[0x043E4] = 1; /* Reproduce the previous seeded tester. */
        old_entries[i]();
        good = faults == 1 && strcmp(fault_reason,"BAD_ENTRY") == 0 &&
            g_insn_count[NDS_ARM9] == 0 && write_trace_count == 0 &&
            !execution_ok(42);
        ok &= good;
        report("OLD_%c PC=0 INSN=%u WRITES=%u %s\n", 'A'+i,
            (unsigned)g_insn_count[NDS_ARM9], write_trace_count,
            good ? "REJECTED" : "AUDIT_FAIL");
    }

    /* Known four-instruction generated block: ldrsh/add/strh/bx lr.
       The pointer and return target are test inputs, not game startup state. */
    reset_case();
    scratch[TEST_ADDR - 0x02000000u] = 41;
    g_cpu.R[0] = TEST_ADDR;
    g_cpu.R[13] = 0x020FE000u;
    g_cpu.R[14] = RETURN_PC;
    g_cpu.R[15] = STORE_PC;
    runtime_call_push_return(RETURN_PC);
    dispatch_real_arm9(STORE_PC);
    good = execution_ok(42) && native_dispatch_count == 1 &&
        rejected_dispatch_count == 0;
    ok &= good;
    report("ENTRY=%08X INSN=%u WRITES=%u\n", STORE_PC,
        (unsigned)g_insn_count[NDS_ARM9], write_trace_count);
    report("RAM 41 -> %u DISPATCH_NATIVE=%u REJECTED_ENTRY=%u FAULTS=%u %s\n",
        read_value(TEST_ADDR,2), native_dispatch_count, rejected_dispatch_count, faults,
        good ? "EXECUTION_PASS" : "EXECUTION_FAIL");
    report("REAL_HUNTERS_GENERATED_CODE %s\n", good ? "PASS" : "FAIL");
    if (!good) report("FIRST_FAULT=%s ADDR=%08X PC=%08X\n", fault_reason,fault_addr,g_cpu.R[15]);
    if (execution_ok(43)) ok = 0; /* A wrong result must never pass. */

    /* M2: authentic ARM7 leaf block (ldm/bx lr), with a controlled stack. */
    reset_case();
    g_nds_active = NDS_ARM7;
    g_cpu.R[13] = 0x02001000u;
    g_cpu.R[14] = ARM7_RETURN;
    write_value(g_cpu.R[13], 4, 0x12345678u);
    write_value(g_cpu.R[13] + 4, 4, ARM7_RETURN);
    runtime_call_push_return(ARM7_RETURN);
    dispatch_real_arm7(ARM7_ENTRY);
    good = !faults && !g_nds_unwinding && native_dispatch_count == 1 &&
        rejected_dispatch_count == 0 && g_insn_count[NDS_ARM7] == 2 &&
        g_cpu.R[4] == 0x12345678u && g_cpu.R[15] == ARM7_RETURN &&
        return_depth == 0;
    ok &= good;
    report("ARM7_ENTRY=%08X INSN=%u DISPATCH_NATIVE=%u REJECTED_ENTRY=%u FAULTS=%u %s\n",
        ARM7_ENTRY, (unsigned)g_insn_count[NDS_ARM7], native_dispatch_count,
        rejected_dispatch_count, faults, good ? "EXECUTION_PASS" : "EXECUTION_FAIL");
    report("REAL_HUNTERS_ARM7_CODE %s\n", good ? "PASS" : "FAIL");
    if (!good) report("ARM7_FIRST_FAULT=%s ADDR=%08X PC=%08X\n", fault_reason, fault_addr, g_cpu.R[15]);

    reset_case();
    runtime_link_branch(&unknown);
    good = faults == 1 && g_nds_unwinding && !execution_ok(42);
    ok &= good;
    report("MISSING_LINK_GUARD %s\n", good ? "OK" : "FAIL");
    reset_case();
    bus_write_u32_slow(0x0601FFFFu, 0xFFFFFFFFu);
    good = faults == 1 && write_trace_count == 0 && vram_writes == 0;
    ok &= good;
    report("MEMORY_BOUNDS_GUARD %s\n", good ? "OK" : "FAIL");
    report("AUDIT_RESULT %s\n", ok ? "PASS" : "FAIL");
    report("VRAM/game startup remain unproven.\n");
#ifndef PROBE_HOST_TEST
    report("LOG %s\n", result_log ? "mph_execution.log" : "WRITE_FAILED");
    if (result_log) { fclose(result_log); result_log = NULL; }
    sceKernelSleepThread();
#endif
    return ok ? 0 : 1;
}

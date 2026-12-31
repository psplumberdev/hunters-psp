#define PROBE_HOST_TEST
#define M5_PERF
#define M5_ENABLE_DIRECT_LINK
#define M5_STARTUP_BANKS_INCLUDE "test_startup_links.inc"
static void test_link_arm9(void),test_link_arm7(void),test_link_thumb(void);
#define main startup_main
#include "main.c"
#undef main
#include <assert.h>
static unsigned called;
static int h;
#define FAST(s) runtime_link_startup_fast((s),&h)
static void test_link_arm9(void) { called=9; }
static void test_link_arm7(void) { called=7; }
static void test_link_thumb(void) { called=16; }
int main(void) {
    NdsLinkSlot slot={0,0,0x02000000u,0};
    reset_test();
    assert(FAST(&slot) && called==9);
    assert(slot.fn==test_link_arm9 && slot.guard);
    called=0; assert(FAST(&slot) && called==9); /* hit */
    assert(startup_trace_used[0]);
    CurCPU=1; assert(FAST(&slot) && called==7); /* same PC, other CPU */
    CurCPU=0; slot.target_pc=0x22000000u;
    assert(!FAST(&slot) && !slot.fn); /* old packed-key collision */
    assert(slot.guard==&m5_link_miss[0] && h==1); /* negative entry, nothing ran */
    h=0; assert(!FAST(&slot) && h==1 && slot.guard==&m5_link_miss[0]); /* cached miss */
    CurCPU=1; slot.target_pc=0x02000000u; slot.key=0;
    assert(FAST(&slot) && called==7); CurCPU=0;
    slot.target_pc=0x22000000u; FAST(&slot);
    CurCPU=1; assert(!FAST(&slot) && slot.guard==&m5_link_miss[1]); CurCPU=0; /* miss is per CPU */
    slot.target_pc=0x02000004u; assert(FAST(&slot));
    assert(g_cpu.R[15]==0x02000004u); /* interior entry */
    slot.target_pc=0x02000002u; assert(!FAST(&slot));
    slot.target_pc=0x02000010u; assert(!FAST(&slot)); /* exclusive end */
    slot.target_pc=0x02000000u; g_cpu.cpsr|=CPSR_T_BIT;
    assert(!FAST(&slot)); /* ISA mismatch */
    slot.target_pc=0x02000023u;
    assert(FAST(&slot) && called==16 && g_cpu.R[15]==0x02000022u);
    g_cpu.cpsr&=~CPSR_T_BIT; assert(!FAST(&slot));
    slot.target_pc=0x02102220u; assert(!FAST(&slot)); /* overlay stays guarded */
    slot.target_pc=0x01ff8000u; assert(!FAST(&slot)); /* ITCM stays guarded */
    slot.target_pc=0x02000000u; assert(FAST(&slot));
    reset_test(); assert(FAST(&slot) && called==9); /* immutable across reset */
    puts("STARTUP_LINKS PASS: hit, CPU/ISA keys, high-address alias, alignment, interior/end, guarded-bank miss, negative cache per CPU, reset, host tracing");
    return 0;
}

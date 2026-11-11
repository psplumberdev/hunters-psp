/* Original synthetic scheduler/IPC test. Not Hunters boot or melonDS port. */
#ifndef PROBE_HOST_TEST
#include <pspkernel.h>
#include <pspdebug.h>
PSP_MODULE_INFO("MPH_DUAL_TEST", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER);
#endif
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#define NDS_RUNTIME_ABI_SHIMS 1
#include "runtime_arm.h"

extern void dual_arm9_afunc_02001000(void);
extern void dual_arm7_afunc_03801000(void);
ArmCpuState g_cpu;
NdsCpu g_nds_active;
NdsBusFastWin g_busf_main, g_busf_itcm, g_busf_dtcm;
NdsBusFastWin g_busf_wram_lo[2], g_busf_wram_hi[2];
uint32_t g_busf_itcm_limit, g_busf_dtcm_base, g_busf_dtcm_limit;
uint32_t g_last_data_addr[2], g_memt_itcm_limit, g_memt_dtcm_base, g_memt_dtcm_size;
uint8_t g_cp15_dcache_page[1u<<17], g_cp15_icache_page[1u<<17];
uint32_t g_cp15_class_ready, g_cp15_timing_generation, g_arm9_code_pub_gen;
uint32_t g_arm9_code_class_shift, g_arm9_itcm_code_limit;
uint64_t g_insn_count[2];
unsigned long long g_runtime_cycles, g_nds_fast_limit;
unsigned char g_nds_unwinding;
uint32_t g_insn_hook_armed, g_runtime_deep_trace, g_runtime_live_transfer_trace;
uint32_t g_last_code_pc[2];

/* Clock units follow the DS-mode relationship used by melonDS RunFrame.
   Individual instruction/memory costs below are diagnostic approximations. */
static unsigned long long ARM9Timestamp, ARM9Target, ARM7Timestamp, ARM7Target;
static unsigned long long SysTimestamp, FrameTarget = 128;
static unsigned CurCPU, ARM9ClockShift = 1;
static ArmCpuState cpus[2];
static unsigned done[2], slices[2], yields[2], writes[2], sends[2], receives[2];
static uint32_t ram[64], IF[2], IE[2], IME[2];
static unsigned event_count;
static unsigned long long event_delivered;
static unsigned faults;
static uint32_t fault_pc;
static const char *fault_reason = "NONE";
static FILE *log_file;
#define ENTRY9 0x02001000u
#define ENTRY7 0x03801000u
#define RETURN9 0x0200F000u
#define RETURN7 0x0380F000u
#define RAM_BASE 0x02000100u
#define FIFO_SEND 0x04000188u
#define FIFO_RECV 0x04100000u
#define FIFO_CNT  0x04000184u
#define RECV_IRQ (1u << 18)

/* Two directional 16-word queues; only the fixture-used FIFO subset. */
typedef struct { uint32_t words[16], last; unsigned head, count, error; } Queue;
static Queue queues[2]; /* indexed by sending CPU */

static void report(const char *fmt, ...) {
    char line[240]; va_list ap;
    va_start(ap,fmt); vsnprintf(line,sizeof(line),fmt,ap); va_end(ap);
#ifdef PROBE_HOST_TEST
    fputs(line,stdout);
#else
    pspDebugScreenPrintf("%s",line);
#endif
    if(log_file) { fputs(line,log_file); fflush(log_file); }
}
static void fault(const char *why, uint32_t pc) {
    if(!faults) { fault_reason=why; fault_pc=pc; }
    ++faults; g_nds_unwinding=1;
}
static int send_word(unsigned cpu, uint32_t value) {
    Queue *q=&queues[cpu];
    if(q->count==16) { q->error=1; return 0; }
    if(!q->count) IF[cpu^1] |= RECV_IRQ;
    q->words[(q->head+q->count)&15]=value;
    ++q->count; ++sends[cpu]; return 1;
}
static uint32_t recv_word(unsigned cpu) {
    Queue *q=&queues[cpu^1];
    if(!q->count) { q->error=1; return q->last; }
    q->last=q->words[q->head]; q->head=(q->head+1)&15;
    --q->count; ++receives[cpu]; return q->last;
}
static uint32_t fifo_status(unsigned cpu) {
    Queue *tx=&queues[cpu], *rx=&queues[cpu^1];
    return 0x8400u | (!tx->count?1u:0u) | (tx->count==16?2u:0u) |
        (!rx->count?0x100u:0u) | (rx->count==16?0x200u:0u);
}
uint32_t bus_read_u32_slow(uint32_t a) {
    if(a==FIFO_CNT) return fifo_status(CurCPU);
    if(a==FIFO_RECV) return recv_word(CurCPU);
    if(a>=RAM_BASE && a-RAM_BASE<=sizeof(ram)-4 && !(a&3)) return ram[(a-RAM_BASE)/4];
    fault("BAD_READ",a); return 0;
}
void bus_write_u32_slow(uint32_t a,uint32_t v) {
    if(a==FIFO_SEND) { if(!send_word(CurCPU,v)) fault("FIFO_FULL",a); return; }
    if(a>=RAM_BASE && a-RAM_BASE<=sizeof(ram)-4 && !(a&3)) {
        ram[(a-RAM_BASE)/4]=v; ++writes[CurCPU]; return;
    }
    fault("BAD_WRITE",a);
}
uint32_t runtime_mem_cycles_slow(uint32_t a,uint32_t w,uint32_t s) {(void)a;(void)w;(void)s;return 1;}
uint32_t runtime_code_cycles(uint32_t pc) {(void)pc;return 1;}
uint32_t arm9_refill_cycles(uint32_t pc) {(void)pc;return 1;}
uint32_t arm7_refill_cycles(uint32_t pc) {(void)pc;return 3;}
uint32_t arm7_cycle_combine(uint32_t flat,uint32_t data,uint32_t load,uint32_t internal) {
    (void)data;(void)load;(void)internal;return flat;
}
void runtime_tick_slow(uint32_t c) { g_runtime_cycles+=c; }
bool runtime_should_yield_slow(void) {
    unsigned long long target=CurCPU?ARM7Target:ARM9Target;
    if(faults) return true;
    if(g_insn_count[CurCPU]>=4096) { fault("INSN_LIMIT",g_cpu.R[15]); return true; }
    if(g_runtime_cycles>=target) { g_nds_unwinding=1; return true; }
    return false;
}
bool runtime_slice_yield(void) { return runtime_should_yield_slow(); }
void runtime_insn_slow(void) {}
void arm_set_nzc_logic(uint32_t r,uint32_t c) {
    g_cpu.cpsr=(g_cpu.cpsr&~(CPSR_N_BIT|CPSR_Z_BIT|CPSR_C_BIT)) |
        (r&0x80000000u) | (r?0:CPSR_Z_BIT) | (c?CPSR_C_BIT:0);
}
int runtime_call_should_return(uint32_t pc) {
    if(pc==(CurCPU?RETURN7:RETURN9) && !(g_cpu.cpsr&CPSR_T_BIT)) { done[CurCPU]=1; return 1; }
    return 0;
}
void runtime_dispatch_bad_entry(uint32_t pc) { fault("BAD_ENTRY",pc); }
void runtime_dispatch_with_exchange(uint32_t pc) { fault("UNSUPPORTED_EXCHANGE",pc); }
void runtime_link_branch(NdsLinkSlot *s) { fault("UNSUPPORTED_BRANCH",s->target_pc); }
void runtime_link_fallthrough(NdsLinkSlot *s) { fault("UNSUPPORTED_FALLTHROUGH",s->target_pc); }
void runtime_live_transfer_slow(uint32_t a,uint32_t b,uint32_t c) {(void)a;(void)b;(void)c;}
void runtime_trace_event_slow(uint32_t a,uint32_t b,uint32_t c,uint32_t d,uint32_t e) {(void)a;(void)b;(void)c;(void)d;(void)e;}
void runtime_note_code_write(void) {}
void runtime_note_live_write(uint32_t a,uint32_t b,uint32_t c,uint32_t d) {(void)a;(void)b;(void)c;(void)d;}

static void run_cpu(unsigned cpu) {
    unsigned long long *stamp=cpu?&ARM7Timestamp:&ARM9Timestamp;
    unsigned long long target=cpu?ARM7Target:ARM9Target;
    unsigned long long old=*stamp;
    CurCPU=cpu; g_nds_active=(NdsCpu)cpu;
    if(done[cpu]) { if(*stamp<target) *stamp=target; return; }
    if(*stamp>=target) return;
    g_cpu=cpus[cpu]; g_runtime_cycles=*stamp;
    g_nds_unwinding=0; g_nds_fast_limit=0;
    ++slices[cpu];
    if(cpu) dual_arm7_afunc_03801000(); else dual_arm9_afunc_02001000();
    cpus[cpu]=g_cpu; *stamp=g_runtime_cycles;
    if(g_nds_unwinding && !faults) ++yields[cpu];
    if(!faults && *stamp<=old) fault("NO_PROGRESS",g_cpu.R[15]);
    /* A completed fixture is idle for the rest of its time slice. */
    if(done[cpu] && *stamp<target) *stamp=target;
}

/* One synthetic 128-tick test window, NOT a DS video frame. */
static void run_window(int skip_arm7) {
    unsigned guard=0;
    while(SysTimestamp<FrameTarget && !faults && ++guard<128) {
        unsigned long long target=SysTimestamp+8;
        if(!event_count && target>3) target=3;
        if(target>FrameTarget) target=FrameTarget;
        ARM9Target=target<<ARM9ClockShift;
        run_cpu(0);
        target=ARM9Timestamp>>ARM9ClockShift;
        ARM7Target=target;
        if(skip_arm7) ARM7Timestamp=target; else run_cpu(1);
        if(faults) break;
        if(target<=SysTimestamp || ARM7Timestamp<target) {fault("CLOCK_PROGRESS",0);break;}
        SysTimestamp=target;
        if(!event_count && SysTimestamp>=3) {
            if((ARM9Timestamp>>1)<3 || ARM7Timestamp<3) {fault("EARLY_EVENT",0);break;}
            ++event_count; event_delivered=SysTimestamp;
        }
    }
    if(guard>=128) fault("SCHEDULER_LIMIT",0);
}

static int fifo_guards(void) {
    unsigned i; int ok=1;
    memset(queues,0,sizeof(queues));
    for(i=0;i<16;++i) ok &= send_word(0,100+i);
    ok &= !send_word(0,999) && queues[0].count==16 && queues[0].error;
    for(i=0;i<16;++i) ok &= recv_word(1)==100+i;
    ok &= recv_word(1)==115 && queues[0].error && !queues[0].count;
    /* Wrap the circular buffer and check order in the reverse direction. */
    for(i=0;i<32;++i) { ok &= send_word(1,i); ok &= recv_word(0)==i; }
    return ok;
}
static void reset_test(void) {
    unsigned i;
    memset(cpus,0,sizeof(cpus)); memset(queues,0,sizeof(queues)); memset(ram,0,sizeof(ram));
    memset(done,0,sizeof(done)); memset(slices,0,sizeof(slices)); memset(yields,0,sizeof(yields));
    memset(writes,0,sizeof(writes)); memset(sends,0,sizeof(sends)); memset(receives,0,sizeof(receives));
    memset(IF,0,sizeof(IF)); memset(g_insn_count,0,sizeof(g_insn_count));
    ARM9Timestamp=ARM9Target=ARM7Timestamp=ARM7Target=SysTimestamp=0;
    event_count=0; event_delivered=0; faults=0; fault_reason="NONE"; fault_pc=0;
    ram[0]=41;
    for(i=0;i<2;++i) {
        cpus[i].cpsr=0xDF; /* IRQ masked: this test checks flags, not handlers. */
        cpus[i].R[0]=RAM_BASE; cpus[i].R[1]=FIFO_SEND; cpus[i].R[4]=FIFO_RECV;
        cpus[i].R[6]=FIFO_CNT; cpus[i].R[7]=256; cpus[i].R[8]=0xCAFE0000u+i;
        cpus[i].R[13]=i?0x0380FD80u:0x03002F7Cu;
        cpus[i].R[14]=i?RETURN7:RETURN9; cpus[i].R[15]=i?ENTRY7:ENTRY9;
        IE[i]=RECV_IRQ; IME[i]=1;
    }
}

int main(int argc,char **argv) {
    int skip=0, badpc=0, badclock=0, ok, fifo_ok, clocks_ok, state_ok, ipc_ok, exec_ok, event_ok;
#ifdef PROBE_HOST_TEST
    if(argc>1) {
        skip=!strcmp(argv[1],"--skip-arm7"); badpc=!strcmp(argv[1],"--bad-pc");
        badclock=!strcmp(argv[1],"--bad-clock");
    }
#else
    (void)argc;(void)argv;
    pspDebugScreenInit(); log_file=fopen("mph_dual.log","w");
#endif
    report("MPH DUAL CPU TEST v1\nSynthetic ARM programs; no game boot.\n");
    fifo_ok=fifo_guards(); reset_test();
    if(badpc) cpus[0].R[15]=0;
    if(badclock) ARM9ClockShift=0;
    run_window(skip);
    exec_ok=done[0] && done[1] && g_insn_count[0]>=10 && g_insn_count[1]>=8 && !faults;
    state_ok=cpus[0].R[8]==0xCAFE0000u && cpus[1].R[8]==0xCAFE0001u &&
        cpus[0].R[13]==0x03002F7Cu && cpus[1].R[13]==0x0380FD80u &&
        cpus[0].R[15]==RETURN9 && cpus[1].R[15]==RETURN7;
    ipc_ok=ram[0]==42 && ram[1]==43 && ram[2]==43 && sends[0]==1 && sends[1]==1 &&
        receives[0]==1 && receives[1]==1 && writes[0]==2 && writes[1]==1 &&
        !queues[0].count && !queues[1].count && !queues[0].error && !queues[1].error &&
        (IF[0]&IE[0]&RECV_IRQ) && (IF[1]&IE[1]&RECV_IRQ) && IME[0] && IME[1];
    clocks_ok=SysTimestamp==FrameTarget && ARM9Timestamp==256 && ARM7Timestamp==128 &&
        ARM9Target==256 && ARM7Target==128 && yields[0]>0 && yields[1]>0;
    event_ok=event_count==1 && event_delivered>=3 && event_delivered<=35;
    ok=exec_ok && state_ok && ipc_ok && clocks_ok && event_ok && fifo_ok;
    report("ARM9 INSN=%u WRITES=%u SLICES=%u\n",(unsigned)g_insn_count[0],writes[0],slices[0]);
    report("ARM7 INSN=%u WRITES=%u SLICES=%u\n",(unsigned)g_insn_count[1],writes[1],slices[1]);
    report("ARM9Timestamp=%u ARM9Target=%u\n",(unsigned)ARM9Timestamp,(unsigned)ARM9Target);
    report("ARM7Timestamp=%u ARM7Target=%u\n",(unsigned)ARM7Timestamp,(unsigned)ARM7Target);
    report("SysTimestamp=%u FrameTarget=%u\n",(unsigned)SysTimestamp,(unsigned)FrameTarget);
    report("EXECUTION %s  CPU_STATE %s\n",exec_ok?"PASS":"FAIL",state_ok?"PASS":"FAIL");
    report("IPC_ROUNDTRIP %s  41 -> %u -> %u\n",ipc_ok?"PASS":"FAIL",ram[0],ram[1]);
    report("CLOCKS %s  EVENT %s  FIFO_GUARDS %s\n",clocks_ok?"PASS":"FAIL",event_ok?"PASS":"FAIL",fifo_ok?"PASS":"FAIL");
    report("FAULTS=%u FIRST=%s @%08X\n",faults,fault_reason,fault_pc);
    report("DUAL_RESULT %s\n",ok?"PASS":"FAIL");
    report("Approximate timings; IRQ handlers untested.\n");
#ifndef PROBE_HOST_TEST
    report("LOG %s\n",log_file?"mph_dual.log":"WRITE_FAILED");
    if(log_file) fclose(log_file);
    sceKernelSleepThread();
#endif
    return ok?0:1;
}

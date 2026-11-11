#ifndef PROBE_HOST_TEST
#define PROBE_HOST_TEST
#endif
#define main startup_main
#include "main.c"
#undef main
#include <assert.h>
#include "test_irq_fixture.h"
int main(void) {
    unsigned cpu;
    for(cpu=0;cpu<2;cpu++) {
        reset_test(); CurCPU=cpu; g_nds_active=(NdsCpu)cpu;
        IE[cpu]=IF[cpu]=0x40000;
        g_nds_fast_limit=999;
        bus_write_u32_slow(0x04000208u,0xffffffffu);
        assert(IME[cpu]==1 && irq_pending[cpu]==0x40000 && !g_nds_fast_limit);
        assert(IME[cpu^1]==0);
        assert(bus_read_u32_slow(0x04000208u)==1);
        bus_write_u16_slow(0x04000208u,2);
        assert(!IME[cpu] && !irq_pending[cpu]);
        bus_write_u8_slow(0x04000208u,1);
        assert(IME[cpu]==1 && irq_pending[cpu]==0x40000);
        bus_write_u32_slow(0x04000208u,0x04000000u);
        assert(!IME[cpu] && !irq_pending[cpu] && !faults);
        bus_write_u32_slow(0x00400208u,0);
        assert(faults==1 && fault_pc==0x00400208u);
        reset_test(); CurCPU=cpu; g_nds_active=(NdsCpu)cpu;
        g_cpu=cpus[cpu]; g_runtime_cycles=0; g_nds_unwinding=0;
        ARM9Target=ARM7Target=100;
        if(cpu) mph_arm7_entry(); else mph_arm9_entry();
        assert(ime_writes[cpu]==1 && IME[cpu]==0);
        assert(g_insn_count[cpu]>=3 && !rejected_entries);
        printf("ARM%u startup crossed IME; next %s @%08X\n",cpu?7:9,fault_reason,fault_pc);
    }
    puts("IME_REGRESSION PASS: mask, widths, CPU isolation, pending IRQ, bad address, real entries");
    reset_test(); CurCPU=0; g_nds_active=NDS_ARM9; g_cpu=cpus[0];
    assert(runtime_coproc_read(15,0,1,0,0)==0x12078 && !faults);
    runtime_coproc_write(15,0,9,1,0,0x0300000A);
    assert(faults==0);
    assert(runtime_coproc_read(15,0,9,1,0)==0x03000001u);
    bus_write_u32_slow(0x03000040u,0x12345678u);
    runtime_coproc_write(15,0,9,1,0,0x027E000Au);
    assert(runtime_coproc_read(15,0,9,1,0)==0x027E0001u);
    assert(bus_read_u32_slow(0x027E0040u)==0x12345678u);
    bus_write_u8_slow(0x027E0040u,0xAA);
    bus_write_u16_slow(0x027E0042u,0xBEEF);
    assert(bus_read_u32_slow(0x027E0040u)==0xBEEF56AAu);
    CurCPU=1; g_nds_active=NDS_ARM7;
    assert(bus_read_u32_slow(0x027E0040u)==0); /* ARM7 sees main RAM */
    CurCPU=0; g_nds_active=NDS_ARM9;
    runtime_coproc_write(15,0,9,1,0,0x0300000Au);
    assert(bus_read_u32_slow(0x027E0040u)==0); /* old window is unmapped */
    assert(bus_read_u32_slow(0x03000040u)==0xBEEF56AAu && !faults);
    reset_test(); CurCPU=1; g_nds_active=NDS_ARM7; g_cpu=cpus[1];
    runtime_coproc_read(15,0,1,0,0);
    assert(faults==1 && !strcmp(fault_reason,"UNSUPPORTED_COPROC_READ"));
    reset_test(); CurCPU=0; g_nds_active=NDS_ARM9; g_cpu=cpus[0];
    runtime_call_push_return(0x0200480C);
    g_cpu.cpsr |= CPSR_T_BIT;
    assert(!runtime_call_should_return(0x0200480C));
    g_cpu.cpsr &= ~CPSR_T_BIT;
    assert(runtime_call_should_return(0x0200480C) && !return_depth);
    runtime_call_push_return(0x0200480C);
    runtime_call_push_return(0x02004810);
    assert(runtime_call_should_return(0x0200480C) && !return_depth);
    for(unsigned i=0;i<65;i++) runtime_call_push_return(0x02004000+i*4);
    assert(!faults && return_depth==33);
    assert(!runtime_call_should_return(0x02004000));
    assert(runtime_call_should_return(0x02004100) && return_depth==32);
    return_depth=0;
    runtime_call_push_return(0x0200480C);
    ARM7Target=1; run_cpu(1);
    assert(!return_depth && !faults);
    reset_test(); run_window(0);
    assert(faults==0 && !rejected_entries);
    assert(g_insn_count[0] >= 1900 && g_insn_count[1] >= 500 && dispatches[0] > 100);
    assert(ime_writes[0]==1 && ime_writes[1]==1 && !return_depth);
    reset_test(); CurCPU=0; g_nds_active=NDS_ARM9; g_cpu=cpus[0];
    g_cpu.R[13]=0x11110000; g_cpu.R[14]=0x11110004;
    runtime_msr_cpsr(0x12,1); /* enter IRQ mode */
    g_cpu.R[13]=0x22220000; g_cpu.R[14]=0x22220004;
    g_cpu.banked_spsr[ARM_BANK_IRQ]=0xD3;
    assert(runtime_mrs_spsr()==0xD3 && g_cpu.banked_sp[ARM_BANK_SUPERVISOR]==0x11110000);
    runtime_exception_return(0x02004800);
    assert((g_cpu.cpsr&0x1Fu)==0x12u || (g_cpu.cpsr&0x1Fu)==0x13u);
    assert(g_cpu.R[15]==0x02004800);
    reset_test(); prepare_irq_fixture(); CurCPU=1; g_nds_active=NDS_ARM7; g_cpu=cpus[1];
    IE[1]=0x20; IF[1]=0x20; IME[1]=1; irq_recompute(1);
    assert(bus_read_u32_slow(0x04000210u)==0x20 && bus_read_u32_slow(0x04000214u)==0x20);
    bus_write_u16_slow(0x04000214u,0x20); assert(IF[1]==0 && irq_pending[1]==0);
    IF[1]=0x20; irq_recompute(1); g_cpu.cpsr=0x13; g_cpu.R[13]=0x0380FF00; g_runtime_cycles=0; ARM7Target=100;
    runtime_irq(0x02380020u);
    assert(irq_accepts[1]==1 && !faults);
    puts("CALL_DEBUG_REGRESSION PASS: CP15 guards, return mode, CPU switch, bank resume, real literal boundary");
    return 0;
}

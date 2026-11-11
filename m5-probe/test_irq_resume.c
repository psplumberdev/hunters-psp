/* IRQ preservation and continuation regression. */
#ifndef PROBE_HOST_TEST
#define PROBE_HOST_TEST
#endif
#define main startup_main
#include "main.c"
#undef main
#include <assert.h>
#include "test_irq_fixture.h"
int main(void) {
    reset_test();
    prepare_irq_fixture();
    run_window(0);
    assert(!faults && irq_accepts[1] == 1 && irq_trace_return == 1);
    printf("AFTER_IRQ PC=%08X CPSR=%08X R0=%08X R1=%08X R2=%08X R12=%08X\n",
           cpus[1].R[15], cpus[1].cpsr, cpus[1].R[0], cpus[1].R[1],
           cpus[1].R[2], cpus[1].R[12]);
    /* Resume only ARM7 to isolate the next guest instruction from ARM9. */
    uint32_t before=cpus[1].R[1];
    assert(cpus[1].R[0]==0 && before>=0x03800000u && cpus[1].R[2]==0x0380FF00u);
    ARM7Target=ARM7Timestamp+32;
    run_cpu(1);
    printf("NEXT STOP=%s CPU=ARM%u AT_PC=%08X ADDRESS=%08X FAULTS=%u\n",
           fault_reason, first_cpu?7:9, first_pc, fault_pc, faults);
    assert(!faults && cpus[1].R[1]>before);
    /* Vary interrupted address and ARM/Thumb state; preserve all guest regs.
       Force short slices and a CPU switch while inside the handler. */
    for(unsigned thumb=0;thumb<2;thumb++) {
        reset_test(); prepare_irq_fixture(); CurCPU=1; g_nds_active=NDS_ARM7; g_cpu=cpus[1];
        for(unsigned r=0;r<15;r++) g_cpu.R[r]=0x12340000u+r*4;
        g_cpu.R[13]=0x0380FE00u;
        uint32_t saved[15]; memcpy(saved,g_cpu.R,sizeof(saved));
        uint32_t status=0xA000001Fu | (thumb?CPSR_T_BIT:0);
        g_cpu.cpsr=status;
        IE[1]=IF[1]=0x20; IME[1]=1; irq_recompute(1);
        g_runtime_cycles=0; ARM7Target=1;
        runtime_irq(thumb?0x02380062u:0x02380060u);
        cpus[1]=g_cpu; ARM7Timestamp=g_runtime_cycles;
        assert(irq_wrapper_active[1] && !faults);
        ARM9Target=1; run_cpu(0);
        for(unsigned slice=0;irq_wrapper_active[1] && slice<100;slice++) {
            ARM7Target=ARM7Timestamp+4; run_cpu(1);
            assert(!faults);
        }
        assert(!irq_wrapper_active[1] && irq_trace_return==1);
        assert(!memcmp(saved,cpus[1].R,sizeof(saved)));
        assert(cpus[1].cpsr==status);
        assert(cpus[1].R[15]==(thumb?0x02380062u:0x02380060u));
        assert(cpus[1].banked_sp[ARM_BANK_IRQ]==0x0380FF80u);
        assert(IF[1]==0 && irq_trace_vector==0x18u);
    }
    reset_test(); prepare_irq_fixture(); CurCPU=1; g_nds_active=NDS_ARM7; g_cpu=cpus[1];
    bus_write_u32_slow(0x0380FFFCu,0x02200000u);
    runtime_irq(0x02380060u);
    assert(faults==1 && !strcmp(fault_reason,"UNSUPPORTED_IRQ_HANDLER"));
    assert(fault_pc==0x02200000u && irq_trace_handler_pc==0x02200000u);
    assert(!irq_trace_handler && !irq_trace_return);
    puts("IRQ_RESUME_REGRESSION PASS: register/CPSR/PC preservation; sliced ARM/Thumb return; guest-installed handler selection");
    return 0;
}

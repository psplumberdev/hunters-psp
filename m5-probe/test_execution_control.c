#define PROBE_HOST_TEST
#define main startup_main
#include "main.c"
#undef main
static unsigned failures;
static void check(const char *name,uint64_t actual,uint64_t expected) {
    printf("EXECUTION %s actual=%llX expected=%llX %s\n",name,
           (unsigned long long)actual,(unsigned long long)expected,actual==expected?"PASS":"FAIL");
    failures+=actual!=expected;
}
int main(void) {
    reset_test();
    check("released",bus_read_u16_slow(0x04000130),0x3ff);
    key_set_pressed(0x409); /* A, Start, X */
    check("active-low-arm9",bus_read_u16_slow(0x04000130),0x3f6);
    check("arm9-no-extkeys",bus_read_u16_slow(0x04000136),0);
    CurCPU=NDS_ARM7;
    check("active-low-arm7",bus_read_u16_slow(0x04000130),0x3f6);
    check("arm7-x-and-pen-up",bus_read_u16_slow(0x04000136),0x7e);
    CurCPU=NDS_ARM9;
    bus_write_u32_slow(0x04000130,0xffff0000);
    check("word-control-mask",bus_read_u16_slow(0x04000132),0xc3ff);
    check("input-readonly",bus_read_u16_slow(0x04000130),0x3f6);
    bus_write_u8_slow(0x04000132,1); bus_write_u8_slow(0x04000133,0x40);
    check("byte-control",bus_read_u16_slow(0x04000132),0x4001);
    CurCPU=NDS_ARM7; check("control-cpu-isolation",bus_read_u16_slow(0x04000132),0);
    key_set_pressed(0); IF[0]=IF[1]=0; key_set_pressed(1);
    check("or-irq-edge",IF[0],0x1000); check("other-cpu-no-irq",IF[1],0);
    IF[0]=0; key_set_pressed(1); check("held-no-repeat",IF[0],0);
    key_set_pressed(0); key_set_pressed(1); check("release-repress-irq",IF[0],0x1000);
    key_set_pressed(0); IF[1]=0; bus_write_u16_slow(0x04000132,0xc003);
    key_set_pressed(1); check("and-partial",IF[1],0);
    key_set_pressed(3); check("and-complete",IF[1],0x1000);
    key_set_pressed(0xfff); check("all-low-buttons",bus_read_u16_slow(0x04000130),0);
    check("xy-no-lid-touch-change",bus_read_u16_slow(0x04000136),0x7c);
    reset_test(); display_frames=60; rom_capture_done=1;
    cpus[0].R[15]=0x02085fbc; cpus[1].R[15]=0x03804390;
    g_insn_count[0]=0x100000000ull; g_insn_count[1]=80;
    check("resume-accepted",execution_next_frame(),1);
    check("capture-unlatched",rom_capture_done,0);
    check("next-frame-target",rom_capture_target_frame,60+M5_FRAMESKIP);
    check("64bit-budget",instruction_limit,0x100000000ull+4000000ull*M5_FRAMESKIP);
    check("pc9-preserved",cpus[0].R[15],0x02085fbc);
    check("pc7-preserved",cpus[1].R[15],0x03804390);
    render_frame_boundary(); check("no-early-refreeze",rom_capture_done,0);
    display_frames=60+M5_FRAMESKIP; render_frame_boundary(); check("stops-next-frame",rom_capture_done,1);
    faults=1; check("fault-cannot-resume",execution_next_frame(),0);
    check("fault-preserved",faults,1);
    /* A backward-branch slice yield must not run a pending IRQ handler: its
       caller overwrites R15 with the loop target afterwards. */
    reset_test(); CurCPU=NDS_ARM9; g_cpu=cpus[0];
    g_cpu.cpsr=0x1Fu; g_cpu.R[13]=0x027E2EBCu; g_cpu.R[15]=0x0208E334u;
    irq_pending[0]=1; g_nds_unwinding=0;
    check("slice-yield-with-irq",slice_yield_defers_irq(),1);
    check("slice-yield-no-handler",irq_wrapper_active[0],0);
    check("slice-yield-mode-kept",g_cpu.cpsr&0x1Fu,0x1F);
    check("slice-yield-sp-kept",g_cpu.R[13],0x027E2EBCu);
    check("slice-yield-unwinds",g_nds_unwinding,1);
    irq_pending[0]=0; g_nds_unwinding=0;
    check("slice-yield-no-irq-no-defer",slice_yield_defers_irq(),0);
    irq_pending[0]=1; g_cpu.cpsr=0x9Fu;  /* IRQs masked: no deferral needed */
    check("slice-yield-masked-no-defer",slice_yield_defers_irq(),0);
    irq_pending[0]=0;
    g_cpu.cpsr=CPSR_C_BIT|CPSR_V_BIT|0x1Fu; arm_set_nz(0);
    check("set-nz-zero",g_cpu.cpsr,CPSR_C_BIT|CPSR_V_BIT|CPSR_Z_BIT|0x1Fu);
    arm_set_nz(0x80000001u);
    check("set-nz-negative",g_cpu.cpsr,CPSR_C_BIT|CPSR_V_BIT|CPSR_N_BIT|0x1Fu);
    printf("EXECUTION_CONTROL %s failures=%u\n",failures?"FAIL":"PASS",failures);
    return failures?1:0;
}

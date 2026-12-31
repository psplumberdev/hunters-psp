/* CPU halt (ARM9 CP15 wait-for-interrupt, ARM7 SWI 06) and resume-point
   save/load round trip.  Uses the real runtime entry points. */
#define PROBE_HOST_TEST
#define main startup_main
#include "main.c"
#undef main
static unsigned failures;
static void check(const char *name,uint64_t actual,uint64_t expected) {
    printf("HALT_STATE %s actual=%llX expected=%llX %s\n",name,
           (unsigned long long)actual,(unsigned long long)expected,actual==expected?"PASS":"FAIL");
    failures+=actual!=expected;
}
int main(void) {
    reset_test();
    /* ARM9 wait-for-interrupt halts while IE AND IF is zero. */
    CurCPU=NDS_ARM9; IE[0]=1; IF[0]=0; IME[0]=0;
    runtime_coproc_write(15,0,7,0,4,0);
    check("arm9-wfi-halts",cpu_halted[0],1);
    check("arm9-wfi-yields",g_nds_unwinding,1);
    /* Cache maintenance (c7,c5,0) is not a halt. */
    cpu_halted[0]=0; runtime_coproc_write(15,0,7,5,0,0);
    check("c7-maintenance-no-halt",cpu_halted[0],0);
    runtime_coproc_write(15,0,7,8,2,0);
    check("arm9-c7c8-halts",cpu_halted[0],1);
    /* A halted CPU consumes its slice without running guest code. */
    unsigned long long insns=g_insn_count[0];
    ARM9Timestamp=100; ARM9Target=164; cpus[0].R[15]=0x02004800u;
    run_cpu(0);
    check("halted-slice-consumed",ARM9Timestamp,164);
    check("halted-no-guest-insns",g_insn_count[0]-insns,0);
    check("still-halted",cpu_halted[0],1);
    /* IME does not gate the wake-up: IE AND IF does. */
    IF[0]=1; ARM9Target=228;
    run_cpu(0);
    check("wakes-on-ie-and-if",cpu_halted[0],0);
    /* Already-pending request: halt is a no-op. */
    runtime_coproc_write(15,0,7,0,4,0);
    check("pending-request-no-halt",cpu_halted[0],0);
    /* ARM7 SWI 06 is Halt and leaves the registers untouched. */
    CurCPU=NDS_ARM7; IE[1]=1; IF[1]=0;
    g_cpu.R[0]=7; g_cpu.R[1]=0; g_cpu.R[3]=0x1234;
    runtime_swi(6);
    check("arm7-swi6-halts",cpu_halted[1],1);
    check("arm7-swi6-r0",g_cpu.R[0],7);
    check("arm7-swi6-r1",g_cpu.R[1],0);
    check("arm7-swi6-r3",g_cpu.R[3],0x1234);
    /* SWI 09 is DS Div. */
    g_cpu.R[0]=(uint32_t)-7; g_cpu.R[1]=2; runtime_swi(9);
    check("swi9-div-quot",g_cpu.R[0],(uint32_t)-3);
    check("swi9-div-rem",g_cpu.R[1],(uint32_t)-1);
    check("swi9-div-abs",g_cpu.R[3],3);
    CurCPU=NDS_ARM9;

    /* Save/load round trip restores every recorded field and refuses a
       damaged file. */
    reset_test();
    ram[0x1234]=0xCAFEBABEu; vram[0x60000]=0x5A; cpu_halted[1]=1;
    timers[1][2].phase=0x123456789ull; card.deadline=0x1122334455ull;
    backup.bytes[77]=0x42; gx3d_matrix_mode=3; display_frames=777;
    cpus[0].R[15]=0x02012340u; SysTimestamp=99999; FrameTarget=123456;
    check("save",state_save("build/test-halt.state"),1);
    reset_test();
    check("load",state_load("build/test-halt.state"),1);
    check("ram",ram[0x1234],0xCAFEBABEu);
    check("vram",vram[0x60000],0x5A);
    check("halted",cpu_halted[1],1);
    check("timer-phase-64",timers[1][2].phase,0x123456789ull);
    check("card-deadline-64",card.deadline,0x1122334455ull);
    check("backup",backup.bytes[77],0x42);
    check("frames",display_frames,777);
    check("pc",cpus[0].R[15],0x02012340u);
    check("g_cpu-from-arm9",g_cpu.R[15],0x02012340u);
    check("sched",SysTimestamp,99999);
    check("frame-target",FrameTarget,123456);
    check("matrix-pointer-rebuilt",gx3d_current_matrix==gx3d_texture,1);
    check("faults-cleared",faults,0);
    /* Corrupt one byte: the checksum rejects it. */
    {
        FILE *f=fopen("build/test-halt.state","r+b");
        fseek(f,4096,SEEK_SET); int c=fgetc(f); fseek(f,4096,SEEK_SET); fputc(c^0xFF,f); fclose(f);
    }
    check("corrupt-rejected",state_load("build/test-halt.state"),0);
    check("missing-file",state_load("build/no-such.state"),0);
    remove("build/test-halt.state");
    printf("HALT_STATE %s failures=%u\n",failures?"FAIL":"PASS",failures);
    return failures?1:0;
}

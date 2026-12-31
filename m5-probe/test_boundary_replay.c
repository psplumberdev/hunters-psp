/* Host-only same-state differential replay; not a gameplay/scheduler test. */
#define PROBE_HOST_TEST
#define main startup_main
#include "main.c"
#undef main
#include "../tools/m5_oracle/fixture.h"
int main(int argc,char **argv) {
    fixture_require(argc==3,"usage: m5_boundary_replay INPUT_DIR OUTPUT_DIR");
    M5Fixture s=fixture_load(argv[1]); reset_test();
    fixture_read(argv[1],"m5-ram-at-stop.bin",ram,sizeof(ram));
    fixture_read(argv[1],"m5-dtcm-at-stop.bin",dtcm,sizeof(dtcm));
    fixture_read(argv[1],"m5-itcm-at-stop.bin",itcm,sizeof(itcm));
    memcpy(g_cpu.R,s.regs[0],sizeof(g_cpu.R)); g_cpu.cpsr=s.regs[0][16];
    cp15_control=s.control; cp15_dtcm_region=s.dtcm; cp15_itcm_region=s.itcm;
    memcpy(cp15_cache_cfg,s.cache,sizeof(s.cache));
    memcpy(cp15_access_perm,s.permissions,sizeof(s.permissions));
    memcpy(cp15_mpu_region,s.region,sizeof(s.region));
    for(unsigned i=0;i<2;i++) {
        IME[i]=s.irq[i][0]; IE[i]=s.irq[i][1]; IF[i]=s.irq[i][2]; irq_recompute(i);
    }
    runtime_call_push_return(g_cpu.R[14]);
    for(unsigned step=0;step<=4;step++) {
        uint32_t irq[6];
        for(unsigned i=0;i<2;i++) { irq[i*3]=IME[i]; irq[i*3+1]=IE[i]; irq[i*3+2]=IF[i]; }
        fixture_output(argv[2],step,g_cpu.R,g_cpu.cpsr,irq,ram,dtcm,itcm);
        if(step==4) break;
        fixture_require(g_cpu.R[15]==0x02126F14+4*step,"unexpected compiled PC");
        ARM9Target=g_runtime_cycles+1; g_nds_fast_limit=ARM9Target; g_nds_unwinding=0;
        unsigned long long before=g_insn_count[0];
        fixture_require(dispatch_overlay0(g_cpu.R[15],0),"missing replay bank");
        fixture_require(!faults && g_insn_count[0]==before+1,"expected exactly one instruction");
    }
}

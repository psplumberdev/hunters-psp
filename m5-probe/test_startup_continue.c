#ifndef PROBE_HOST_TEST
#define PROBE_HOST_TEST
#endif
#define main startup_main
#include "main.c"
#undef main
#include <assert.h>
int main(void) {
    reset_test(); CurCPU=0; g_nds_active=NDS_ARM9;
    assert(dispatch_overlay0(0x021244A4u,0));
    assert(faults && !strcmp(fault_reason,"OVERLAY_CODE_MISMATCH"));
    assert(!overlay_dispatches);
    reset_test(); CurCPU=0; g_nds_active=NDS_ARM9;
    FILE *overlay=fopen("vendor/MetroidPrimeHuntersRecomp/generated/inputs/overlays/arm9_overlay_000.bin","rb");
    assert(overlay);
    assert(fread((uint8_t*)ram+0x102220u,1,282944u,overlay)==282944u);
    fclose(overlay);
    ARM9Target=0; g_runtime_cycles=0;
    assert(!dispatch_overlay0(0x021244A4u,1));
    CurCPU=1; assert(!dispatch_overlay0(0x021244A4u,0)); CurCPU=0;
    assert(dispatch_overlay0(0x021244A4u,0));
    assert(!faults && overlay_dispatches==1 && !g_insn_count[0]);
    /* A mutation after a successful dispatch must invalidate even a resume. */
    ((uint8_t*)ram)[0x1244A4u]^=1;
    assert(dispatch_overlay0(0x021244A8u,0));
    assert(faults && !strcmp(fault_reason,"OVERLAY_CODE_MISMATCH"));
    assert(overlay_dispatches==1);
    puts("OVERLAY_GUARD PASS: unloaded, matching, CPU/mode isolation, changed code on resume");
    reset_test(); CurCPU=1; g_nds_active=NDS_ARM7;
    bus_write_u32_slow(0x023FFA80u,0x11223344u);
    bus_write_u8_slow(0x027FFA81u,0xAA);
    assert(bus_read_u32_slow(0x023FFA80u)==0x1122AA44u);
    bus_write_u16_slow(0x02BFFA82u,0xBEEF);
    assert(bus_read_u32_slow(0x027FFA80u)==0xBEEFAA44u);
    reset_test(); assert(load_startup_images(0));
    /* Original ROM filesystem metadata must survive the main-RAM mirror. */
    assert(bus_read_u32_slow(0x027FFE0Cu)==0x45484D41u); /* AMHE */
    assert(bus_read_u32_slow(0x027FFE40u)==1454080u);
    assert(bus_read_u32_slow(0x023FFE48u)==1519616u);
    assert(bus_read_u32_slow(0x027FF800u)==0x3FC2u);
    assert(bus_read_u32_slow(0x027FFC00u)==0x3FC2u);
    assert(bus_read_u16_slow(0x027FF808u)==bus_read_u16_slow(0x027FFF5Eu));
    assert(bus_read_u16_slow(0x027FFC0Au)==bus_read_u16_slow(0x027FFE6Cu));
    assert(bus_read_u16_slow(0x027FFC40u)==1u);
    assert(bus_read_u16_slow(0x027FFC30u)==0xFFFFu);
    assert(bus_read_u32_slow(0x02004B4Cu)==0x020E19C0u);
    assert(bus_read_u32_slow(0x02380000u)==0xE3A0C301u);
    CurCPU=1; g_nds_active=NDS_ARM7;
    /* The old loader put E28CC001 in this callback slot. */
    assert(bus_read_u32_slow(0x038082DCu)==0);
    assert(bus_read_u32_slow(0x037F8000u)==0);
    run_window(0); assert(!faults && !irq_accepts[1] && !force_irq_fixture);
    for(unsigned i=0;i<sizeof(dtcm)/sizeof(dtcm[0]);i++) dtcm[i]=0xA55AA55Au;
    instruction_limit=1000000;
    for(unsigned slice=0; !faults && cpus[1].R[15]!=0x02380094u && slice<100000; slice++) {
        ARM7Target=ARM7Timestamp+64u; run_cpu(1);
    }
    assert(!faults && cpus[1].R[15]==0x02380094u);
    assert(!irq_accepts[1] && !startup_irq_fired && !rejected_entries);
    assert(!memcmp(arm7_wram,(uint8_t *)ram+0x3801B0u,0x1028Cu));
    for(unsigned i=0x1028Cu;i<0x13AF4u;i++) assert(arm7_wram[i]==0);
    assert(!memcmp((uint8_t *)ram+0x3E0000u,(uint8_t *)ram+0x39043Cu,0x18010u));
    for(unsigned i=0x3F8010u;i<0x3F9964u;i++) assert(((uint8_t *)ram)[i]==0);
    for(unsigned i=0;i<sizeof(dtcm)/sizeof(dtcm[0]);i++) assert(dtcm[i]==0xA55AA55Au);
    assert(bus_read_u32_slow(0x038082DCu)==0);
    assert(bus_read_u32_slow(0x037FE888u)==0x037FEAE4u);
    bus_write_u16_slow(0x04000184u,0x8000u);
    assert(!graphics_display_writes && !graphics_vram_writes);
    puts("ARM7_AUTOLOAD_REGRESSION PASS: both ROM sections and BSS; DTCM isolation; no forced IRQ or contaminated callback");
    return 0;
}

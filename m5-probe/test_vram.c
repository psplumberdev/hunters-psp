#ifndef PROBE_HOST_TEST
#define PROBE_HOST_TEST
#endif
#define main startup_main
#include "main.c"
#undef main
#include <assert.h>
static void test_video_memory(void) {
    reset_test(); CurCPU=0; g_nds_active=NDS_ARM9;
    for(unsigned region=5;region<=7;region+=2) {
        uint32_t a=region<<24;
        bus_write_u32_slow(a,0x11223344);
        bus_write_u32_slow(a+0x400,0x55667788);
        bus_write_u16_slow(a+0x7FE,0xABCD);
        assert(bus_read_u32_slow(a)==0x11223344);
        assert(bus_read_u32_slow(a+0x400)==0x55667788);
        assert(bus_read_u32_slow(a+0x800)==0x11223344);
        assert(bus_read_u16_slow(a+0xFFFFFE)==0xABCD);
        bus_write_u8_slow(a+0x400,0xFF);
        assert(bus_read_u32_slow(a+0x400)==0x55667788);
        CurCPU=1; g_nds_active=NDS_ARM7;
        assert(bus_read_u32_slow(a+0x400)==0);
        bus_write_u32_slow(a+0x400,0xDEADBEEF);
        CurCPU=0; g_nds_active=NDS_ARM9;
        assert(bus_read_u32_slow(a+0x400)==0x55667788);
        bus_write_u16_slow(0x04000304,2); /* A only */
        assert(bus_read_u32_slow(a)==0x11223344);
        assert(bus_read_u32_slow(a+0x400)==0);
        bus_write_u32_slow(a+0x400,0xDEADBEEF);
        bus_write_u8_slow(0x04000305,2); /* B on */
        assert(bus_read_u32_slow(a+0x400)==0x55667788);
        bus_write_u8_slow(0x04000304,0); /* A off */
        assert(bus_read_u32_slow(a)==0);
        bus_write_u32_slow(0x04000304,0xFFFFFFFF);
        assert(bus_read_u16_slow(0x04000304)==0x820F);
    }
    assert(!faults && graphics_palette_writes==3 && graphics_oam_writes==3);
}
static void test_generated_vram(void) {
    /* Controlled operands, NOT ROM-driven renderer initialization. Execute
       the game's ARM9 fill routine through the actual dispatcher/bus. */
    for(unsigned b=0;b<9;b++) {
        reset_test(); CurCPU=0; g_nds_active=NDS_ARM9; g_cpu=cpus[0];
        uint32_t control=b<7?0x04000240u+b:0x04000241u+b;
        bus_write_u8_slow(control,0x80);
        uint32_t a=0x06800000u+vram_offset[b]+vram_size[b]-16u;
        g_cpu.R[0]=0xAABBCCDD; g_cpu.R[1]=a; g_cpu.R[2]=16;
        g_cpu.R[14]=RETURN9; g_cpu.R[15]=0x02004920;
        ARM9Target=1000; runtime_call_push_return(RETURN9);
        runtime_dispatch(g_cpu.R[15]);
        assert(!faults && !rejected_entries && !return_depth);
        assert(g_cpu.R[15]==RETURN9 && g_insn_count[0]>4);
        assert(graphics_vram_attempts==4 && graphics_vram_writes==4);
        for(unsigned i=0;i<16;i+=4) assert(bus_read_u32_slow(a+i)==0xAABBCCDD);
        assert(first_vram_addr==a && first_vram_value==0xAABBCCDD);
    }
}
int main(void) {
    reset_test(); CurCPU=0; g_nds_active=NDS_ARM9;
    bus_write_u32_slow(0x06000000u,0xDEADBEEFu);
    assert(!faults && graphics_vram_attempts==1 && !graphics_vram_writes);
    assert(bus_read_u32_slow(0x06000000u)==0);
    bus_write_u32_slow(0x04000240u,0x80808080u);
    bus_write_u32_slow(0x04000244u,0x03808080u);
    bus_write_u16_slow(0x04000248u,0x8080u);
    assert(bus_read_u32_slow(0x04000244u)==0x03808080u);
    for(unsigned b=0;b<9;b++) {
        uint32_t a=0x06800000u+vram_offset[b]+vram_size[b]-4u;
        bus_write_u32_slow(a,0x11220000u+b);
        assert(bus_read_u32_slow(a)==0x11220000u+b);
        bus_write_u8_slow(a,0xFF);
        assert(bus_read_u32_slow(a)==0x11220000u+b);
    }
    assert(graphics_vram_writes==9 && !faults);
    bus_write_u32_slow(0x06840000u,0xAABBCCDDu);
    bus_write_u8_slow(0x04000242u,0x82);
    assert(bus_read_u32_slow(0x06840000u)==0);
    CurCPU=1; g_nds_active=NDS_ARM7;
    assert(bus_read_u8_slow(0x04000240u)==1);
    assert(bus_read_u8_slow(0x04000241u)==3);
    assert(bus_read_u32_slow(0x06000000u)==0xAABBCCDDu);
    bus_write_u16_slow(0x06000002u,0x5566);
    bus_write_u8_slow(0x04000242u,0x80);
    assert(vram_control[2]==0x82);
    CurCPU=0; g_nds_active=NDS_ARM9;
    bus_write_u8_slow(0x04000242u,0x81);
    assert(bus_read_u32_slow(0x06000000u)==0x5566CCDDu);
    bus_write_u32_slow(0x06800000u,0x00000022u);
    bus_write_u8_slow(0x04000240u,0x81);
    assert(bus_read_u32_slow(0x06000000u)==0x5566CCFFu);
    bus_write_u16_slow(0x06000000u,0x1234u);
    bus_write_u8_slow(0x04000240u,0x80);
    bus_write_u8_slow(0x04000242u,0x80);
    assert(bus_read_u16_slow(0x06800000u)==0x1234u);
    assert(bus_read_u16_slow(0x06840000u)==0x1234u);
    bus_write_u8_slow(0x04000245u,0x89); /* F BG A mirror */
    bus_write_u32_slow(0x06004000u,0x87654321u);
    assert(bus_read_u32_slow(0x0600C000u)==0x87654321u);
    bus_write_u8_slow(0x04000248u,0x81); /* H BG B mirror */
    bus_write_u32_slow(0x06200000u,0x89ABCDEFu);
    assert(bus_read_u32_slow(0x06210000u)==0x89ABCDEFu);
    assert(bus_read_u32_slow(0x068A4000u)==0 && !faults);
    bus_write_u8_slow(0x04000247u,3);
    assert(!faults);
    bus_write_u8_slow(0x04000247u,0);
    assert(faults==1 && !strcmp(fault_reason,"WRAM_BANKING_UNSUPPORTED"));
    reset_test();
    assert(!graphics_vram_attempts && !graphics_vram_writes && !graphics_vram_control_writes);
    assert(!vram_control[0] && !vram[0]);
    test_video_memory();
    test_generated_vram();
    unsigned stored;
    assert(run_vram_fixture(&stored)==9 && stored==36);
    assert(!faults && !graphics_vram_writes && !graphics_vram_attempts &&
           !graphics_vram_control_writes && !g_insn_count[0] && !g_runtime_cycles);
    assert(!vram_control[8] && !vram[sizeof(vram)-1] &&
           g_cpu.R[15]==ENTRY9 && cpus[1].R[15]==ENTRY7);
    puts("VRAM_REGRESSION PASS: nine banks; remapping; CPU isolation; overlap; byte policy; both palette/OAM engines; power gates; mirrors; generated ARM9 fills");
    return 0;
}

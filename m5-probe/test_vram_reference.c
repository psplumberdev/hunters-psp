#define PROBE_HOST_TEST
#define main startup_main
#include "main.c"
#undef main
#include <assert.h>

void reference_reset(void);
void reference_map(unsigned bank, unsigned value);
unsigned reference_control(unsigned bank);
unsigned reference_read(unsigned cpu, unsigned addr, unsigned width);
void reference_write(unsigned cpu, unsigned addr, unsigned value, unsigned width);

static uint32_t control_address(unsigned bank) {
    return bank<7?0x04000240u+bank:0x04000241u+bank;
}
int main(void) {
    /* Every control byte, both CPUs, every 16 KiB slot across the entire
       16 MiB region, and both sides of each slot boundary. The desktop
       implementation is compiled independently and supplies the oracle. */
    reset_test(); reference_reset();
    for(unsigned b=0;b<9;b++) {
        CurCPU=0; g_nds_active=NDS_ARM9;
        bus_write_u8_slow(control_address(b),0x80);
        reference_map(b,0x80);
        for(unsigned off=0;off<vram_size[b];off+=0x4000u) {
            uint32_t a=0x06800000u+vram_offset[b]+off;
            uint32_t pattern=0xA5123400u+b+off;
            bus_write_u32_slow(a,pattern);
            reference_write(0,a,pattern,4);
            bus_write_u32_slow(a+0x3FFCu,~pattern);
            reference_write(0,a+0x3FFCu,~pattern,4);
        }
        for(unsigned cnt=0;cnt<256;cnt++) {
            CurCPU=0; g_nds_active=NDS_ARM9;
            bus_write_u8_slow(control_address(b),cnt);
            reference_map(b,cnt);
            assert(bus_read_u8_slow(control_address(b))==reference_control(b));
            for(unsigned cpu=0;cpu<2;cpu++) {
                CurCPU=cpu; g_nds_active=(NdsCpu)cpu;
                for(uint32_t a=0x06000000u;a<0x07000000u;a+=0x4000u) {
                    assert(bus_read_u32_slow(a)==reference_read(cpu,a,4));
                    assert(bus_read_u16_slow(a+0x3FFEu)==reference_read(cpu,a+0x3FFEu,2));
                    assert(bus_read_u8_slow(a+0x3FFFu)==reference_read(cpu,a+0x3FFFu,1));
                }
            }
        }
        CurCPU=0; g_nds_active=NDS_ARM9;
        bus_write_u8_slow(control_address(b),0);
        reference_map(b,0);
    }
    assert(!faults);
    puts("VRAM_REFERENCE PASS: all 256 controls on nine banks, both CPUs, all region slots and boundary widths match pinned runner");
    return 0;
}

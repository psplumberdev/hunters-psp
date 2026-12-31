/* Public command/bus regression: also runnable against a preserved runtime.
   No sampler internals or new implementation symbols are used by this test. */
#define PROBE_HOST_TEST
#define main startup_main
#ifndef M5_RUNTIME_SOURCE
#define M5_RUNTIME_SOURCE "main.c"
#endif
#include M5_RUNTIME_SOURCE
#undef main

static void cmd(unsigned c,uint32_t v) { bus_write_u32_slow(0x04000400u+c*4u,v); }
static void vertex(int x,int y,int s,int t) {
    cmd(0x22,(uint16_t)s|((uint32_t)(uint16_t)t<<16));
    cmd(0x23,(uint16_t)x|((uint32_t)(uint16_t)y<<16)); cmd(0x23,0);
}
int main(void) {
    reset_test(); CurCPU=NDS_ARM9;
    bus_write_u8_slow(0x04000240,0x80); bus_write_u8_slow(0x04000244,0x80);
    bus_write_u32_slow(0x06880000,0x03e0001f);
    for(unsigned y=0;y<8;y++) for(unsigned x=0;x<8;x+=2) {
        unsigned index=((x/2+y/2)&1u);
        bus_write_u16_slow(0x06800000+y*8+x,index|(index<<8));
    }
    bus_write_u8_slow(0x04000240,0x83); bus_write_u8_slow(0x04000244,0x83);
    bus_write_u16_slow(0x04000060,1);
    cmd(0x2a,4u<<26); cmd(0x20,0x7fff); cmd(0x29,0x1f00c0); cmd(0x40,1);
    vertex(-2048,2048,0,0); vertex(2048,2048,128,0);
    vertex(2048,-2048,128,128); vertex(-2048,-2048,0,128);
    cmd(0x41,0); cmd(0x50,0); gx3d_vblank();
    bus_write_u32_slow(0x04000000,0x10108); render_snapshot();
    unsigned red=rendered_screen[0][54*256+72], green=rendered_screen[0][54*256+104];
    printf("TEXTURE_MMIO actual=%04X,%04X expected=001F,03E0 %s\n",
           red,green,red==31 && green==0x3e0 && !faults?"PASS":"FAIL");
    return red==31 && green==0x3e0 && !faults?0:1;
}

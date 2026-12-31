/* End-to-end register fixtures, also runnable against the preserved V30.
   Expected RGB555 values are hand-calculated, independent of blend helpers. */
#ifndef PROBE_HOST_TEST
#define PROBE_HOST_TEST
#endif
#define main startup_main
#ifndef M5_RUNTIME_SOURCE
#define M5_RUNTIME_SOURCE "main.c"
#endif
#include M5_RUNTIME_SOURCE
#undef main

static unsigned failures;
static void check(const char *name,unsigned actual,unsigned expected) {
    printf("COMPOSITION %s actual=%04X expected=%04X %s\n",name,actual,expected,actual==expected?"PASS":"FAIL");
    failures+=actual!=expected;
}
static void cmd(unsigned c,unsigned v) { bus_write_u32_slow(0x04000400u+c*4u,v); }
static void triangle(unsigned color,unsigned alpha,unsigned id,int z) {
    cmd(0x20,color); cmd(0x29,(id<<24)|(alpha<<16)|0xc0); cmd(0x40,0);
    cmd(0x23,((uint32_t)(uint16_t)-2048<<16)|(uint16_t)-2048); cmd(0x23,(uint16_t)z);
    cmd(0x23,((uint32_t)(uint16_t)-2048<<16)|2048u); cmd(0x23,(uint16_t)z);
    cmd(0x23,2048u<<16); cmd(0x23,(uint16_t)z); cmd(0x41,0);
}
static void publish(void) { cmd(0x50,0); gx3d_vblank(); }
static unsigned center(void) { return gx3d_pixel(128,96)&0x7fff; }
static unsigned scan(void) { render_snapshot(); return rendered_screen[0][96*256+128]; }
int main(void) {
    reset_test(); CurCPU=NDS_ARM9; bus_write_u16_slow(0x04000060,8);
    triangle(0x7c00,31,0,1024); triangle(31,15,1,0); triangle(31,15,1,0);
    publish(); check("same-polygon-id",center(),0x3c0f);
    reset_test(); bus_write_u16_slow(0x04000060,8);
    triangle(0x7c00,31,0,1024); triangle(31,15,1,0); triangle(0x3e0,15,2,0);
    publish(); check("different-polygon-id",center(),0x1de7);
    /* ID zero is valid; the first translucent pixel must not be rejected. */
    reset_test(); bus_write_u16_slow(0x04000060,8);
    triangle(31,15,0,0); publish(); check("first-id-zero",center(),31);
    triangle(0x3e0,15,0,0); publish(); check("id-reset-at-swap",center(),0x3e0);
    /* Alpha test compares the final pixel with a strict greater-than. */
    reset_test(); bus_write_u16_slow(0x04000060,4); bus_write_u8_slow(0x04000340,15);
    triangle(31,15,1,0); publish(); check("alpha-equals-threshold",center(),0);
    triangle(31,16,1,0); publish(); check("alpha-above-threshold",center(),31);
    bus_write_u16_slow(0x04000340,31); triangle(31,31,1,0); publish();
    check("alpha31-rejected",center(),0);
    bus_write_u16_slow(0x04000060,0); triangle(31,15,1,0); publish();
    check("alpha-test-disabled",center(),31);

    /* Main BG0 3D red above tiled green BG1, with a blue backdrop. */
    reset_test(); triangle(31,15,1,0); publish();
    bus_write_u8_slow(0x04000240,0x81);
    bus_write_u32_slow(0x04000000,0x10308);
    bus_write_u16_slow(0x04000008,0); bus_write_u16_slow(0x0400000a,0x101);
    bus_write_u16_slow(0x05000000,0x7c00); bus_write_u16_slow(0x05000002,0x3e0);
    for(unsigned off=0;off<32;off+=2) bus_write_u16_slow(0x06000000+off,0x1111);
    bus_write_u16_slow(0x04000050,0x200);
    check("3d-over-bg1",scan(),0x1ef);
    bus_write_u16_slow(0x04000050,0x2000);
    check("ineligible-layer-blocks-backdrop",scan(),31);
    bus_write_u16_slow(0x04000008,2); bus_write_u16_slow(0x0400000a,0x100);
    bus_write_u16_slow(0x04000050,0x142); bus_write_u16_slow(0x04000052,0x0808);
    check("bg1-over-3d",scan(),0x1ef);
    bus_write_u16_slow(0x04000052,0x1f1f);
    check("coefficient-clamp-and-saturation",scan(),0x3ff);
    bus_write_u16_slow(0x04000008,0); bus_write_u16_slow(0x0400000a,0x100);
    bus_write_u16_slow(0x04000050,0);
    check("bg0-wins-priority-tie",scan(),31);
    bus_write_u16_slow(0x04000010,256);
    check("3d-scroll-transparent-half",scan(),0x3e0);
    bus_write_u16_slow(0x04000010,512);
    check("3d-scroll-wrap",scan(),31);
    bus_write_u16_slow(0x04000050,0x81); bus_write_u16_slow(0x04000054,8);
    check("bg0-brightness-up",scan(),0x3dff);
    bus_write_u16_slow(0x04000050,0xc1);
    check("bg0-brightness-down",scan(),16);

    /* Semi-transparent OBJ uses BLDALPHA over the immediate BG, including
       priority ties. Sprite-to-sprite blending is deliberately not selected. */
    bus_write_u32_slow(0x04000000,0x11308); bus_write_u16_slow(0x04000050,0x101);
    bus_write_u16_slow(0x04000052,0x0808); bus_write_u8_slow(0x04000241,0x82);
    for(unsigned i=0;i<128;i++) bus_write_u16_slow(0x07000000+i*8,0x200);
    bus_write_u16_slow(0x07000000,0x400|96); bus_write_u16_slow(0x07000002,128);
    bus_write_u16_slow(0x07000004,0); bus_write_u16_slow(0x06400000,0x1111);
    bus_write_u16_slow(0x05000202,0x7c00);
    check("semi-obj-over-3d",scan(),0x3c0f);
    check("semi-obj-supported",render_unsupported[0],0);
    bus_write_u16_slow(0x04000050,0x200); scan();
    if(!render_dump("build/composition-fixture.ppm")) ++failures;
    check("cpu-faults",faults,0);
    printf("GRAPHICS_COMPOSITION %s failures=%u\n",failures?"FAIL":"PASS",failures);
    return failures?1:0;
}

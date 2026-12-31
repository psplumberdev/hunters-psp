#define PROBE_HOST_TEST
#define main startup_main
#include "main.c"
#undef main
#include <assert.h>

static void fixture(uint32_t cnt, unsigned attr0, unsigned tile) {
    reset_test();
    bus_write_u8_slow(0x04000243u,0x84u); /* VRAM D -> engine B OBJ */
    bus_write_u32_slow(0x04001000u,cnt);
    for(unsigned i=0;i<128;i++) bus_write_u16_slow(0x07000400u+i*8u,0x0200u);
    bus_write_u16_slow(0x07000400u,attr0);
    bus_write_u16_slow(0x07000402u,0x4000); /* 16x16 */
    bus_write_u16_slow(0x07000404u,tile);
    bus_write_u16_slow(0x05000602u,0x001f);
    bus_write_u16_slow(0x05000604u,0x03e0);
    bus_write_u16_slow(0x05000606u,0x7c00);
    bus_write_u16_slow(0x05000608u,0x03ff);
}
static void four_tiles(unsigned a,unsigned b,unsigned c,unsigned d) {
    bus_write_u16_slow(0x06600000u+a,1);
    bus_write_u16_slow(0x06600000u+b,2);
    bus_write_u16_slow(0x06600000u+c,3);
    bus_write_u16_slow(0x06600000u+d,4);
    render_snapshot();
    assert(rendered_screen[1][0]==0x001f);
    assert(rendered_screen[1][8]==0x03e0);
    assert(rendered_screen[1][8*256]==0x7c00);
    assert(rendered_screen[1][8*256+8]==0x03ff);
    assert(!render_unsupported[1]);
}
int main(void) {
    fixture(0x00011000,0,4); four_tiles(128,160,1152,1184); /* 2D 4bpp */
    fixture(0x00111010,0,4); four_tiles(256,288,320,352); /* 1D 64-byte boundary */
    fixture(0x00011000,0x2000,3); four_tiles(64,128,1088,1152); /* 2D 8bpp odd tile ignored */
    fixture(0x00011010,0x2000,4); four_tiles(128,192,256,320); /* 1D 8bpp */
    fixture(0x00011000,0,4);
    bus_write_u16_slow(0x06600080u,1); bus_write_u16_slow(0x066000a0u,2);
    bus_write_u16_slow(0x07000408u,0); bus_write_u16_slow(0x0700040au,0);
    bus_write_u16_slow(0x0700040cu,5);
    render_snapshot(); assert(rendered_screen[1][0]==0x001f); /* OAM0 wins tie */
    bus_write_u16_slow(0x0400106cu,0x8010);
    render_snapshot(); assert(rendered_screen[1][0]==0);
    puts("OBJ_MAPPING PASS: 1D/2D 4bpp/8bpp, tile rows/columns, boundaries, OAM tie and brightness");
    return 0;
}

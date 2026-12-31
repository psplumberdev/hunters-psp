#define PROBE_HOST_TEST
#define main startup_main
#include "main.c"
#undef main
#include <assert.h>

int main(void) {
    reset_test();
    assert(bus_read_u16_slow(0x04000130u)==0x03FFu);
    CurCPU=1; assert(bus_read_u16_slow(0x04000136u)==0x007Fu); CurCPU=0;
    bus_write_u32_slow(0x04000000u,0x00010100u);
    bus_write_u16_slow(0x04000008u,0x1380u);
    assert(bus_read_u32_slow(0x04000000u)==0x00010100u);
    assert(bus_read_u16_slow(0x04000008u)==0x1380u);
    CurCPU=1;
    assert(bus_read_u32_slow(0x04000000u)==0);
    bus_write_u32_slow(0x04000000u,0xFFFFFFFFu);
    CurCPU=0;
    assert(bus_read_u32_slow(0x04000000u)==0x00010100u);
    bus_write_u16_slow(0x04000004u,8u);
    IE[0]=1; IME[0]=1; irq_recompute(0);
    display_tick(191u*2130u);
    assert(!(IF[0]&1) && !display_vblank);
    display_tick(192u*2130u);
    assert((IF[0]&1) && irq_pending[0]==1 && !IF[1]);
    assert(bus_read_u32_slow(0x04000004u)==((192u<<16)|9u));
    bus_write_u32_slow(0x04000214u,1u);
    display_tick(192u*2130u+10u);
    assert(!IF[0]); /* IRQ is an edge, not repeatedly asserted during blank. */
    display_tick(262u*2130u);
    assert(!display_vblank && display_vblank_irqs[0]==1);
    display_tick(263u*2130u);
    assert(display_vcount==0 && display_frames==1);
    reset_test();
    CurCPU=1;
    bus_write_u16_slow(0x04000004u,0x0120u);
    display_tick(2130u);
    assert(IF[1]==4 && !IF[0]);
    assert((bus_read_u16_slow(0x04000004u)&4)!=0);
    bus_write_u16_slow(0x04000006u,205u);
    assert(display_vcount==1);
    display_tick(4260u);
    assert(display_vcount==205);
    reset_test();
    bus_write_u16_slow(0x04000004u,0x10u);
    display_tick(1605u); assert(!(IF[0]&2));
    display_tick(1606u); assert(IF[0]&2);
    assert(bus_read_u16_slow(0x04000004u)&2);
    CurCPU=1; assert(!(bus_read_u16_slow(0x04000004u)&2));
    display_tick(1613u); assert(bus_read_u16_slow(0x04000004u)&2);
    display_tick(2130u); assert(!(bus_read_u16_slow(0x04000004u)&2));
    assert(!faults && !startup_irq_fired);
    puts("DISPLAY_BUS PASS: register retention, CPU ownership, VBlank/LYC/HBlank IRQ edges and delayed VCOUNT");
    reset_test();
    bus_write_u8_slow(0x04000240u,0x81u); /* bank A, engine A BG */
    bus_write_u32_slow(0x04000000u,0x00010100u);
    bus_write_u16_slow(0x04000008u,0x0100u); /* 4bpp tiles at 0, map at 800 */
    bus_write_u16_slow(0x05000000u,0x7C00u); /* blue backdrop */
    bus_write_u16_slow(0x05000002u,0x001Fu); /* red index 1 */
    bus_write_u16_slow(0x06000000u,0x0010u); /* transparent then red */
    render_snapshot();
    assert(rendered_screen[0][0]==0x7C00u && rendered_screen[0][1]==0x001Fu);
    assert(!render_unsupported[0] && render_nonuniform[0]);
    bus_write_u16_slow(0x06000800u,0x0400u); /* horizontal flip */
    render_snapshot();
    assert(rendered_screen[0][6]==0x001Fu && rendered_screen[0][7]==0x7C00u);
    reset_test();
    bus_write_u8_slow(0x04000242u,0x84u); /* bank C, sub BG */
    bus_write_u32_slow(0x04001000u,0x00010805u); /* extended BG3 */
    bus_write_u16_slow(0x0400100Eu,0x4084u); /* 256x256 direct bitmap */
    bus_write_u16_slow(0x04001030u,0x100u); /* identity PA/PD */
    bus_write_u16_slow(0x04001036u,0x100u);
    bus_write_u16_slow(0x05000400u,0x03E0u);
    bus_write_u16_slow(0x06200000u,0x801Fu);
    bus_write_u16_slow(0x06200002u,0x7C00u); /* transparent without bit15 */
    render_snapshot();
    assert(rendered_screen[1][0]==0x001Fu && rendered_screen[1][1]==0x03E0u);
    assert(!render_unsupported[1]);
    bus_write_u32_slow(0x04001038u,0xFFFFFF00u); /* signed -1 reference */
    render_snapshot();
    assert(rendered_screen[1][0]==0x03E0u && rendered_screen[1][1]==0x001Fu);
    reset_test();
    bus_write_u8_slow(0x04000243u,0x84u); /* bank D, sub OBJ */
    bus_write_u32_slow(0x04001000u,0x00011000u); /* display on, OBJ-only sub */
    bus_write_u16_slow(0x05000602u,0x001Fu); /* sub OBJ palette index 1 */
    bus_write_u16_slow(0x06600000u,0x0001u); /* tile zero, no invented base offset */
    bus_write_u16_slow(0x07000400u,0x0000u); /* y/normal/shape */
    bus_write_u16_slow(0x07000402u,0x0000u); /* x/no flip/size */
    bus_write_u16_slow(0x07000404u,0x0000u); /* tile/priority/palette bank */
    render_snapshot();
    assert(rendered_screen[1][0]==0x001Fu && render_nonuniform[1]);
    assert(!render_unsupported[1] && render_obj_pixels[1]);
    bus_write_u16_slow(0x0400106Cu,0x8010u);
    render_snapshot(); assert(rendered_screen[1][0]==0); /* OBJ also dims */
    bus_write_u16_slow(0x0400106Cu,0);
    bus_write_u32_slow(0x04001000u,0x00001000u);
    render_snapshot(); assert(rendered_screen[1][0]==0x7fffu); /* display off */
    reset_test();
    bus_write_u8_slow(0x04000240u,0x80u);
    bus_write_u16_slow(0x06800000u,0x801Fu);
    bus_write_u32_slow(0x04000000u,0x00020000u);
    render_snapshot(); assert(rendered_screen[0][0]==31u);
    bus_write_u16_slow(0x0400006Cu,0x8010u);
    render_snapshot(); assert(rendered_screen[0][0]==0);
    display_tick(192u*2130u);
    assert(!rom_image_ready); /* Solid black is not evidence of an image. */
    bus_write_u16_slow(0x0400006Cu,0);
    display_tick((263u+192u)*2130u);
    assert(rom_image_ready && rom_image_engine==0);
    bus_write_u16_slow(0x06800000u,0x83E0u);
    display_tick((526u+192u)*2130u);
    assert(rendered_screen[0][0]==0x03e0u && !rom_capture_done); /* let startup develop */
    display_tick((263u*17u+192u)*2130u);
    assert(rom_capture_done);
    bus_write_u16_slow(0x06800000u,0xFC00u);
    display_tick((263u*18u+192u)*2130u);
    assert(rendered_screen[0][0]==0x03e0u); /* freeze only after the bounded continuation */
    assert(!faults);
    puts("ROM_SCANOUT_TEST PASS: tiled palette/transparency/flip, sub-engine affine direct bitmap, signed reference, LCDC and master brightness");
    return 0;
}

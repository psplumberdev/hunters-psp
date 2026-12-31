#ifndef PROBE_HOST_TEST
#define PROBE_HOST_TEST
#endif
#define main startup_main
#include "main.c"
#undef main
#include <assert.h>

static void command(unsigned cmd,uint32_t value) {
    bus_write_u32_slow(0x04000400u+cmd*4u,value);
}
static void texel16(unsigned offset,unsigned value) {
    vram[offset]=value; vram[offset+1]=value>>8;
}
static void palette16(unsigned offset,unsigned value) { texel16(0x80000u+offset,value); }
static unsigned sample(unsigned format,int s,int t,unsigned expected_alpha) {
    command(0x2A,(gx3d_tex_param&~(7u<<26))|(format<<26));
    vram_texture_begin(); /* the rasterizer refreshes the bank map once per triangle */
    unsigned alpha=99; unsigned color=gx3d_sample_texture(s,t,&alpha);
    assert(alpha==expected_alpha);
    return color;
}
static void vertex(int x,int y,int s,int t) {
    command(0x22,(uint16_t)s|((uint32_t)(uint16_t)t<<16));
    command(0x23,(uint16_t)x|((uint32_t)(uint16_t)y<<16)); command(0x23,0);
}

int main(void) {
    reset_test(); CurCPU=NDS_ARM9;
    /* Upload through CPU-visible LCDC, then remap to the texture bus. */
    bus_write_u8_slow(0x04000240u,0x80);
    bus_write_u16_slow(0x06800000u,0x801f);
    bus_write_u8_slow(0x04000240u,0x83);
    bus_write_u8_slow(0x04000244u,0x83);
    assert(vram_read(0x06800000u,2)==0);
    assert(vram_texture_read(0,2,0)==0x801f);
    assert(sample(7,0,0,31)==31);
    texel16(2,0x03e0); assert(sample(7,16,0,0)==0x3e0);
    /* All slots, overlapping bank OR, and F/G palette offsets. */
    vram_control[1]=0x9b; vram[0x20000]=0x55;
    assert(vram_texture_read(0x60000,1,0)==0x55);
    vram_control[1]=0x83; assert(vram_texture_read(0,1,0)==0x5f);
    vram_control[1]=0;
    vram_control[5]=0x93; vram[0x90000]=0xab;
    assert(vram_texture_read(0x10000,1,1)==0xab);
    vram_control[5]=0;
    /* Palette base units differ for 2-bit indexed textures. */
    command(0x2B,1); vram[0]=0xe4;
    palette16(8,31); palette16(10,0x3e0); palette16(12,0x7c00); palette16(14,0x7fff);
    assert(sample(2,0,0,31)==31 && sample(2,16,0,31)==0x3e0);
    assert(sample(2,32,0,31)==0x7c00 && sample(2,48,0,31)==0x7fff);
    command(0x2A,(2u<<26)|(1u<<29)); assert(sample(2,0,0,0)==31);
    command(0x2A,0); palette16(18,0x03e0); palette16(20,0x7c00);
    vram[0]=0x21; assert(sample(3,0,0,31)==0x3e0 && sample(3,16,0,31)==0x7c00);
    vram[0]=2; assert(sample(4,0,0,31)==0x7c00);
    vram[0]=0xa1; assert(sample(1,0,0,22)==0x3e0);
    vram[0]=0x89; assert(sample(6,0,0,17)==0x3e0);
    /* Compressed block: explicit, average, transparent and 5:3/3:5 modes.
       Metadata is in slot 1; palette entries are independently chosen. */
    command(0x2B,0); vram_control[1]=0x8b; texel16(0,0x00e4);
    palette16(0,31); palette16(2,0x7c00); palette16(4,0x3e0); palette16(6,0x7fff);
    texel16(0x20000,0); assert(sample(5,32,0,31)==0x3e0); sample(5,48,0,0);
    texel16(0x20000,0x4000); assert(sample(5,32,0,31)==(15u|(15u<<10)));
    texel16(0x20000,0x8000); assert(sample(5,48,0,31)==0x7fff);
    texel16(0x20000,0xc000);
    assert(sample(5,32,0,31)==(19u|(11u<<10)));
    assert(sample(5,48,0,31)==(11u|(19u<<10)));
    /* Slot 2 compressed data pairs with the upper half of slot 1. */
    vram_control[2]=0x93; texel16(0x40000,0x00e4); texel16(0x30000,0x8000);
    command(0x2A,(5u<<26)|0x8000u); assert(sample(5,48,0,31)==0x7fff);
    /* Repeat/flip uses signed coordinates, including the negative tile. */
    assert(gx3d_texture_axis(-16,8,0,0)==0);
    assert(gx3d_texture_axis(128,8,0,0)==7);
    assert(gx3d_texture_axis(-16,8,1,0)==7);
    assert(gx3d_texture_axis(-16,8,1,1)==0);
    assert(gx3d_texture_axis(128,8,1,1)==7);
    /* Q4 matrix transform, vertex-generated and normal-generated UVs. */
    command(0x10,3); command(0x15,0);
    command(0x2A,1u<<30); command(0x22,48u<<16|32u);
    assert(gx3d_tex_coord[0]==32 && gx3d_tex_coord[1]==48);
    gx3d_texture[12]=65536; command(0x22,0); assert(gx3d_tex_coord[0]==16);
    command(0x2A,3u<<30); command(0x22,0);
    Gx3dVertex generated=gx3d_vertex(4096,2048,0);
    assert(generated.s==16 && generated.t==8);
    command(0x2A,2u<<30); command(0x21,256);
    assert(gx3d_tex_coord[0]==8 && gx3d_tex_coord[1]==0);
    /* Material default color and emission must replace stale COLOR. */
    command(0x30,0x83e0); assert(gx3d_color==0x3e0);
    command(0x31,0x001fu<<16); command(0x21,0); assert(gx3d_color==31);
    /* Directional matrix ignores SCALE in mode 2; mode 1 stack operations
       still save/restore both position and direction. */
    command(0x10,2); command(0x15,0);
    command(0x1B,8192); command(0x1B,8192); command(0x1B,8192);
    assert(gx3d_position[0]==8192 && gx3d_direction[0]==4096);
    command(0x10,1); command(0x13,3); gx3d_direction[0]=123;
    command(0x14,3); assert(gx3d_direction[0]==4096);
    command(0x29,0x1f00c1); command(0x40,0);
    command(0x30,16); command(0x31,0); command(0x33,16);
    command(0x32,512); command(0x21,256); assert(gx3d_color==4);

    /* Executable bus -> texture upload -> commands -> rasterizer -> BG0
       compositor. Expected checkerboard colors are independent fixed values. */
    reset_test(); CurCPU=NDS_ARM9;
    bus_write_u8_slow(0x04000240,0x80); bus_write_u8_slow(0x04000244,0x80);
    bus_write_u32_slow(0x06880000,0x03e0001f);
    for(unsigned y=0;y<8;y++) for(unsigned x=0;x<8;x+=2) {
        unsigned index=((x/2u+y/2u)&1u);
        bus_write_u16_slow(0x06800000+y*8+x,index|(index<<8));
    }
    bus_write_u8_slow(0x04000240,0x83); bus_write_u8_slow(0x04000244,0x83);
    bus_write_u16_slow(0x04000060,1);
    assert(bus_read_u32_slow(0x04000060)==1);
    command(0x2A,4u<<26); command(0x20,0x7fff); command(0x29,0x1f00c0); command(0x40,1);
    vertex(-2048,2048,0,0); vertex(2048,2048,128,0);
    vertex(2048,-2048,128,128); vertex(-2048,-2048,0,128);
    command(0x41,0); command(0x50,0); gx3d_vblank();
    assert(gx3d_pixel(72,54)==0x801f && gx3d_pixel(104,54)==0x83e0);
    bus_write_u32_slow(0x04000000,0x10108); render_snapshot();
    assert(rendered_screen[0][54*256+72]==31 && rendered_screen[0][54*256+104]==0x3e0);
    assert(!faults && gx3d_unknown_count==0);
    assert(render_dump("build/gx3d-texture-screens.ppm"));

    command(0x2A,(4u<<26)|(1u<<29)); command(0x40,1);
    vertex(-2048,2048,0,0); vertex(2048,2048,128,0);
    vertex(2048,-2048,128,128); vertex(-2048,-2048,0,128);
    assert(gx3d_depth[54*256+72]==0xffffffffu); /* alpha zero cannot occlude */
    command(0x50,0); gx3d_vblank();
    assert(gx3d_pixel(72,54)==0 && gx3d_pixel(104,54)==0x83e0);

    /* Perspective color interpolation: equal screen barycentrics, unequal W.
       At (128,96) the normalized weights are 1/4,1/4,1/2, not flat red. */
    gx3d_reset();
    Gx3dVertex a={-2048,-2048,0,4096,31,0,0};
    Gx3dVertex b={2048,-2048,0,4096,0x3e0,0,0};
    Gx3dVertex c={0,4096,0,8192,0x7c00,0,0};
    gx3d_draw_triangle(a,b,c); gx3d_swap(); gx3d_vblank();
    /* screen weights (1/4,1/4,1/2) become equal after dividing by W */
    assert(gx3d_pixel(128,96)==(0x8000u|10u|(10u<<5)|(10u<<10)));
    /* Blending into an opaque destination may raise output alpha to 31,
       but must not accidentally enable translucent polygon depth writes. */
    gx3d_reset(); gx3d_disp_control=8; gx3d_polygon_attr=0x1f00c0;
    a.color=b.color=c.color=0x7c00; a.z=b.z=1024; c.z=2048;
    gx3d_draw_triangle(a,b,c);
    unsigned old_depth=gx3d_depth[96*256+128];
    gx3d_polygon_attr=0x0f00c0;
    a.color=b.color=c.color=31; a.z=b.z=c.z=0;
    gx3d_draw_triangle(a,b,c);
    assert(gx3d_depth[96*256+128]==old_depth);
    assert(gx3d_frame[96*256+128]==(15u|(15u<<10)));
    gx3d_polygon_attr=0x1f00c0;
    a.color=b.color=c.color=0x3e0; a.z=b.z=512; c.z=1024;
    gx3d_draw_triangle(a,b,c); gx3d_swap(); gx3d_vblank();
    assert(gx3d_pixel(128,96)==0x83e0);
    puts("GX3D_TEXTURE PASS: VRAM routing, seven formats, compressed modes, alpha, UV transforms, lighting, perspective colors and MMIO checkerboard");
    return 0;
}

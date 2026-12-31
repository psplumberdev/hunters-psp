/* Independent behavior fixtures, not imported emulator implementation code. */
#include <assert.h>
#include <stdio.h>
static unsigned CurCPU;
#define NDS_ARM9 0
#define GX3D_VRAM_READ(address,width,palette) 0u
#include "gx3d_cpu.h"

static const Gx3dVertex front[3]={
    {-2048,-2048,0,4096,31}, {2048,-2048,0,4096,31}, {0,2048,0,4096,31}
};
static uint16_t pictures[4][256*192];
static void save_picture(unsigned slot) {
    gx3d_swap(); gx3d_vblank();
    memcpy(pictures[slot],gx3d_displayed,sizeof(pictures[slot]));
}

int main(void) {
    /* Winding is specified in pre-viewport coordinates; Y inversion must
       not swap POLYGON_ATTR's front(bit7) and back(bit6) meanings. */
    for(unsigned mask=0;mask<4;mask++) for(unsigned reverse=0;reverse<2;reverse++) {
        gx3d_reset(); gx3d_polygon_attr=mask<<6;
        gx3d_draw_triangle(front[0],front[reverse?2:1],front[reverse?1:2]);
        unsigned expected=!!(mask&(reverse?1u:2u));
        assert(gx3d_triangle_count==expected);
    }
    gx3d_reset(); gx3d_polygon_attr=0x80;
    gx3d_draw_triangle(front[0],front[1],front[2]);
    save_picture(0);

    /* Polygon attributes latch at BEGIN, not halfway through a primitive. */
    gx3d_reset(); uint32_t p=0x80;
    gx3d_execute(0x29,&p); p=0; gx3d_execute(0x40,&p);
    gx3d_submit_vertex(front[0]); gx3d_execute(0x29,&p);
    gx3d_submit_vertex(front[1]); gx3d_submit_vertex(front[2]);
    assert(gx3d_triangle_count==1);
    gx3d_execute(0x40,&p);
    gx3d_submit_vertex(front[0]); gx3d_submit_vertex(front[1]); gx3d_submit_vertex(front[2]);
    assert(gx3d_triangle_count==1 && gx3d_reject_cull==1);

    /* Partial near-plane and eye-plane intersections must be clipped,
       not discarded because one vertex has nonpositive W. */
    gx3d_reset(); gx3d_polygon_attr=0x10C0;
    Gx3dVertex a=front[0], b=front[1], c=front[2];
    c.z=-8192; a.color=b.color=c.color=0x03e0;
    gx3d_draw_triangle(a,b,c);
    assert(gx3d_triangle_count>0 && gx3d_reject_clip==0);
    save_picture(1);
    gx3d_reset(); gx3d_polygon_attr=0x10C0;
    c=(Gx3dVertex){0,2048,0,-1024,0x3e0};
    gx3d_draw_triangle(a,b,c);
    assert(gx3d_triangle_count>0 && gx3d_reject_w==0);

    /* A far-plane crossing is hidden unless bit12 enables clipping. */
    gx3d_reset(); gx3d_polygon_attr=0xC0; c=front[2]; c.z=8192;
    gx3d_draw_triangle(front[0],front[1],c);
    assert(gx3d_triangle_count==0 && gx3d_reject_clip==1);
    gx3d_polygon_attr|=0x1000; gx3d_draw_triangle(front[0],front[1],c);
    assert(gx3d_triangle_count>0);

    /* Viewport is not always full-screen. */
    gx3d_reset(); p=0xBF7F6000; gx3d_execute(0x60,&p);
    a=front[0]; b=front[1]; c=front[2]; a.color=b.color=c.color=0x7c00;
    gx3d_draw_triangle(a,b,c); save_picture(2);
    assert(gx3d_pixel(64,48)==0xfc00 && gx3d_pixel(128,96)==0);
    p=0xFF7F0000; gx3d_execute(0x60,&p);
    assert(gx3d_viewport_y==192 && gx3d_viewport_height==0);

    /* Frame publication, depth, coverage, and both budgets are independent
       between frames. New construction must not modify the displayed frame. */
    gx3d_reset(); gx3d_draw_triangle(front[0],front[1],front[2]);
    assert(!gx3d_has_frame());
    gx3d_swap(); assert(!gx3d_has_frame());
    gx3d_vblank(); assert(gx3d_pixel(128,96)==0x801f);
    a=front[0]; b=front[1]; c=front[2];
    a.z=b.z=c.z=2048; a.color=b.color=c.color=0x3e0;
    gx3d_draw_triangle(a,b,c);
    assert(gx3d_pixel(128,96)==0x801f);
    save_picture(3); assert(gx3d_pixel(128,96)==0x83e0);
    gx3d_frame_triangles=GX3D_RASTER_TRIANGLE_LIMIT;
    gx3d_draw_triangle(a,b,c); assert(gx3d_budget_hits==1);
    gx3d_swap(); gx3d_vblank(); assert(!gx3d_has_frame());
    assert(gx3d_frame_triangles==0 && gx3d_raster_pixels==0);
    gx3d_draw_triangle(a,b,c); gx3d_swap(); gx3d_vblank();
    assert(gx3d_pixel(128,96)==0x83e0);

    FILE *f=fopen("build/gx3d-regression.ppm","wb"); assert(f);
    fprintf(f,"P6\n512 384\n255\n");
    for(unsigned y=0;y<384;y++) for(unsigned x=0;x<512;x++) {
        uint16_t color=pictures[(y/192)*2+x/256][(y%192)*256+x%256];
        uint8_t rgb[3];
        for(unsigned i=0;i<3;i++) { unsigned v=(color>>(i*5))&31; rgb[i]=(v<<3)|(v>>2); }
        assert(fwrite(rgb,1,3,f)==3);
    }
    assert(!fclose(f));
    puts("GX3D_REGRESSION PASS: winding masks, attribute latch, clipping, viewport, VBlank, depth and frame budgets");
    return 0;
}

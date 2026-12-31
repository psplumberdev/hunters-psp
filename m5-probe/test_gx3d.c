#ifndef PROBE_HOST_TEST
#define PROBE_HOST_TEST
#endif
#define main startup_main
#include "main.c"
#undef main
#include <assert.h>

static void gx_direct(unsigned command, uint32_t value) {
    bus_write_u32_slow(0x04000400u + command * 4u, value);
}

static void test_math_mmio(void) {
    reset_test();
    CurCPU = NDS_ARM9;

    bus_write_u32_slow(0x04000280u, 0); /* signed 32/32 */
    bus_write_u32_slow(0x04000290u, 84);
    bus_write_u32_slow(0x04000298u, 7);
    assert(bus_read_u32_slow(0x040002A0u) == 12u);
    assert(bus_read_u32_slow(0x040002A8u) == 0u);
    assert((bus_read_u32_slow(0x04000280u) & 0x4000u) == 0);

    bus_write_u32_slow(0x04000290u, (uint32_t)-3);
    bus_write_u32_slow(0x04000298u, 0);
    assert(bus_read_u32_slow(0x040002A0u) == 1u);
    assert(bus_read_u32_slow(0x040002A4u) == 0xFFFFFFFFu);
    assert((bus_read_u32_slow(0x04000280u) & 0x4000u) != 0);

    bus_write_u32_slow(0x04000280u, 1); /* signed 64/32 */
    bus_write_u32_slow(0x04000290u, 0);
    bus_write_u32_slow(0x04000294u, 1);
    bus_write_u32_slow(0x04000298u, 2);
    assert(bus_read_u32_slow(0x040002A0u) == 0x80000000u);
    assert(bus_read_u32_slow(0x040002A4u) == 0u);

    bus_write_u32_slow(0x040002B0u, 0); /* 16-bit square root */
    bus_write_u32_slow(0x040002B8u, 144);
    assert(bus_read_u32_slow(0x040002B4u) == 12u);
}

static void test_matrix_and_viewport(void) {
    int32_t m[16], input[16], translation[16];
    uint32_t identity3[9] = {
        GX3D_Q12, 0, 0, 0, GX3D_Q12, 0, 0, 0, GX3D_Q12
    };
    uint32_t viewport = (191u << 24) | (127u << 16) | (96u << 8);

    reset_test();
    gx3d_identity(m);
    m[0] = GX3D_Q12 * 2;
    gx3d_identity(translation);
    translation[12] = GX3D_Q12;
    gx3d_matrix_mul(m, m, (const uint32_t *)translation);
    assert(m[12] == GX3D_Q12 * 2);

    gx3d_identity(input);
    gx3d_matrix_mul_3x3(input, identity3);
    assert(input[12] == 0 && input[13] == 0 && input[14] == 0);
    int32_t x=0, y=0, z=0, w=GX3D_Q12 * 2;
    gx3d_apply_matrix(input, &x, &y, &z, &w);
    assert(w == GX3D_Q12 * 2);
    assert(input[15] == GX3D_Q12);
    assert(!faults);

    gx3d_execute(0x60, &viewport);
    assert(gx3d_viewport_x == 0 && gx3d_viewport_y == 0);
    assert(gx3d_viewport_width == 128 && gx3d_viewport_height == 96);
}

static void test_fifo_clipping_and_culling(void) {
    Gx3dVertex visible[3] = {
        {-1024, -1024, 0, GX3D_Q12, 0x001F},
        {0, 1024, 0, GX3D_Q12, 0x001F},
        {1024, -1024, 0, GX3D_Q12, 0x001F}
    };

    reset_test();
    CurCPU = NDS_ARM9;
    bus_write_u32_slow(0x04000404u, 0x20u); /* FIFO alias: COLOR */
    bus_write_u32_slow(0x04000408u, 0x003Fu);
    assert(gx3d_command_count == 1u && gx3d_color == 0x003Fu);

    gx3d_polygon_attr = 0xC0u;
    gx3d_draw_triangle(visible[0], visible[1], visible[2]);
    assert(gx3d_triangle_count == 1u && !gx3d_has_frame());
    gx3d_swap(); gx3d_vblank();
    assert(gx3d_has_frame());

    reset_test();
    gx3d_polygon_attr = 0xC0u;
    gx3d_in_begin = 1;
    gx3d_primitive = 2; /* triangle strip: winding alternates */
    gx3d_submit_vertex(visible[0]);
    gx3d_submit_vertex(visible[1]);
    gx3d_submit_vertex(visible[2]);
    gx3d_submit_vertex((Gx3dVertex){1024, 1024, 0, GX3D_Q12, 0x001F});
    assert(gx3d_triangle_attempts == 2u && gx3d_triangle_count == 2u);

    reset_test();
    gx3d_polygon_attr = 0xC0u;
    Gx3dVertex outside = {0, 0, GX3D_Q12 * 2, GX3D_Q12, 0x001F};
    gx3d_draw_triangle(outside, outside, outside);
    assert(gx3d_triangle_count == 0u && gx3d_reject_clip == 1u);

    reset_test();
    gx3d_polygon_attr = 0x80u; /* front-only: this ordering is back-facing */
    gx3d_draw_triangle(visible[0], visible[1], visible[2]);
    assert(gx3d_triangle_count == 0u && gx3d_reject_cull == 1u);
}

int main(void) {
    test_math_mmio();
    test_matrix_and_viewport();
    test_fifo_clipping_and_culling();

    reset_test();
    CurCPU = 0;
    g_nds_active = NDS_ARM9;

    gx_direct(0x20, 0x001Fu); /* COLOR: red */
    gx_direct(0x40, 0);       /* BEGIN_TRIANGLES */
    gx_direct(0x23, ((uint32_t)(uint16_t)-1024 << 16) | (uint16_t)-1024);
    gx_direct(0x23, 0);
    gx_direct(0x23, ((uint32_t)(uint16_t)-1024 << 16) | 1024u);
    gx_direct(0x23, 0);
    gx_direct(0x23, ((uint32_t)(uint16_t)1024 << 16));
    gx_direct(0x23, 0);
    gx_direct(0x41, 0);       /* END */
    gx_direct(0x50, 0);       /* SWAP: only completed geometry is displayed */
    gx3d_vblank();

    bus_write_u32_slow(0x04000000u, 0x00010108u); /* mode 1, BG0 3D */
    render_snapshot();
    assert(!faults);
    assert(gx3d_command_count == 7u && gx3d_vertex_count == 3u);
    assert(gx3d_triangle_count == 1u);
    assert(gx3d_has_frame());
    assert(gx3d_pixel(128, 96) == (uint16_t)(0x8000u | 0x001Fu));
    assert(!(render_unsupported[0] & 8u));
    assert(rendered_screen[0][96u * 256u + 128u] == 0x001Fu);
    assert(render_dump("build/gx3d-fixture-screens.ppm"));
    puts("GX3D_CPU PASS: direct commands, fixed-point triangle transform, depth and BG0 compositor");
    return 0;
}

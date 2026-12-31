#ifndef PROF_BEGIN
#define PROF_BEGIN() do{}while(0)
#define PROF_END(k) do{}while(0)
#endif
/* Small CPU-side Nintendo DS geometry path.
 *
 * This is deliberately bounded: it handles the command and matrix subset
 * needed to turn a captured BG0 3D stream into a native 256x192 frame. The
 * PSP GU can replace the final triangle loop later, but command ownership,
 * fixed-point transforms and guest-visible register routing stay here.
 */
#ifndef MPH_M5_GX3D_CPU_H
#define MPH_M5_GX3D_CPU_H

#include <stdint.h>
#include <string.h>
#include <limits.h>
#include <stdlib.h>

#define GX3D_WIDTH 256u
#define GX3D_HEIGHT 192u
#define GX3D_Q12 4096
/* DS polygon RAM holds 2048 polygons a frame; quads split in two and clipped
   polygons become fans, so 8192 triangles covers any frame the DS can draw.
   It was 512, which dropped room geometry in gameplay (V48B hardware). */
#define GX3D_RASTER_TRIANGLE_LIMIT 8192u
#define GX3D_RASTER_PIXEL_LIMIT 1000000u

typedef struct {
    int32_t x, y, z, w;
    uint16_t color;
    int32_t s, t; /* signed Q4 texture coordinates */
} Gx3dVertex;

static uint16_t gx3d_frame[GX3D_WIDTH * GX3D_HEIGHT];
static uint32_t gx3d_depth[GX3D_WIDTH * GX3D_HEIGHT];
static uint8_t gx3d_covered[GX3D_WIDTH * GX3D_HEIGHT];
/* 0..63 are valid translucent IDs, 255 means no translucent predecessor. */
static uint8_t gx3d_translucent_id[GX3D_WIDTH * GX3D_HEIGHT];
static unsigned gx3d_alpha_ref, gx3d_alpha_rejected, gx3d_id_rejected;
/* Separate construction, completed, and displayed frames. Geometry executes
   synchronously here; FIFO stall timing is still approximate. Publication
   occurs only at VBlank, and an unswapped partial frame is never displayed. */
static uint16_t gx3d_completed[GX3D_WIDTH * GX3D_HEIGHT];
static uint16_t gx3d_displayed[GX3D_WIDTH * GX3D_HEIGHT];
static uint8_t gx3d_completed_alpha[GX3D_WIDTH * GX3D_HEIGHT];
static uint8_t gx3d_displayed_alpha[GX3D_WIDTH * GX3D_HEIGHT];
static unsigned gx3d_swap_pending, gx3d_publish_count, gx3d_frame_triangles;
static unsigned gx3d_budget_hits, gx3d_frame_over_budget;
static int32_t gx3d_projection[16], gx3d_position[16], gx3d_texture[16];
/* Clip matrix = projection * position, rebuilt only after a matrix command
   (as the DS does). One multiply per vertex, with the hardware's rounding. */
static int32_t gx3d_clip_cache[16]; static int gx3d_clip_dirty=1;
static int32_t gx3d_projection_stack[16], gx3d_position_stack[32][16], gx3d_texture_stack[16];
static unsigned gx3d_projection_stack_pointer, gx3d_position_stack_pointer;
static int32_t *gx3d_current_matrix;
static unsigned gx3d_matrix_mode;
static uint32_t gx3d_command_count, gx3d_fifo_words, gx3d_parameter_count;
static uint32_t gx3d_vertex_count, gx3d_triangle_count, gx3d_unknown_count;
static uint32_t gx3d_raster_pixels;
/* PSP single-screen view: -1 = both screens shown (host, default). 0 = only
   the upper screen, 1 = only the touch screen is shown. A 3D frame built now
   is displayed with engine A where it was at the previous swap (constant
   POWCNT, or dual-screen 3D flipping every frame), so frames that will only
   reach the hidden screen are not rasterized. Raster output reaches the game
   only through display capture; with a steady flip the capture lands on the
   same (hidden) screen, without one it may feed the shown screen, so then
   frames are skipped only while capture is idle. */
static int gx3d_view_only=-1;
static unsigned gx3d_skip_build, gx3d_swap_power=2u, gx3d_flips, gx3d_capture_recent;
static unsigned gx3d_skipped_frames, gx3d_capture_skipped;
static uint32_t gx3d_triangle_attempts, gx3d_reject_w, gx3d_reject_area;
static uint32_t gx3d_reject_clip, gx3d_reject_cull;
static uint32_t gx3d_command_hist[256];
static uint32_t gx3d_pending_command, gx3d_pending_params, gx3d_pending_index;
static uint32_t gx3d_params[32];
static uint32_t gx3d_fifo_command_word, gx3d_fifo_commands;
static uint32_t gx3d_fifo_param_count, gx3d_fifo_total_params;
static uint32_t gx3d_fifo_params[32];
static unsigned gx3d_primitive, gx3d_in_begin;
static uint16_t gx3d_color;
static uint32_t gx3d_polygon_attr;
static uint32_t gx3d_next_polygon_attr;
static int32_t gx3d_viewport_x, gx3d_viewport_y, gx3d_viewport_width, gx3d_viewport_height;
static uint32_t gx3d_swap_count;
static Gx3dVertex gx3d_vertices[4];
static unsigned gx3d_vertex_slot;
static int32_t gx3d_current_vertex[3];
/* BOX_TEST / POS_TEST / VEC_TEST results (GXSTAT bit 1, 0x04000620..637).
   Hunters culls room geometry with BOX_TEST: without it every box read as
   off screen and most of each room was never submitted (V48B hardware). */
static unsigned gx3d_box_result;
#ifdef PROBE_HOST_TEST
static uint32_t gx3d_trace_ring[64]; static unsigned gx3d_trace_pos;
static void gx3d_trace(uint32_t tag_value) { gx3d_trace_ring[gx3d_trace_pos++&63u]=tag_value; }
#endif
static int32_t gx3d_pos_result[4];
static int16_t gx3d_vec_result[3];
static uint32_t gx3d_tex_param, gx3d_palette_base;
static int32_t gx3d_tex_raw[2], gx3d_tex_coord[2];
static int32_t gx3d_direction[16], gx3d_direction_stack[32][16];
static int32_t gx3d_light[4][3]; /* Q9, transformed when LIGHT_VECTOR arrives */
static uint16_t gx3d_light_color[4], gx3d_diffuse, gx3d_ambient, gx3d_specular, gx3d_emission;
static uint8_t gx3d_shininess[128];
static unsigned gx3d_shininess_enabled;
static uint16_t gx3d_disp_control;
static unsigned gx3d_texture_samples[8], gx3d_transparent_samples, gx3d_lit_vertices;
static unsigned gx3d_unsupported_modes;

#ifndef GX3D_TEXTURE_BEGIN
#define GX3D_TEXTURE_BEGIN() do{}while(0)
#endif
#include "gx3d_texture.h"
#ifdef M5_GE3D
#include "gx3d_ge.h"
#endif

static void gx3d_identity(int32_t *m) {
    memset(m, 0, 16 * sizeof(*m));
    m[0] = m[5] = m[10] = m[15] = GX3D_Q12;
}

/* Word copies: psp-gcc makes memcpy a call into newlib's byte-careful copy. */
static void gx3d_matrix_copy(int32_t *dst, const int32_t *src) {
    for (unsigned i = 0; i < 16u; ++i) dst[i] = src[i];
}

static void gx3d_matrix_mul(int32_t *out, const int32_t *a, const uint32_t *b) {
    int32_t result[16];
    /* The DS stores matrices column-major and composes the current matrix
       with the incoming matrix: current = current * incoming. */
    for (unsigned r = 0; r < 4; ++r) for (unsigned c = 0; c < 4; ++c) {
        int64_t sum = 0;
        for (unsigned k = 0; k < 4; ++k)
            sum += (int64_t)a[k * 4u + r] * (int32_t)b[c * 4u + k];
        result[c * 4u + r] = (int32_t)(sum >> 12);
    }
    gx3d_matrix_copy(out, result);
}

static void gx3d_matrix_load_4x3(int32_t *m, const uint32_t *p) {
    m[0] = (int32_t)p[0];  m[1] = (int32_t)p[1];  m[2] = (int32_t)p[2];  m[3] = 0;
    m[4] = (int32_t)p[3];  m[5] = (int32_t)p[4];  m[6] = (int32_t)p[5];  m[7] = 0;
    m[8] = (int32_t)p[6];  m[9] = (int32_t)p[7];  m[10] = (int32_t)p[8]; m[11] = 0;
    m[12] = (int32_t)p[9]; m[13] = (int32_t)p[10]; m[14] = (int32_t)p[11]; m[15] = GX3D_Q12;
}

static void gx3d_matrix_mul_4x3(int32_t *m, const uint32_t *p) {
    int32_t tmp[16];
    gx3d_matrix_copy(tmp, m);
    m[0] = (int32_t)(((int64_t)(int32_t)p[0] * tmp[0] + (int64_t)(int32_t)p[1] * tmp[4] + (int64_t)(int32_t)p[2] * tmp[8]) >> 12);
    m[1] = (int32_t)(((int64_t)(int32_t)p[0] * tmp[1] + (int64_t)(int32_t)p[1] * tmp[5] + (int64_t)(int32_t)p[2] * tmp[9]) >> 12);
    m[2] = (int32_t)(((int64_t)(int32_t)p[0] * tmp[2] + (int64_t)(int32_t)p[1] * tmp[6] + (int64_t)(int32_t)p[2] * tmp[10]) >> 12);
    m[3] = (int32_t)(((int64_t)(int32_t)p[0] * tmp[3] + (int64_t)(int32_t)p[1] * tmp[7] + (int64_t)(int32_t)p[2] * tmp[11]) >> 12);
    m[4] = (int32_t)(((int64_t)(int32_t)p[3] * tmp[0] + (int64_t)(int32_t)p[4] * tmp[4] + (int64_t)(int32_t)p[5] * tmp[8]) >> 12);
    m[5] = (int32_t)(((int64_t)(int32_t)p[3] * tmp[1] + (int64_t)(int32_t)p[4] * tmp[5] + (int64_t)(int32_t)p[5] * tmp[9]) >> 12);
    m[6] = (int32_t)(((int64_t)(int32_t)p[3] * tmp[2] + (int64_t)(int32_t)p[4] * tmp[6] + (int64_t)(int32_t)p[5] * tmp[10]) >> 12);
    m[7] = (int32_t)(((int64_t)(int32_t)p[3] * tmp[3] + (int64_t)(int32_t)p[4] * tmp[7] + (int64_t)(int32_t)p[5] * tmp[11]) >> 12);
    m[8] = (int32_t)(((int64_t)(int32_t)p[6] * tmp[0] + (int64_t)(int32_t)p[7] * tmp[4] + (int64_t)(int32_t)p[8] * tmp[8]) >> 12);
    m[9] = (int32_t)(((int64_t)(int32_t)p[6] * tmp[1] + (int64_t)(int32_t)p[7] * tmp[5] + (int64_t)(int32_t)p[8] * tmp[9]) >> 12);
    m[10] = (int32_t)(((int64_t)(int32_t)p[6] * tmp[2] + (int64_t)(int32_t)p[7] * tmp[6] + (int64_t)(int32_t)p[8] * tmp[10]) >> 12);
    m[11] = (int32_t)(((int64_t)(int32_t)p[6] * tmp[3] + (int64_t)(int32_t)p[7] * tmp[7] + (int64_t)(int32_t)p[8] * tmp[11]) >> 12);
    m[12] = (int32_t)(((int64_t)(int32_t)p[9] * tmp[0] + (int64_t)(int32_t)p[10] * tmp[4] + (int64_t)(int32_t)p[11] * tmp[8] + (int64_t)GX3D_Q12 * tmp[12]) >> 12);
    m[13] = (int32_t)(((int64_t)(int32_t)p[9] * tmp[1] + (int64_t)(int32_t)p[10] * tmp[5] + (int64_t)(int32_t)p[11] * tmp[9] + (int64_t)GX3D_Q12 * tmp[13]) >> 12);
    m[14] = (int32_t)(((int64_t)(int32_t)p[9] * tmp[2] + (int64_t)(int32_t)p[10] * tmp[6] + (int64_t)(int32_t)p[11] * tmp[10] + (int64_t)GX3D_Q12 * tmp[14]) >> 12);
    m[15] = (int32_t)(((int64_t)(int32_t)p[9] * tmp[3] + (int64_t)(int32_t)p[10] * tmp[7] + (int64_t)(int32_t)p[11] * tmp[11] + (int64_t)GX3D_Q12 * tmp[15]) >> 12);
}

static void gx3d_matrix_mul_3x3(int32_t *m, const uint32_t *p) {
    int32_t tmp[12];
    for (unsigned i = 0; i < 12u; ++i) tmp[i] = m[i];
    /* A 3x3 multiply updates the basis columns and preserves translation.
       The previous c=3 loop indexed tmp[12..15] past this 3x4 temporary. */
    for (unsigned r = 0; r < 4; ++r) for (unsigned c = 0; c < 3; ++c) {
        int64_t sum = 0;
        for (unsigned k = 0; k < 3; ++k)
            sum += (int64_t)tmp[k * 4u + r] * (int32_t)p[c * 3u + k];
        m[c * 4u + r] = (int32_t)(sum >> 12);
    }
}

static void gx3d_matrix_scale(int32_t *m, const uint32_t *p) {
    for (unsigned i = 0; i < 4; ++i) {
        m[i] = (int32_t)(((int64_t)(int32_t)p[0] * m[i]) >> 12);
        m[4u + i] = (int32_t)(((int64_t)(int32_t)p[1] * m[4u + i]) >> 12);
        m[8u + i] = (int32_t)(((int64_t)(int32_t)p[2] * m[8u + i]) >> 12);
    }
}

static void gx3d_matrix_translate(int32_t *m, const uint32_t *p) {
    m[12] = (int32_t)((uint32_t)m[12] + (uint32_t)(int32_t)(((int64_t)(int32_t)p[0] * m[0] + (int64_t)(int32_t)p[1] * m[4] + (int64_t)(int32_t)p[2] * m[8]) >> 12));
    m[13] = (int32_t)((uint32_t)m[13] + (uint32_t)(int32_t)(((int64_t)(int32_t)p[0] * m[1] + (int64_t)(int32_t)p[1] * m[5] + (int64_t)(int32_t)p[2] * m[9]) >> 12));
    m[14] = (int32_t)((uint32_t)m[14] + (uint32_t)(int32_t)(((int64_t)(int32_t)p[0] * m[2] + (int64_t)(int32_t)p[1] * m[6] + (int64_t)(int32_t)p[2] * m[10]) >> 12));
    m[15] = (int32_t)((uint32_t)m[15] + (uint32_t)(int32_t)(((int64_t)(int32_t)p[0] * m[3] + (int64_t)(int32_t)p[1] * m[7] + (int64_t)(int32_t)p[2] * m[11]) >> 12));
}

static void gx3d_apply_matrix(const int32_t *m, int32_t *x, int32_t *y,
                              int32_t *z, int32_t *w) {
    int32_t in[4] = {*x, *y, *z, *w}, out[4];
    for (unsigned r = 0; r < 4; ++r) {
        int64_t sum = 0;
        for (unsigned c = 0; c < 4; ++c)
            sum += (int64_t)m[c * 4u + r] * in[c];
        out[r] = (int32_t)(sum >> 12);
    }
    *x = out[0]; *y = out[1]; *z = out[2]; *w = out[3];
}

static Gx3dVertex gx3d_transform_vertex(Gx3dVertex v) {
    gx3d_apply_matrix(gx3d_position,&v.x,&v.y,&v.z,&v.w);
    gx3d_apply_matrix(gx3d_projection,&v.x,&v.y,&v.z,&v.w);
    return v;
}

static void gx3d_clear(void) {
#ifdef M5_GE3D
    if(gx3d_ge_on) { /* the GE clears its own buffers */
        gx3d_raster_pixels=0; gx3d_frame_triangles=0; gx3d_frame_over_budget=0; return;
    }
#endif
    memset(gx3d_frame, 0, sizeof(gx3d_frame));
    for (unsigned i = 0; i < GX3D_WIDTH * GX3D_HEIGHT; ++i) gx3d_depth[i] = 0xFFFFFFFFu;
    memset(gx3d_covered, 0, sizeof(gx3d_covered));
    memset(gx3d_translucent_id,255,sizeof(gx3d_translucent_id));
    gx3d_raster_pixels = 0;
    gx3d_frame_triangles = 0;
    gx3d_frame_over_budget = 0;
}

static void gx3d_swap(void) {
#ifdef M5_GE3D
    if(gx3d_ge_on) gx3d_ge_swap(); else
#endif
    {
    for(unsigned i=0;i<GX3D_WIDTH*GX3D_HEIGHT;i++)
        gx3d_completed[i]=gx3d_covered[i]?(uint16_t)(0x8000u|gx3d_frame[i]):0;
    memcpy(gx3d_completed_alpha,gx3d_covered,sizeof(gx3d_completed_alpha));
    }
    gx3d_swap_pending=1;
    ++gx3d_swap_count;
    gx3d_clear();
    unsigned power=(video_power>>15)&1u;
    if(gx3d_swap_power<2u) gx3d_flips=power!=gx3d_swap_power?(gx3d_flips<8u?gx3d_flips+1u:8u):0u;
    gx3d_swap_power=power;
    if(gx3d_capture_recent) --gx3d_capture_recent;
    gx3d_skip_build=gx3d_view_only>=0 && power==(unsigned)gx3d_view_only &&
                    (gx3d_flips>=2u || !gx3d_capture_recent);
    gx3d_skipped_frames+=gx3d_skip_build;
}

static void gx3d_vblank(void) {
    if(!gx3d_swap_pending) return;
#ifdef M5_GE3D
    if(gx3d_ge_on) { gx3d_ge_publish(); gx3d_swap_pending=0; ++gx3d_publish_count; return; }
#endif
    memcpy(gx3d_displayed,gx3d_completed,sizeof(gx3d_displayed));
    memcpy(gx3d_displayed_alpha,gx3d_completed_alpha,sizeof(gx3d_displayed_alpha));
    gx3d_swap_pending=0;
    ++gx3d_publish_count;
}

static int gx3d_budget_available(void) {
    if(gx3d_frame_triangles<GX3D_RASTER_TRIANGLE_LIMIT &&
       gx3d_raster_pixels<GX3D_RASTER_PIXEL_LIMIT) return 1;
    if(!gx3d_frame_over_budget) ++gx3d_budget_hits;
    gx3d_frame_over_budget=1;
    return 0;
}

static void gx3d_reset(void) {
    gx3d_identity(gx3d_projection);
    gx3d_identity(gx3d_position);
    gx3d_clip_dirty=1;
    gx3d_identity(gx3d_texture);
    gx3d_identity(gx3d_direction);
    memset(gx3d_direction_stack,0,sizeof(gx3d_direction_stack));
    gx3d_tex_param=gx3d_palette_base=gx3d_disp_control=0;
    gx3d_alpha_ref=gx3d_alpha_rejected=gx3d_id_rejected=0;
    gx3d_tex_raw[0]=gx3d_tex_raw[1]=gx3d_tex_coord[0]=gx3d_tex_coord[1]=0;
    gx3d_diffuse=gx3d_ambient=gx3d_specular=gx3d_emission=0;
    memset(gx3d_light,0,sizeof(gx3d_light));
    memset(gx3d_light_color,0,sizeof(gx3d_light_color));
    memset(gx3d_shininess,0,sizeof(gx3d_shininess));
    memset(gx3d_texture_samples,0,sizeof(gx3d_texture_samples));
    gx3d_shininess_enabled=gx3d_transparent_samples=gx3d_lit_vertices=gx3d_unsupported_modes=0;
    memset(gx3d_projection_stack, 0, sizeof(gx3d_projection_stack));
    memset(gx3d_position_stack, 0, sizeof(gx3d_position_stack));
    memset(gx3d_texture_stack, 0, sizeof(gx3d_texture_stack));
    gx3d_projection_stack_pointer = gx3d_position_stack_pointer = 0;
    gx3d_current_matrix = gx3d_position;
    gx3d_matrix_mode = 1;
    gx3d_command_count = gx3d_fifo_words = gx3d_parameter_count = 0;
    gx3d_vertex_count = gx3d_triangle_count = gx3d_unknown_count = 0;
    gx3d_triangle_attempts = gx3d_reject_w = gx3d_reject_area = gx3d_reject_clip = gx3d_reject_cull = 0;
    memset(gx3d_command_hist, 0, sizeof(gx3d_command_hist));
    gx3d_pending_command = gx3d_pending_params = gx3d_pending_index = 0;
    gx3d_fifo_command_word = gx3d_fifo_commands = 0;
    gx3d_fifo_param_count = gx3d_fifo_total_params = 0;
    gx3d_primitive = gx3d_in_begin = gx3d_vertex_slot = 0;
    gx3d_current_vertex[0] = gx3d_current_vertex[1] = gx3d_current_vertex[2] = 0;
    gx3d_box_result = 0; memset(gx3d_pos_result, 0, sizeof(gx3d_pos_result)); memset(gx3d_vec_result, 0, sizeof(gx3d_vec_result));
    gx3d_color = 0x7FFFu;
    gx3d_polygon_attr = 0xC0u; /* both faces enabled until POLYGON_ATTR arrives */
    gx3d_next_polygon_attr = gx3d_polygon_attr;
    gx3d_viewport_x = 0; gx3d_viewport_y = 0;
    gx3d_viewport_width = GX3D_WIDTH; gx3d_viewport_height = GX3D_HEIGHT;
    gx3d_swap_count = 0;
    gx3d_swap_pending=gx3d_publish_count=gx3d_budget_hits=0;
    memset(gx3d_completed,0,sizeof(gx3d_completed));
    memset(gx3d_displayed,0,sizeof(gx3d_displayed));
    memset(gx3d_completed_alpha,0,sizeof(gx3d_completed_alpha));
    memset(gx3d_displayed_alpha,0,sizeof(gx3d_displayed_alpha));
    gx3d_clear();
}

/* Exact truncating int64 division for quotients known to fit in 31 bits
   (weighted means of vertex values). MIPS32 has no 64-bit divide: libgcc's
   __divdi3 is a slow loop. Estimate with single-precision floats (the PSP
   FPU), then correct with integer multiply/compare until exact. Results are
   identical to the C operator; out-of-range estimates fall back to it. */
static inline float gx3d_u64_to_float(uint64_t v) {
    uint32_t hi=(uint32_t)(v>>32), lo=(uint32_t)v;
    return (float)(int32_t)(hi>>1)*8589934592.0f+(float)(hi&1u)*4294967296.0f+
           (float)(int32_t)(lo>>1)*2.0f+(float)(lo&1u);
}
static inline int64_t gx3d_div(int64_t n,int64_t d) {
    uint64_t un=n<0?0u-(uint64_t)n:(uint64_t)n, ud=d<0?0u-(uint64_t)d:(uint64_t)d;
    if(!(un>>31) && !(ud>>31)) {                 /* both fit: hardware 32-bit */
        uint32_t q32=(uint32_t)un/(uint32_t)ud;
        return ((n<0)!=(d<0))?-(int64_t)q32:(int64_t)q32;
    }
    float qf=gx3d_u64_to_float(un)/gx3d_u64_to_float(ud);
    if(!(qf<2147483000.0f)) return n/d;          /* also catches NaN */
    uint32_t q=(uint32_t)qf;
    uint64_t p=(uint64_t)q*ud;
    while(p>un) { --q; p-=ud; }
    while(un-p>=ud) { ++q; p+=ud; }
    return ((n<0)!=(d<0))?-(int64_t)q:(int64_t)q;
}

static int64_t gx3d_edge(int32_t ax, int32_t ay, int32_t bx, int32_t by,
                         int32_t px, int32_t py) {
    return (int64_t)(px - ax) * (by - ay) - (int64_t)(py - ay) * (bx - ax);
}

static int32_t gx3d_clamp_i32(int32_t v, int32_t lo, int32_t hi) {
    return v < lo ? lo : v > hi ? hi : v;
}

static int gx3d_clip_inside(const Gx3dVertex *v,unsigned axis,unsigned positive) {
    int32_t coord=axis==0?v->x:axis==1?v->y:v->z;
    return positive ? (int64_t)coord<=v->w : (int64_t)coord>=-(int64_t)v->w;
}

static Gx3dVertex gx3d_clip_intersection(Gx3dVertex a,Gx3dVertex b,
                                          unsigned axis,unsigned positive) {
    int32_t ac=axis==0?a.x:axis==1?a.y:a.z;
    int32_t bc=axis==0?b.x:axis==1?b.y:b.z;
    int64_t da=positive?(int64_t)a.w-ac:(int64_t)a.w+ac;
    int64_t db=positive?(int64_t)b.w-bc:(int64_t)b.w+bc;
    int64_t den=da-db;
    Gx3dVertex out=a;
    if(!den) return out;
    /* Both endpoints may span the full signed coordinate range. Compute
       the bounded interpolation fraction first to avoid a signed overflow. */
    uint64_t numerator=(uint64_t)(da<0?-da:da);
    uint64_t denominator=(uint64_t)(den<0?-den:den);
    uint64_t fraction=(numerator<<30)/denominator;
#define CLIP_INTERP(field) out.field=(int32_t)((int64_t)a.field+(((int64_t)b.field-a.field)*(int64_t)fraction)/(1ll<<30))
    CLIP_INTERP(x); CLIP_INTERP(y); CLIP_INTERP(z); CLIP_INTERP(w);
    CLIP_INTERP(s); CLIP_INTERP(t);
#undef CLIP_INTERP
    out.color=0;
    for(unsigned shift=0;shift<15;shift+=5) {
        int64_t first=(a.color>>shift)&31u, last=(b.color>>shift)&31u;
        out.color|=(uint16_t)(first+(last-first)*(int64_t)fraction/(1ll<<30))<<shift;
    }
    if(axis==0) out.x=positive?out.w:-out.w;
    else if(axis==1) out.y=positive?out.w:-out.w;
    else out.z=positive?out.w:-out.w;
    return out;
}

static unsigned gx3d_clip_plane(const Gx3dVertex *in,unsigned count,
                                Gx3dVertex *out,unsigned axis,unsigned positive) {
    if(!count) return 0;
    unsigned result=0;
    Gx3dVertex previous=in[count-1];
    int previous_inside=gx3d_clip_inside(&previous,axis,positive);
    for(unsigned i=0;i<count;i++) {
        Gx3dVertex current=in[i];
        int current_inside=gx3d_clip_inside(&current,axis,positive);
        if(current_inside != previous_inside && result<10u)
            out[result++]=gx3d_clip_intersection(previous,current,axis,positive);
        if(current_inside && result<10u) out[result++]=current;
        previous=current; previous_inside=current_inside;
    }
    return result;
}

static void gx3d_raster_clipped_triangle_ref(Gx3dVertex a,Gx3dVertex b,Gx3dVertex c) {
    if(!gx3d_budget_available()) return;
    if(a.w<=0 || b.w<=0 || c.w<=0) { ++gx3d_reject_w; return; }
    int32_t sx[3],sy[3],sz[3]; Gx3dVertex v[3]={a,b,c};
    uint32_t reciprocal[3];
    unsigned min_w=(unsigned)(a.w<b.w?(a.w<c.w?a.w:c.w):(b.w<c.w?b.w:c.w));
    for(unsigned i=0;i<3;i++) {
        int64_t w=v[i].w;
        sx[i]=gx3d_viewport_x+(int32_t)(((int64_t)(v[i].x+w)*gx3d_viewport_width)/(2*w));
        sy[i]=gx3d_viewport_y+(int32_t)(((w-(int64_t)v[i].y)*gx3d_viewport_height)/(2*w));
        sz[i]=gx3d_clamp_i32((int32_t)(((int64_t)v[i].z*32768)/w)+32768,0,65535);
        /* Normalize inverse W so interpolation products fit signed 64 bits.
           Q20 is a bounded approximation, not the DS's exact edge rounding. */
        reciprocal[i]=(uint32_t)(((uint64_t)min_w<<20)/(unsigned)v[i].w);
        if(!reciprocal[i]) reciprocal[i]=1;
    }
    int64_t area=gx3d_edge(sx[0],sy[0],sx[1],sy[1],sx[2],sy[2]);
    if(!area) { ++gx3d_reject_area; return; }
    int32_t min_x=gx3d_clamp_i32(sx[0]<sx[1]?(sx[0]<sx[2]?sx[0]:sx[2]):(sx[1]<sx[2]?sx[1]:sx[2]),0,255);
    int32_t max_x=gx3d_clamp_i32(sx[0]>sx[1]?(sx[0]>sx[2]?sx[0]:sx[2]):(sx[1]>sx[2]?sx[1]:sx[2]),0,255);
    int32_t min_y=gx3d_clamp_i32(sy[0]<sy[1]?(sy[0]<sy[2]?sy[0]:sy[2]):(sy[1]<sy[2]?sy[1]:sy[2]),0,191);
    int32_t max_y=gx3d_clamp_i32(sy[0]>sy[1]?(sy[0]>sy[2]?sy[0]:sy[2]):(sy[1]>sy[2]?sy[1]:sy[2]),0,191);
    /* Edge functions are linear in x: step them across the row exactly
       instead of recomputing three 64-bit products per pixel. */
    const int64_t step0=sy[2]-sy[1], step1=sy[0]-sy[2], step2=sy[1]-sy[0];
    for(int32_t y=min_y;y<=max_y;y++) {
    int64_t e0=gx3d_edge(sx[1],sy[1],sx[2],sy[2],min_x,y)-step0;
    int64_t e1=gx3d_edge(sx[2],sy[2],sx[0],sy[0],min_x,y)-step1;
    int64_t e2=gx3d_edge(sx[0],sy[0],sx[1],sy[1],min_x,y)-step2;
    for(int32_t x=min_x;x<=max_x;x++) {
        e0+=step0; e1+=step1; e2+=step2;
        if(gx3d_raster_pixels>=GX3D_RASTER_PIXEL_LIMIT ||
           gx3d_frame_triangles>=GX3D_RASTER_TRIANGLE_LIMIT) { gx3d_budget_available(); return; }
        ++gx3d_raster_pixels;
        if((e0<0||e1<0||e2<0)&&(e0>0||e1>0||e2>0)) continue;
        int64_t depth=gx3d_div(e0*sz[0]+e1*sz[1]+e2*sz[2],area);
        if(depth<0) depth=0; if(depth>65535) depth=65535;
        unsigned index=(unsigned)y*GX3D_WIDTH+(unsigned)x;
        if((uint32_t)depth<=gx3d_depth[index]) {
            int64_t weights[3]={e0*reciprocal[0],e1*reciprocal[1],e2*reciprocal[2]};
            int64_t sum=weights[0]+weights[1]+weights[2];
            if(!sum) continue;
            unsigned vertex_color=0;
            /* Weights share one sign inside the triangle, so each channel is a
               weighted mean in 0..31: an exact 5-step search replaces a
               64-bit division (a libgcc call on the PSP). */
            int64_t usum=sum<0?-sum:sum;
            for(unsigned shift=0;shift<15;shift+=5) {
                int64_t color=0;
                for(unsigned k=0;k<3;k++) color+=weights[k]*((v[k].color>>shift)&31u);
                if(sum<0) color=-color;
                unsigned q=0;
                if(color>=0 && color<usum*32) {
                    for(int b=4;b>=0;b--) { int64_t t=usum<<b; if(color>=t) { color-=t; q|=1u<<b; } }
                } else q=(unsigned)gx3d_div(sum<0?-color:color,sum);
                vertex_color|=q<<shift;
            }
            int32_t s=(int32_t)gx3d_div(weights[0]*a.s+weights[1]*b.s+weights[2]*c.s,sum);
            int32_t t=(int32_t)gx3d_div(weights[0]*a.t+weights[1]*b.t+weights[2]*c.t,sum);
            unsigned alpha=(gx3d_polygon_attr>>16)&31u;
            if(!alpha) { alpha=31; gx3d_unsupported_modes|=4u; } /* wireframe coverage */
            uint16_t color=gx3d_shade((uint16_t)vertex_color,s,t,&alpha);
            if(!alpha) { ++gx3d_transparent_samples; continue; }
            if((gx3d_disp_control&4u) && alpha<=gx3d_alpha_ref) {
                ++gx3d_alpha_rejected; continue;
            }
            unsigned write_depth=alpha==31u || (gx3d_polygon_attr&(1u<<11));
            if(alpha<31) {
                unsigned id=(gx3d_polygon_attr>>24)&63u;
                if(gx3d_translucent_id[index]==id) { ++gx3d_id_rejected; continue; }
                gx3d_translucent_id[index]=(uint8_t)id;
                gx3d_unsupported_modes|=2u; /* translucent polygon sorting */
                if((gx3d_disp_control&8u) && gx3d_covered[index]) {
                    color=gx3d_mix32(color,gx3d_frame[index],alpha+1u,31u-alpha);
                    if(alpha<gx3d_covered[index]) alpha=gx3d_covered[index];
                }
            } else gx3d_translucent_id[index]=255;
            if(write_depth) gx3d_depth[index]=(uint32_t)depth;
            gx3d_frame[index]=color;
            gx3d_covered[index]=alpha;
        }
    }
    }
    ++gx3d_triangle_count;
    ++gx3d_frame_triangles;
}

/* Span rasterizer. Produces exactly the reference's results (same pixels,
   depth, colours, texture coordinates and counters) with less work:
   - Edge values are linear along a row and sum to the signed area, so the
     covered pixels form one interval per row, found by integer division.
   - Inside the triangle depth is a weighted mean of the vertex depths, kept
     exact with an incremental quotient and remainder instead of a divide.
   - Perspective numerators and the weight sum are linear in x, so they are
     stepped by addition; the remaining quotients share one float reciprocal
     estimate that is then corrected to the exact truncated result.
   - An attribute equal at all three vertices is that value exactly.
   Triangles that could reach the pixel budget use the reference path. */
static inline float gx3d_u64f(uint64_t v) {
    return (float)(uint32_t)(v>>32)*4294967296.0f+(float)(uint32_t)v;
}
/* trunc(n/d), d!=0, exact; un=|n|, ud=|d|, inv~1/ud. Quotient magnitudes
   here are weighted means of 16-bit values, far below 2^30. */
static inline int32_t gx3d_qdiv(int64_t n,uint64_t ud,int dneg,float inv) {
    uint64_t un=n<0?0u-(uint64_t)n:(uint64_t)n;
    float f=gx3d_u64f(un)*inv;
    uint32_t q;
    if(!(f<1073741824.0f)) { int64_t d=dneg?-(int64_t)ud:(int64_t)ud; return (int32_t)(n/d); }
    q=(uint32_t)f;
    uint64_t prod=(uint64_t)q*ud;
    while(prod>un) { --q; prod-=ud; }
    while(un-prod>=ud) { ++q; prod+=ud; }
    return ((n<0)!=dneg)?-(int32_t)q:(int32_t)q;
}
/* Interval of dx in [0,n] with E+s*dx >= 0, returned via lo/hi (lo>hi when
   empty). |s| is small (screen-space slope), n <= 255. */
static void gx3d_span_nonneg(int64_t E,int64_t s,int32_t n,int32_t *lo,int32_t *hi) {
    *lo=0; *hi=n;
    if(s==0) { if(E<0) *lo=n+1; return; }
    if(s>0) {
        if(E>=0) return;
        int64_t need=-E;                         /* dx >= ceil(need/s) */
        if(need>(int64_t)n*s) { *lo=n+1; return; }
        *lo=(int32_t)(((uint32_t)need+(uint32_t)s-1u)/(uint32_t)s);
    } else {
        if(E<0) { *lo=n+1; return; }
        int64_t ms=-s;                           /* dx <= floor(E/ms) */
        if(E>=(int64_t)n*ms) return;
        *hi=(int32_t)((uint32_t)E/(uint32_t)ms);
    }
}
static uint32_t gx3d_span_errors;
static void gx3d_raster_clipped_triangle(Gx3dVertex a,Gx3dVertex b,Gx3dVertex c) {
#ifdef M5_GE3D
    if(gx3d_ge_on) { gx3d_ge_triangle(&a,&b,&c); return; }
#endif
    if(!gx3d_budget_available()) return;
    if(a.w<=0 || b.w<=0 || c.w<=0) { ++gx3d_reject_w; return; }
    GX3D_TEXTURE_BEGIN();
    int32_t sx[3],sy[3],sz[3]; Gx3dVertex v[3]={a,b,c};
    uint32_t reciprocal[3];
    unsigned min_w=(unsigned)(a.w<b.w?(a.w<c.w?a.w:c.w):(b.w<c.w?b.w:c.w));
    for(unsigned i=0;i<3;i++) {
        int64_t w=v[i].w;
        sx[i]=gx3d_viewport_x+(int32_t)(((int64_t)(v[i].x+w)*gx3d_viewport_width)/(2*w));
        sy[i]=gx3d_viewport_y+(int32_t)(((w-(int64_t)v[i].y)*gx3d_viewport_height)/(2*w));
        sz[i]=gx3d_clamp_i32((int32_t)(((int64_t)v[i].z*32768)/w)+32768,0,65535);
        reciprocal[i]=(uint32_t)(((uint64_t)min_w<<20)/(unsigned)v[i].w);
        if(!reciprocal[i]) reciprocal[i]=1;
    }
    int64_t area=gx3d_edge(sx[0],sy[0],sx[1],sy[1],sx[2],sy[2]);
    if(!area) { ++gx3d_reject_area; return; }
    int32_t min_x=gx3d_clamp_i32(sx[0]<sx[1]?(sx[0]<sx[2]?sx[0]:sx[2]):(sx[1]<sx[2]?sx[1]:sx[2]),0,255);
    int32_t max_x=gx3d_clamp_i32(sx[0]>sx[1]?(sx[0]>sx[2]?sx[0]:sx[2]):(sx[1]>sx[2]?sx[1]:sx[2]),0,255);
    int32_t min_y=gx3d_clamp_i32(sy[0]<sy[1]?(sy[0]<sy[2]?sy[0]:sy[2]):(sy[1]<sy[2]?sy[1]:sy[2]),0,191);
    int32_t max_y=gx3d_clamp_i32(sy[0]>sy[1]?(sy[0]>sy[2]?sy[0]:sy[2]):(sy[1]>sy[2]?sy[1]:sy[2]),0,191);
    uint32_t row_len=(uint32_t)(max_x-min_x+1), box=row_len*(uint32_t)(max_y-min_y+1);
    /* The clamps keep the box non-empty. If the pixel budget could end
       mid-triangle, the reference reproduces exactly where it stops. */
    if((uint64_t)gx3d_raster_pixels+box>GX3D_RASTER_PIXEL_LIMIT) {
        gx3d_raster_clipped_triangle_ref(a,b,c); return;
    }
    const int64_t step[3]={sy[2]-sy[1], sy[0]-sy[2], sy[1]-sy[0]};
    const int sign=area>0?1:-1;
    const int64_t A=area>0?area:-area;
    /* Depth: N' = sign*sum(e_k*sz_k) = q*A + r, 0<=r<A, stepped per pixel. */
    int64_t dN=0; for(unsigned k=0;k<3;k++) dN+=step[k]*sz[k];
    dN*=sign;
    int64_t dq64=dN/A, dr64=dN%A; if(dr64<0) { dr64+=A; --dq64; }
    /* Inside the span q stays in 0..65535 and r below A (at most twice the
       viewport area), so depth steps in 32-bit registers. */
    if(A>=(1ll<<30) || dq64>INT32_MAX/2 || dq64<INT32_MIN/2) { gx3d_raster_clipped_triangle_ref(a,b,c); return; }
    const int32_t dq=(int32_t)dq64, dr=(int32_t)dr64, A32=(int32_t)A;
    /* Perspective sums: W=sum(e_k*rec_k), N_s, N_t, per-channel N_c. */
    int64_t dW=0, dS=0, dT=0, dC[3]={0,0,0};
    int const_s=a.s==b.s&&a.s==c.s, const_t=a.t==b.t&&a.t==c.t;
    int const_color=(a.color&0x7FFFu)==(b.color&0x7FFFu)&&(a.color&0x7FFFu)==(c.color&0x7FFFu);
    int32_t ch[3][3];
    for(unsigned k=0;k<3;k++) for(unsigned j=0;j<3;j++) ch[k][j]=(v[k].color>>(j*5u))&31u;
    for(unsigned k=0;k<3;k++) {
        int64_t wk=step[k]*(int64_t)reciprocal[k];
        dW+=wk; dS+=wk*v[k].s; dT+=wk*v[k].t;
        for(unsigned j=0;j<3;j++) dC[j]+=wk*ch[k][j];
    }
    unsigned alpha_attr=(gx3d_polygon_attr>>16)&31u;
    for(int32_t y=min_y;y<=max_y;y++) {
        int64_t E[3]={gx3d_edge(sx[1],sy[1],sx[2],sy[2],min_x,y),
                      gx3d_edge(sx[2],sy[2],sx[0],sy[0],min_x,y),
                      gx3d_edge(sx[0],sy[0],sx[1],sy[1],min_x,y)};
        gx3d_raster_pixels+=row_len;
        /* Sum of edges is the area, so only one orientation can be inside. */
        int32_t lo=0, hi=(int32_t)row_len-1;
        for(unsigned k=0;k<3;k++) {
            int32_t l,h; gx3d_span_nonneg(sign*E[k],sign*step[k],(int32_t)row_len-1,&l,&h);
            if(l>lo) lo=l;
            if(h<hi) hi=h;
        }
#ifdef PROBE_HOST_TEST
        {
            static int check=-1; if(check<0) check=getenv("M5_RASTER_CHECK")!=NULL;
            if(check) for(int32_t x=0;x<(int32_t)row_len;x++) {
                if(x>=lo && x<=hi) continue;
                int64_t f0=E[0]+step[0]*x, f1=E[1]+step[1]*x, f2=E[2]+step[2]*x;
                if(!((f0<0||f1<0||f2<0)&&(f0>0||f1>0||f2>0))) ++gx3d_span_errors;
            }
        }
#endif
        if(lo>hi) continue;
        int64_t e[3]; for(unsigned k=0;k<3;k++) e[k]=E[k]+step[k]*lo;
        int64_t N=0; for(unsigned k=0;k<3;k++) N+=e[k]*sz[k];
        N*=sign;
        int64_t q64=N/A, r64=N%A; if(r64<0) { r64+=A; --q64; }
        int32_t q=(int32_t)q64, r=(int32_t)r64;
        /* Row-start perspective sums; a pixel k steps on is W0+k*dW etc.,
           the same integers the reference computes, only for pixels that
           pass the depth test. */
        int64_t W0=0, S0=0, T0=0, C0[3]={0,0,0};
        for(unsigned k=0;k<3;k++) {
            int64_t wk=e[k]*(int64_t)reciprocal[k];
            W0+=wk; S0+=wk*v[k].s; T0+=wk*v[k].t;
            for(unsigned j=0;j<3;j++) C0[j]+=wk*ch[k][j];
        }
        unsigned index=(unsigned)y*GX3D_WIDTH+(unsigned)(min_x+lo);
        for(int32_t x=lo;x<=hi;x++,index++) {
            do {
#ifdef PROBE_HOST_TEST
                if((e[0]<0||e[1]<0||e[2]<0)&&(e[0]>0||e[1]>0||e[2]>0)) { ++gx3d_span_errors; break; }
#endif
                int64_t depth=q;
                if(depth<0) depth=0;
                if(depth>65535) depth=65535;
                if(!((uint32_t)depth<=gx3d_depth[index])) break;
                int64_t kx=x-lo, W=W0+kx*dW;
                if(!W) break;
                uint64_t uW=W<0?0u-(uint64_t)W:(uint64_t)W; int wneg=W<0;
                float inv=1.0f/gx3d_u64f(uW);
                unsigned vertex_color;
                if(const_color) vertex_color=a.color&0x7FFFu;
                else vertex_color=(unsigned)gx3d_qdiv(C0[0]+kx*dC[0],uW,wneg,inv)|
                                  ((unsigned)gx3d_qdiv(C0[1]+kx*dC[1],uW,wneg,inv)<<5)|
                                  ((unsigned)gx3d_qdiv(C0[2]+kx*dC[2],uW,wneg,inv)<<10);
                int32_t s=const_s?a.s:gx3d_qdiv(S0+kx*dS,uW,wneg,inv);
                int32_t t=const_t?a.t:gx3d_qdiv(T0+kx*dT,uW,wneg,inv);
                unsigned alpha=alpha_attr;
                if(!alpha) { alpha=31; gx3d_unsupported_modes|=4u; } /* wireframe coverage */
                uint16_t color=gx3d_shade((uint16_t)vertex_color,s,t,&alpha);
                if(!alpha) { ++gx3d_transparent_samples; break; }
                if((gx3d_disp_control&4u) && alpha<=gx3d_alpha_ref) {
                    ++gx3d_alpha_rejected; break;
                }
                unsigned write_depth=alpha==31u || (gx3d_polygon_attr&(1u<<11));
                if(alpha<31) {
                    unsigned id=(gx3d_polygon_attr>>24)&63u;
                    if(gx3d_translucent_id[index]==id) { ++gx3d_id_rejected; break; }
                    gx3d_translucent_id[index]=(uint8_t)id;
                    gx3d_unsupported_modes|=2u; /* translucent polygon sorting */
                    if((gx3d_disp_control&8u) && gx3d_covered[index]) {
                        color=gx3d_mix32(color,gx3d_frame[index],alpha+1u,31u-alpha);
                        if(alpha<gx3d_covered[index]) alpha=gx3d_covered[index];
                    }
                } else gx3d_translucent_id[index]=255;
                if(write_depth) gx3d_depth[index]=(uint32_t)depth;
                gx3d_frame[index]=color;
                gx3d_covered[index]=alpha;
            } while(0);
#ifdef PROBE_HOST_TEST
            e[0]+=step[0]; e[1]+=step[1]; e[2]+=step[2];
#endif
            q+=dq; r+=dr; if(r>=A32) { r-=A32; ++q; }
        }
    }
    ++gx3d_triangle_count;
    ++gx3d_frame_triangles;
}

static int gx3d_facing(const Gx3dVertex *pa,const Gx3dVertex *pb,const Gx3dVertex *pc) {
#define a (*pa)
#define b (*pb)
#define c (*pc)
    /* Homogeneous determinant: positive is counterclockwise/front before
       viewport Y inversion. Avoid dividing by W or rounding to screen pixels.
       Common scaling bounds the triple products to signed 64-bit arithmetic. */
    int64_t p[9]={a.x,a.y,a.w,b.x,b.y,b.w,c.x,c.y,c.w};
    uint64_t largest=0;
    for(unsigned i=0;i<9;i++) {
        uint64_t n=(uint64_t)(p[i]<0?-p[i]:p[i]);
        if(n>largest) largest=n;
    }
    while(largest>(1u<<20)) {
        for(unsigned i=0;i<9;i++) p[i]>>=1;
        largest=(largest+1u)>>1;
    }
    int64_t determinant=p[0]*(p[4]*p[8]-p[5]*p[7])
                       -p[1]*(p[3]*p[8]-p[5]*p[6])
                       +p[2]*(p[3]*p[7]-p[4]*p[6]);
    return determinant>0?1:determinant<0?-1:0;
#undef a
#undef b
#undef c
}

/* Vertices by pointer: the old PSP compiler copies a by-value Gx3dVertex
   with a memcpy call at every call. Nothing here writes the vertices. */
static void gx3d_draw_triangle_body(const Gx3dVertex *pa,const Gx3dVertex *pb,const Gx3dVertex *pc);
static void gx3d_draw_triangle(const Gx3dVertex *a,const Gx3dVertex *b,const Gx3dVertex *c) {
    if(gx3d_skip_build) return;
    PROF_BEGIN(); gx3d_draw_triangle_body(a,b,c); PROF_END(PROF_RASTER);
}
static void gx3d_draw_triangle_body(const Gx3dVertex *pa,const Gx3dVertex *pb,const Gx3dVertex *pc) {
#define a (*pa)
#define b (*pb)
#define c (*pc)
    if (!gx3d_budget_available()) return;
    ++gx3d_triangle_attempts;
    int facing=gx3d_facing(pa,pb,pc);
    if(!(gx3d_polygon_attr&0xC0u) ||
       (facing>0 && !(gx3d_polygon_attr&(1u<<7))) ||
       (facing<0 && !(gx3d_polygon_attr&(1u<<6)))) { ++gx3d_reject_cull; return; }
    if(!(gx3d_polygon_attr&(1u<<12)) && (a.z>a.w || b.z>b.w || c.z>c.w)) {
        ++gx3d_reject_clip; return;
    }
    /* Wholly inside every plane: clipping would return a, b, c unchanged
       and in order. Wholly outside one plane: it would return nothing. */
#define GX3D_OUTCODE(v) ((((int64_t)(v).x>(v).w)<<0)|(((int64_t)(v).x<-(int64_t)(v).w)<<1)| \
                         (((int64_t)(v).y>(v).w)<<2)|(((int64_t)(v).y<-(int64_t)(v).w)<<3)| \
                         (((int64_t)(v).z>(v).w)<<4)|(((int64_t)(v).z<-(int64_t)(v).w)<<5))
    {
        unsigned oa=(unsigned)GX3D_OUTCODE(a), ob=(unsigned)GX3D_OUTCODE(b), oc=(unsigned)GX3D_OUTCODE(c);
        if(!(oa|ob|oc)) {
#ifdef M5_GE3D
            if(gx3d_ge_on) { gx3d_ge_triangle(pa,pb,pc); return; }
#endif
            gx3d_raster_clipped_triangle(a,b,c); return;
        }
        if(oa&ob&oc) { ++gx3d_reject_clip; return; }
    }
#undef GX3D_OUTCODE
    Gx3dVertex input[10]={a,b,c}, temp[10]; unsigned count=3;
    for(int axis=2;axis>=0;axis--) {
        count=gx3d_clip_plane(input,count,temp,axis,1); if(!count) break;
        memcpy(input,temp,count*sizeof(*input));
        count=gx3d_clip_plane(input,count,temp,axis,0); if(!count) break;
        memcpy(input,temp,count*sizeof(*input));
    }
    if(count<3) { ++gx3d_reject_clip; return; }
    for(unsigned i=1;i+1<count;i++) {
#ifdef M5_GE3D
        if(gx3d_ge_on) { gx3d_ge_triangle(&input[0],&input[i],&input[i+1]); continue; }
#endif
        gx3d_raster_clipped_triangle(input[0],input[i],input[i+1]);
    }
#undef a
#undef b
#undef c
}

static Gx3dVertex gx3d_vertex(int32_t x, int32_t y, int32_t z) {
    if((gx3d_tex_param>>30)==3u) gx3d_tex_generate(x,y,z,20);
    Gx3dVertex v = {x, y, z, GX3D_Q12, gx3d_color,gx3d_tex_coord[0],gx3d_tex_coord[1]};
    return v;
}

/* gx3d_submit_vertex(gx3d_vertex(x,y,z)) without the by-value struct copies
   (each a memcpy call on the old PSP compiler): the texture generation runs
   first and always, as gx3d_vertex() did before the in_begin check. */
static __attribute__((noinline)) void gx3d_submit_vertex(int32_t x,int32_t y,int32_t z) {
    if((gx3d_tex_param>>30)==3u) gx3d_tex_generate(x,y,z,20);
    if (!gx3d_in_begin) return;
    Gx3dVertex v;
    v.x=x; v.y=y; v.z=z; v.w=GX3D_Q12; v.color=gx3d_color; v.s=gx3d_tex_coord[0]; v.t=gx3d_tex_coord[1];
    /* DS hardware transforms each vertex as it is accepted. Keeping clip
       coordinates in the primitive buffer prevents later matrix writes from
       retroactively changing earlier vertices. */
    if(gx3d_clip_dirty) { gx3d_matrix_mul(gx3d_clip_cache,gx3d_projection,(const uint32_t *)gx3d_position); gx3d_clip_dirty=0;
#ifdef M5_GE3D
        ++gx3d_clip_gen;
#endif
#ifdef PROBE_HOST_TEST
        { static unsigned long mid, all; ++all; if(gx3d_vertex_slot) ++mid;
          if(!(all%20000ul)) fprintf(stderr,"GX_MIDPRIM matrix_changes=%lu inside_open_primitive=%lu\n",all,mid); }
#endif
    }
#ifdef M5_GE3D
    /* Fast mode, GE on: the GE transforms (see gx3d_xf_vertex). A primitive
       started on one path finishes on it (the flag is taken at BEGIN_VTXS). */
    if(gx3d_xf_prim) { ++gx3d_vertex_count; gx3d_xf_vertex(x,y,z); return; }
#endif
    gx3d_apply_matrix(gx3d_clip_cache,&v.x,&v.y,&v.z,&v.w);
    ++gx3d_vertex_count;
    if (gx3d_primitive == 0) {
        gx3d_vertices[gx3d_vertex_slot++ % 3u] = v;
        if (gx3d_vertex_slot >= 3u) {
            gx3d_draw_triangle(&gx3d_vertices[0],&gx3d_vertices[1],&gx3d_vertices[2]);
            gx3d_vertex_slot = 0;
        }
    } else if (gx3d_primitive == 1) {
        gx3d_vertices[gx3d_vertex_slot++ % 4u] = v;
        if (gx3d_vertex_slot == 4u) {
            gx3d_draw_triangle(&gx3d_vertices[0],&gx3d_vertices[1],&gx3d_vertices[2]);
            gx3d_draw_triangle(&gx3d_vertices[0],&gx3d_vertices[2],&gx3d_vertices[3]);
            gx3d_vertex_slot = 0;
        }
    } else if (gx3d_primitive == 2) {
        if (gx3d_vertex_slot < 2u) gx3d_vertices[gx3d_vertex_slot++] = v;
        else {
            gx3d_vertices[2] = v;
            if(!(gx3d_vertex_slot&1u))
                gx3d_draw_triangle(&gx3d_vertices[0],&gx3d_vertices[1],&gx3d_vertices[2]);
            else
                gx3d_draw_triangle(&gx3d_vertices[1],&gx3d_vertices[0],&gx3d_vertices[2]);
            gx3d_vertices[0] = gx3d_vertices[1]; gx3d_vertices[1] = gx3d_vertices[2];
            ++gx3d_vertex_slot;
        }
    } else if (gx3d_primitive == 3) {
        gx3d_vertices[gx3d_vertex_slot++ & 3u]=v;
        if(gx3d_vertex_slot==4u) {
            gx3d_draw_triangle(&gx3d_vertices[0],&gx3d_vertices[1],&gx3d_vertices[2]);
            gx3d_draw_triangle(&gx3d_vertices[1],&gx3d_vertices[3],&gx3d_vertices[2]);
            gx3d_vertex_slot=2u;
            gx3d_vertices[0]=gx3d_vertices[2]; gx3d_vertices[1]=gx3d_vertices[3];
        }
    }
}

/* Clip matrix = projection after position, rounded once per element as the
   DS (and melonDS UpdateClipMatrix) computes it. */
static void gx3d_clip_matrix(int32_t *clip) {
    gx3d_matrix_mul(clip, gx3d_projection, (const uint32_t *)gx3d_position);
}
static void gx3d_clip_point(const int32_t *clip, int32_t x, int32_t y, int32_t z, int32_t *out) {
    for (unsigned r = 0; r < 4; ++r)
        out[r] = (int32_t)(((int64_t)x * clip[r] + (int64_t)y * clip[4u + r] +
                            (int64_t)z * clip[8u + r] + (int64_t)GX3D_Q12 * clip[12u + r]) >> 12);
}
/* melonDS GPU3D::BoxTest: the box is visible if any of its six faces keeps
   at least one vertex after clipping against the view volume. */
static void gx3d_box_test(const uint32_t *p) {
    int32_t x0 = (int16_t)(p[0] & 0xFFFFu), y0 = (int16_t)(p[0] >> 16), z0 = (int16_t)(p[1] & 0xFFFFu);
    int32_t x1 = (int16_t)(p[1] >> 16), y1 = (int16_t)(p[2] & 0xFFFFu), z1 = (int16_t)(p[2] >> 16);
    x1 = (int16_t)(x1 + x0); y1 = (int16_t)(y1 + y0); z1 = (int16_t)(z1 + z0);
    const int32_t corner[8][3] = {{x0,y0,z0},{x1,y0,z0},{x1,y1,z0},{x0,y1,z0},
                                  {x0,y1,z1},{x0,y0,z1},{x1,y0,z1},{x1,y1,z1}};
    static const unsigned char faces[6][4] = {{0,1,2,3},{4,5,6,7},{0,3,4,5},{1,2,7,6},{0,1,6,5},{2,3,4,7}};
    int32_t clip[16]; Gx3dVertex cube[8];
    gx3d_clip_matrix(clip);
    memset(cube, 0, sizeof(cube));
    for (unsigned i = 0; i < 8; ++i) {
        int32_t o[4]; gx3d_clip_point(clip, corner[i][0], corner[i][1], corner[i][2], o);
        cube[i].x = o[0]; cube[i].y = o[1]; cube[i].z = o[2]; cube[i].w = o[3];
    }
    gx3d_box_result = 0;
    for (unsigned f = 0; f < 6 && !gx3d_box_result; ++f) {
        Gx3dVertex input[10], temp[10]; unsigned count = 4;
        for (unsigned k = 0; k < 4; ++k) input[k] = cube[faces[f][k]];
        for (int axis = 2; axis >= 0 && count; axis--) {
            count = gx3d_clip_plane(input, count, temp, (unsigned)axis, 1); if (!count) break;
            memcpy(input, temp, count * sizeof(*input));
            count = gx3d_clip_plane(input, count, temp, (unsigned)axis, 0); if (!count) break;
            memcpy(input, temp, count * sizeof(*input));
        }
        if (count) gx3d_box_result = 1;
    }
}
static void gx3d_pos_test(void) {
    int32_t clip[16];
    gx3d_clip_matrix(clip);
    gx3d_clip_point(clip, gx3d_current_vertex[0], gx3d_current_vertex[1], gx3d_current_vertex[2], gx3d_pos_result);
}
static void gx3d_vec_test(uint32_t param) {
    int32_t n[3];
    n[0] = (int16_t)((param & 0x000003FFu) << 6) >> 6;
    n[1] = (int16_t)((param & 0x000FFC00u) >> 4) >> 6;
    n[2] = (int16_t)((param & 0x3FF00000u) >> 14) >> 6;
    for (unsigned r = 0; r < 3; ++r) {
        /* 32-bit wrap as on melonDS, then the arithmetic shift. */
        int32_t v = (int32_t)(uint32_t)((int64_t)n[0] * gx3d_direction[r] + (int64_t)n[1] * gx3d_direction[4u + r] +
                                        (int64_t)n[2] * gx3d_direction[8u + r]) >> 9;
        if (v & 0x1000) v |= 0xF000;
        gx3d_vec_result[r] = (int16_t)v;
    }
}

/* The per-vertex commands (most of each frame's commands) run from the
   small inline gx3d_execute() below; this has every case, and the full
   switch's register saves. */
static __attribute__((noinline)) void gx3d_execute_full(uint32_t command, const uint32_t *p) {
    ++gx3d_command_count;
    ++gx3d_command_hist[command & 0xFFu];
    /* Only commands that change the projection or position matrix (not
       MTX_MODE, PUSH or STORE, and not texture-mode ops) stale the clip matrix. */
    if(command>=0x12u && command<=0x1Cu && command!=0x13u && gx3d_matrix_mode!=3u) gx3d_clip_dirty=1;
    switch (command) {
    case 0x00: break; /* FIFO padding/NOP is not an unsupported command. */
    case 0x10: /* MTX_MODE */
    gx3d_matrix_mode = p[0] & 3u;
    gx3d_current_matrix = gx3d_matrix_mode == 0 ? gx3d_projection :
            gx3d_matrix_mode == 3 ? gx3d_texture : gx3d_position;
        break;
    case 0x11: /* MTX_PUSH */
        if (gx3d_matrix_mode == 0) {
            gx3d_matrix_copy(gx3d_projection_stack, gx3d_projection);
            gx3d_projection_stack_pointer = (gx3d_projection_stack_pointer + 1u) & 1u;
        } else if (gx3d_matrix_mode == 3) {
            gx3d_matrix_copy(gx3d_texture_stack, gx3d_texture);
        } else {
            gx3d_matrix_copy(gx3d_position_stack[gx3d_position_stack_pointer & 31u], gx3d_position);
            gx3d_matrix_copy(gx3d_direction_stack[gx3d_position_stack_pointer & 31u], gx3d_direction);
            gx3d_position_stack_pointer = (gx3d_position_stack_pointer + 1u) & 63u;
        }
        break;
    case 0x12: { /* MTX_POP */
        if (gx3d_matrix_mode == 0) {
            gx3d_projection_stack_pointer = (gx3d_projection_stack_pointer - 1u) & 1u;
            gx3d_matrix_copy(gx3d_projection, gx3d_projection_stack);
        } else if (gx3d_matrix_mode == 3) {
            gx3d_matrix_copy(gx3d_texture, gx3d_texture_stack);
        } else {
            int32_t offset = (int32_t)(p[0] << 26) >> 26;
            gx3d_position_stack_pointer = (gx3d_position_stack_pointer - (unsigned)offset) & 63u;
            gx3d_matrix_copy(gx3d_position, gx3d_position_stack[gx3d_position_stack_pointer & 31u]);
            gx3d_matrix_copy(gx3d_direction, gx3d_direction_stack[gx3d_position_stack_pointer & 31u]);
        }
        break;
    }
    case 0x13: /* MTX_STORE */
        if (gx3d_matrix_mode == 0) gx3d_matrix_copy(gx3d_projection_stack, gx3d_projection);
        else if (gx3d_matrix_mode == 3) gx3d_matrix_copy(gx3d_texture_stack, gx3d_texture);
        else { gx3d_matrix_copy(gx3d_position_stack[p[0] & 31u], gx3d_position);
               gx3d_matrix_copy(gx3d_direction_stack[p[0] & 31u], gx3d_direction); }
        break;
    case 0x14: /* MTX_RESTORE */
        if (gx3d_matrix_mode == 0) gx3d_matrix_copy(gx3d_projection, gx3d_projection_stack);
        else if (gx3d_matrix_mode == 3) gx3d_matrix_copy(gx3d_texture, gx3d_texture_stack);
        else { gx3d_matrix_copy(gx3d_position, gx3d_position_stack[p[0] & 31u]);
               gx3d_matrix_copy(gx3d_direction, gx3d_direction_stack[p[0] & 31u]); }
        break;
    case 0x15: gx3d_identity(gx3d_current_matrix); break;
    case 0x16: for (unsigned i = 0; i < 16; ++i) gx3d_current_matrix[i] = (int32_t)p[i]; break;
    case 0x17: gx3d_matrix_load_4x3(gx3d_current_matrix, p); break;
    case 0x18: gx3d_matrix_mul(gx3d_current_matrix, gx3d_current_matrix, p); break;
    case 0x19: gx3d_matrix_mul_4x3(gx3d_current_matrix, p); break;
    case 0x1A: gx3d_matrix_mul_3x3(gx3d_current_matrix, p); break;
    case 0x1B: gx3d_matrix_scale(gx3d_current_matrix, p); break;
    case 0x1C: gx3d_matrix_translate(gx3d_current_matrix, p); break;
    case 0x20: gx3d_color = (uint16_t)(p[0] & 0x7FFFu); break;
    case 0x21: gx3d_normal(p[0]); break;
    case 0x22:
        gx3d_tex_raw[0]=(int16_t)p[0]; gx3d_tex_raw[1]=(int16_t)(p[0]>>16);
        for(unsigned i=0;i<2;i++) {
            int64_t value=gx3d_tex_raw[i];
            if((gx3d_tex_param>>30)==1u)
                value=((int64_t)gx3d_tex_raw[0]*gx3d_texture[i]+(int64_t)gx3d_tex_raw[1]*gx3d_texture[4+i]+
                       gx3d_texture[8+i]+(int64_t)gx3d_texture[12+i])>>12;
            gx3d_tex_coord[i]=(int16_t)value;
        }
        break;
    case 0x23:
        gx3d_current_vertex[0] = (int16_t)(p[0] & 0xFFFFu);
        gx3d_current_vertex[1] = (int16_t)(p[0] >> 16);
        gx3d_current_vertex[2] = (int16_t)(p[1] & 0xFFFFu);
        gx3d_submit_vertex(gx3d_current_vertex[0], gx3d_current_vertex[1], gx3d_current_vertex[2]);
        break;
    case 0x24:
        gx3d_current_vertex[0] = (int16_t)((p[0] & 0x000003FFu) << 6);
        gx3d_current_vertex[1] = (int16_t)((p[0] & 0x000FFC00u) >> 4);
        gx3d_current_vertex[2] = (int16_t)((p[0] & 0x3FF00000u) >> 14);
        gx3d_submit_vertex(gx3d_current_vertex[0], gx3d_current_vertex[1], gx3d_current_vertex[2]);
        break;
    case 0x25:
        gx3d_current_vertex[0] = (int16_t)(p[0] & 0xFFFFu);
        gx3d_current_vertex[1] = (int16_t)(p[0] >> 16);
        gx3d_submit_vertex(gx3d_current_vertex[0], gx3d_current_vertex[1], gx3d_current_vertex[2]);
        break;
    case 0x26:
        gx3d_current_vertex[0] = (int16_t)(p[0] & 0xFFFFu);
        gx3d_current_vertex[2] = (int16_t)(p[0] >> 16);
        gx3d_submit_vertex(gx3d_current_vertex[0], gx3d_current_vertex[1], gx3d_current_vertex[2]);
        break;
    case 0x27:
        gx3d_current_vertex[1] = (int16_t)(p[0] & 0xFFFFu);
        gx3d_current_vertex[2] = (int16_t)(p[0] >> 16);
        gx3d_submit_vertex(gx3d_current_vertex[0], gx3d_current_vertex[1], gx3d_current_vertex[2]);
        break;
    case 0x28: {
        int32_t dx = (int16_t)((p[0] & 0x000003FFu) << 6) >> 6;
        int32_t dy = (int16_t)((p[0] & 0x000FFC00u) >> 4) >> 6;
        int32_t dz = (int16_t)((p[0] & 0x3FF00000u) >> 14) >> 6;
        gx3d_current_vertex[0] += dx;
        gx3d_current_vertex[1] += dy;
        gx3d_current_vertex[2] += dz;
        gx3d_submit_vertex(gx3d_current_vertex[0], gx3d_current_vertex[1], gx3d_current_vertex[2]);
        break;
    }
    case 0x29: gx3d_next_polygon_attr=p[0]; break;
    case 0x2A: gx3d_tex_param=p[0]; break;
    case 0x2B: gx3d_palette_base=p[0]&0x1FFFu; break;
    case 0x30:
        gx3d_diffuse=p[0]&0x7FFFu; gx3d_ambient=(p[0]>>16)&0x7FFFu;
        if(p[0]&0x8000u) gx3d_color=gx3d_diffuse;
        break;
    case 0x31:
        gx3d_specular=p[0]&0x7FFFu; gx3d_emission=(p[0]>>16)&0x7FFFu;
        gx3d_shininess_enabled=!!(p[0]&0x8000u); break;
    case 0x32: gx3d_light_vector(p[0]); break;
    case 0x33: gx3d_light_color[p[0]>>30]=p[0]&0x7FFFu; break;
    case 0x34:
        for(unsigned i=0;i<128;i++) gx3d_shininess[i]=(uint8_t)(p[i/4]>>((i&3u)*8));
        break;
    case 0x40: gx3d_primitive = p[0] & 3u; gx3d_in_begin = 1; gx3d_vertex_slot = 0;
#ifdef M5_GE3D
        gx3d_xf_prim = gx3d_ge_on && gx3d_ge_xf && m5_fast;
#endif
        gx3d_polygon_attr=gx3d_next_polygon_attr; break;
    case 0x41: gx3d_in_begin = 0; gx3d_vertex_slot = 0; break;
    case 0x50: gx3d_swap(); break;
    case 0x60:
        gx3d_viewport_x=(int32_t)(p[0]&0xFFu);
        gx3d_viewport_y=(int32_t)((191u-((p[0]>>24)&0xFFu))&0xFFu);
        gx3d_viewport_width=(int32_t)((((p[0]>>16)&0xFFu)-gx3d_viewport_x+1)&0x1FFu);
        gx3d_viewport_height=(int32_t)((((191u-((p[0]>>8)&0xFFu))&0xFFu)-gx3d_viewport_y+1)&0xFFu);
        break;
    case 0x70: gx3d_box_test(p); break;
    case 0x71:
        gx3d_current_vertex[0] = (int16_t)(p[0] & 0xFFFFu);
        gx3d_current_vertex[1] = (int16_t)(p[0] >> 16);
        gx3d_current_vertex[2] = (int16_t)(p[1] & 0xFFFFu);
        gx3d_pos_test();
        break;
    case 0x72: gx3d_vec_test(p[0]); break;
    default: ++gx3d_unknown_count;
#ifdef PROBE_HOST_TEST
        { static unsigned seen[256], dumped; if(seen[command&0xFFu]++<3) fprintf(stderr,"GX3D_UNKNOWN cmd=%02X p0=%08X\n",command,p[0]);
          if(dumped<3) { ++dumped; fprintf(stderr,"GX3D_TRACE (oldest first, fifo words):");
            for(unsigned i=0;i<48;i++) fprintf(stderr," %08X",gx3d_trace_ring[(gx3d_trace_pos-48u+i)&63u]); fprintf(stderr,"\n"); } }
#endif
        break;
    }
    /* Mode 2 updates position and directional matrices together, except
       SCALE (position only). Stack operations above always move both. */
    if(gx3d_matrix_mode==2u) switch(command) {
        case 0x15: gx3d_identity(gx3d_direction); break;
        case 0x16: for(unsigned i=0;i<16;i++) gx3d_direction[i]=(int32_t)p[i]; break;
        case 0x17: gx3d_matrix_load_4x3(gx3d_direction,p); break;
        case 0x18: gx3d_matrix_mul(gx3d_direction,gx3d_direction,p); break;
        case 0x19: gx3d_matrix_mul_4x3(gx3d_direction,p); break;
        case 0x1A: gx3d_matrix_mul_3x3(gx3d_direction,p); break;
        case 0x1C: gx3d_matrix_translate(gx3d_direction,p); break;
        default: break;
    }
}

static inline __attribute__((always_inline)) void gx3d_execute(uint32_t command, const uint32_t *p) {
    switch(command) {
    case 0x20: ++gx3d_command_count; ++gx3d_command_hist[0x20]; gx3d_color=(uint16_t)(p[0]&0x7FFFu); return;
    case 0x21: ++gx3d_command_count; ++gx3d_command_hist[0x21]; gx3d_normal(p[0]); return;
    case 0x22:
        if((gx3d_tex_param>>30)==1u) break;
        ++gx3d_command_count; ++gx3d_command_hist[0x22];
        gx3d_tex_raw[0]=(int16_t)p[0]; gx3d_tex_raw[1]=(int16_t)(p[0]>>16);
        gx3d_tex_coord[0]=gx3d_tex_raw[0]; gx3d_tex_coord[1]=gx3d_tex_raw[1];
        return;
    case 0x23:
        ++gx3d_command_count; ++gx3d_command_hist[0x23];
        gx3d_current_vertex[0]=(int16_t)(p[0]&0xFFFFu);
        gx3d_current_vertex[1]=(int16_t)(p[0]>>16);
        gx3d_current_vertex[2]=(int16_t)(p[1]&0xFFFFu);
        gx3d_submit_vertex(gx3d_current_vertex[0],gx3d_current_vertex[1],gx3d_current_vertex[2]);
        return;
    case 0x24:
        ++gx3d_command_count; ++gx3d_command_hist[0x24];
        gx3d_current_vertex[0]=(int16_t)((p[0]&0x000003FFu)<<6);
        gx3d_current_vertex[1]=(int16_t)((p[0]&0x000FFC00u)>>4);
        gx3d_current_vertex[2]=(int16_t)((p[0]&0x3FF00000u)>>14);
        gx3d_submit_vertex(gx3d_current_vertex[0],gx3d_current_vertex[1],gx3d_current_vertex[2]);
        return;
    default: break;
    }
    gx3d_execute_full(command,p);
}

static unsigned gx3d_param_count(uint32_t command) {
    switch (command) {
    case 0x10: case 0x20: case 0x29: case 0x40: case 0x50: case 0x60: return 1;
    case 0x11: case 0x15: case 0x41: return 0;
    case 0x12: case 0x13: case 0x14: return 1;
    case 0x16: case 0x18: return 16;
    case 0x17: case 0x19: return 12;
    case 0x1A: return 9;
    case 0x1B: case 0x1C: return 3;
    case 0x21: case 0x22: case 0x24: case 0x25: case 0x26:
    case 0x27: case 0x28: case 0x2A: case 0x2B: case 0x30: case 0x31:
    case 0x32: case 0x33: return 1;
    case 0x34: return 32;
    case 0x23: return 2;
    case 0x70: return 3;
    case 0x71: return 2;
    case 0x72: return 1;
    default: return 0;
    }
}

static void gx3d_command(uint32_t command, uint32_t value, unsigned has_value) {
    if (has_value && gx3d_pending_params && gx3d_pending_command == command) {
        gx3d_params[gx3d_pending_index++] = value;
        ++gx3d_parameter_count;
        if (!--gx3d_pending_params) {
            gx3d_execute(gx3d_pending_command, gx3d_params);
            gx3d_pending_command = 0;
        }
        return;
    }
    unsigned need = gx3d_param_count(command);
    gx3d_pending_command = command;
    gx3d_pending_params = need;
    gx3d_pending_index = 0;
    if (has_value && need) {
        gx3d_params[gx3d_pending_index++] = value;
        ++gx3d_parameter_count;
        --gx3d_pending_params;
    }
    if (!gx3d_pending_params) {
        gx3d_execute(command, gx3d_params);
        gx3d_pending_command = 0;
    }
}

static void gx3d_fifo_write(uint32_t value) {
#ifdef PROBE_HOST_TEST
    gx3d_trace(value);
    { extern int m5_gx_dma_writing(void); static unsigned shown;
      if(m5_gx_dma_writing()<0 && shown<20) { ++shown; fprintf(stderr,"CPU_FIFO_DURING_DMA value=%08X\n",value); } }
#endif
    ++gx3d_fifo_words;
    if (!gx3d_fifo_commands) {
        gx3d_fifo_commands = 4;
        gx3d_fifo_command_word = value;
        gx3d_fifo_param_count = 0;
        gx3d_fifo_total_params = gx3d_param_count(gx3d_fifo_command_word & 0xFFu);
        if (gx3d_fifo_total_params) return;
    } else {
        ++gx3d_fifo_param_count;
    }
    for (;;) {
        unsigned command = gx3d_fifo_command_word & 0xFFu;
        if (command || (gx3d_fifo_commands == 4u && gx3d_fifo_command_word == 0u)) {
            if (gx3d_fifo_total_params) {
                gx3d_fifo_params[gx3d_fifo_param_count - 1u] = value;
                ++gx3d_parameter_count;
                if (gx3d_fifo_param_count < gx3d_fifo_total_params) return;
                gx3d_execute(command, gx3d_fifo_params);
            } else {
                gx3d_execute(command, gx3d_fifo_params);
            }
        }
        if (gx3d_fifo_param_count >= gx3d_fifo_total_params) {
            gx3d_fifo_command_word >>= 8;
            --gx3d_fifo_commands;
            if (!gx3d_fifo_commands) {
                gx3d_fifo_param_count = gx3d_fifo_total_params = 0;
                return;
            }
            gx3d_fifo_param_count = 0;
            gx3d_fifo_total_params = gx3d_param_count(gx3d_fifo_command_word & 0xFFu);
        }
        if (gx3d_fifo_param_count < gx3d_fifo_total_params) return;
    }
}

/* gx3d_param_count() as a table, for the batched FIFO path below. */
static const uint8_t gx3d_param_tab[256] = {
    [0x10]=1,[0x20]=1,[0x29]=1,[0x40]=1,[0x50]=1,[0x60]=1,[0x12]=1,[0x13]=1,[0x14]=1,
    [0x16]=16,[0x18]=16,[0x17]=12,[0x19]=12,[0x1A]=9,[0x1B]=3,[0x1C]=3,
    [0x21]=1,[0x22]=1,[0x24]=1,[0x25]=1,[0x26]=1,[0x27]=1,[0x28]=1,[0x2A]=1,[0x2B]=1,
    [0x30]=1,[0x31]=1,[0x32]=1,[0x33]=1,[0x34]=32,[0x23]=2,[0x70]=3,[0x71]=2,[0x72]=1 };
/* n words of a DMA burst into the command FIFO: gx3d_fifo_write() per word
   with the FIFO state in locals, and the DMA's 4 cycles per word.
   gx3d_execute() reads none of that state and no cycle count (and nothing
   it calls does: gx3d_reset is not reachable from it); the cycle count is
   still stored before each command, for any fault report. Stops, as the DMA loop did,
   before a word when faults is set or the cycle target is reached. Returns
   the words taken. */
static unsigned gx3d_fifo_write_block(const uint32_t *src, unsigned n, uint64_t target) {
    uint32_t cw=gx3d_fifo_command_word, nc=gx3d_fifo_commands, pc=gx3d_fifo_param_count, tp=gx3d_fifo_total_params;
    uint32_t words=gx3d_fifo_words, params=gx3d_parameter_count;
    uint64_t cyc=g_runtime_cycles; unsigned done=0;
#define GXB_SAVE() (gx3d_fifo_command_word=cw, gx3d_fifo_commands=nc, gx3d_fifo_param_count=pc, gx3d_fifo_total_params=tp, gx3d_fifo_words=words, gx3d_parameter_count=params, g_runtime_cycles=cyc)
    while(done<n && cyc<target && !faults) {
        uint32_t value=src[done++];
#ifdef PROBE_HOST_TEST
        gx3d_trace(value);
#endif
        ++words;
        if(!nc) {
            nc=4; cw=value; pc=0; tp=gx3d_param_tab[cw&0xFFu];
            if(tp) goto next;
        } else ++pc;
        for(;;) {
            unsigned command=cw&0xFFu;
            if(command || (nc==4u && cw==0u)) {
                if(tp) { gx3d_fifo_params[pc-1u]=value; ++params; if(pc<tp) goto next; }
                g_runtime_cycles=cyc; gx3d_execute(command,gx3d_fifo_params);
            }
            if(pc>=tp) {
                cw>>=8; --nc;
                if(!nc) { pc=tp=0; goto next; }
                pc=0; tp=gx3d_param_tab[cw&0xFFu];
            }
            if(pc<tp) goto next;
        }
      next:
        cyc+=4;
    }
    GXB_SAVE();
#undef GXB_SAVE
    return done;
}

static int gx3d_reg_addr(uint32_t address) {
    return CurCPU == NDS_ARM9 &&
        ((address >= 0x04000060u && address <= 0x04000061u) ||
         (address >= 0x04000320u && address <= 0x040006A3u) ||
         (address >= 0x04000400u && address <= 0x040005CBu));
}

static uint32_t gx3d_read(uint32_t address) {
#ifdef PROBE_HOST_TEST
    { static int on=-1; static unsigned long cnt[0x100], tot; static unsigned lastf;
      if(on<0) on=getenv("M5_GX_READS")!=NULL;
      if(on) { ++cnt[((address-0x04000000u)>>2)&0xFFu]; ++tot;
        (void)lastf; if(!(tot%500ul)) { for(unsigned i=0;i<0x100;i++) if(cnt[i]) fprintf(stderr,"GX_READ tot=%lu addr=%08X n=%lu\n",tot,0x04000000u+i*4u,cnt[i]); } } }
#endif
    if(address==0x04000060u) return gx3d_disp_control;
    if (address == 0x04000600u) return (gx3d_pending_params ? 0x80000000u : 0) | (gx3d_box_result << 1);
    if (address >= 0x04000620u && address < 0x04000630u) return (uint32_t)gx3d_pos_result[(address - 0x04000620u) >> 2];
    if (address == 0x04000630u) return (uint16_t)gx3d_vec_result[0] | ((uint32_t)(uint16_t)gx3d_vec_result[1] << 16);
    if (address == 0x04000634u) return (uint16_t)gx3d_vec_result[2];
    if (address >= 0x04000640u && address < 0x04000680u) {
        int32_t clip[16]; gx3d_clip_matrix(clip); return (uint32_t)clip[(address - 0x04000640u) >> 2];
    }
    if (address >= 0x04000680u && address < 0x040006A4u) {
        unsigned i = (address - 0x04000680u) >> 2; /* 3x3 of the directional matrix */
        return (uint32_t)gx3d_direction[(i / 3u) * 4u + (i % 3u)];
    }
    if (address == 0x04000604u) return 0x00FF00FFu;
    return 0;
}

static int gx3d_write(uint32_t address, uint32_t value, unsigned width) {
    if (!gx3d_reg_addr(address)) return 0;
    if(address>=0x04000340u && address<=0x04000343u) {
        if(address==0x04000340u) gx3d_alpha_ref=value&31u;
        return 1;
    }
    if(address==0x04000060u || address==0x04000061u) {
        if(width==1) {
            unsigned shift=(address&1u)*8u;
            gx3d_disp_control=(gx3d_disp_control&~(0xFFu<<shift))|((value&0xFFu)<<shift);
        } else gx3d_disp_control=value&0x4FFFu;
        return 1;
    }
    if (width != 4u) return 1;
    if (address >= 0x04000400u && address < 0x04000440u) {
        /* The 16-byte command FIFO is mirrored across 0x04000400..43F. */
        gx3d_fifo_write(value); return 1;
    }
    if (address >= 0x04000440u && address <= 0x040005CBu) {
        gx3d_command((address - 0x04000400u) / 4u, value, 1); return 1;
    }
    return 1;
}

static uint16_t gx3d_pixel(unsigned x, unsigned y) {
#ifdef M5_GE3D
    gx3d_ge_readback();
#endif
    if (x >= GX3D_WIDTH || y >= GX3D_HEIGHT) return 0;
    return gx3d_displayed[y * GX3D_WIDTH + x];
}

static unsigned gx3d_has_frame(void) {
#ifdef M5_GE3D
    if(gx3d_ge_on && ge3d_readback_pending) return ge3d_shown_valid;
#endif
    for(unsigned i=0;i<GX3D_WIDTH*GX3D_HEIGHT;i++) if(gx3d_displayed[i]&0x8000u) return 1;
    return 0;
}

#endif

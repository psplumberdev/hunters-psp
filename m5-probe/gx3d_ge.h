/* PSP GE back end for the DS 3D engine ("lean 3D").
   The DS geometry work stays in gx3d_cpu.h (matrices, lighting, clipping,
   culling: the same vertices as the software renderer). Only the pixel work
   moves to the PSP's GE: each clipped triangle becomes GE vertices in a
   display list, the GE draws the frame into its own EDRAM buffer while the
   CPU carries on with the game, and at the VBlank that publishes the frame
   the result is read back into gx3d_displayed / gx3d_displayed_alpha, where
   the 2D compositor and display capture already look for it.

   Not bit-exact with the software renderer: GE edge rules, 16-bit depth,
   8-bit colour maths and GE blending replace the DS formulas. The host
   build has no GE and keeps the software renderer as the reference.

   Textures: each DS texture is converted once, texel by texel, with the
   exact software sampler (every DS format, palette, 4x4 compression and
   mirroring), into a 32-bit GE texture, and cached. It is converted again
   only when the VRAM pages it was read from are written or remapped. */
#include <pspgu.h>
#include <pspge.h>
#include <pspkernel.h>
#include <malloc.h>

extern int ge_list_executed[2]; /* libpspgu: queue id of the current direct list */
typedef struct { unsigned int *start, *current; int parent_context; } Ge3dGuList;
extern Ge3dGuList *gu_list;     /* libpspgu: list being written */
static inline unsigned int *gu_list_current(void) { return gu_list->current; }

/* V48: the 3D is drawn at the size it is shown, 362x272 (the PSP screen
   height, 4:3), not at the DS's 256x192, and copied to the screen by the GE;
   the readback for the game takes every 1.41st pixel (the DS-size frame the
   compositor and display capture use). ge3d_w=256 keeps the V47 layout. */
#define GE3D_FB0   0x088000u    /* EDRAM offsets: PSP display uses 0..0x88000 */
#define GE3D_FB1   0x110000u    /* up to 512x272x4 each, stride 512 */
#define GE3D_ZB    0x198000u    /* 512x272x2 */
#define GE3D_FENCE 0x1DC000u    /* present-list fences, 2 pixels */
#define GE3D_STRIDE 512u
static unsigned ge3d_w=362u, ge3d_h=272u, ge3d_shown_buf, ge3d_shown_valid;
static uint16_t ge3d_mapx[256], ge3d_mapy[192];
/* Two 3D display lists, allocated at start-up from free PSP memory (not BSS,
   which counts against the PSP's ~38.5 MB load limit). A full DS frame of
   2048 polygons with per-triangle state can pass 512 KB; 1.5 MB each. */
#define GE3D_LIST_BYTES (1536u*1024u)
#define GE3D_LIST_MARGIN (16u*1024u) /* state one triangle can emit, with room to spare */

static unsigned gx3d_ge_on;                 /* set by the PSP front end */
static unsigned int *ge3d_list[2];
static unsigned ge3d_cur=0, ge3d_open, ge3d_tris;
static int ge3d_pending_qid=-1; static unsigned ge3d_pending_buf, ge3d_pending_state; /* 0 none, 1 list, 2 empty */
/* The kernel reuses display-list IDs once a list completes. Wait for the
   pending (swapped, not yet shown) list only while its ID is still ours:
   before the next sceGuStart can be handed the same ID. Waiting on the ID
   afterwards waited on the new, still-open list: a hang the first time the
   game swapped twice before a VBlank (gameplay, V47 PPSSPP check). */
static unsigned ge3d_pending_synced;
static unsigned ge3d_readback_pending; /* step 3: see gx3d_ge_readback */
static void gx3d_ge_readback(void);
static unsigned ge3d_wait_us, ge3d_waits, ge3d_enq_t, ge3d_busy_us; /* V62: CPU wait for the GE; enqueue->done when waited */
static void ge3d_sync_pending(void) {
    if(ge3d_pending_state==1u && !ge3d_pending_synced) {
        unsigned t0=sceKernelGetSystemTimeLow();
        sceGeListSync(ge3d_pending_qid,0); ge3d_pending_synced=1;
        unsigned t1=sceKernelGetSystemTimeLow(); ge3d_wait_us+=t1-t0; ++ge3d_waits; ge3d_busy_us+=t1-ge3d_enq_t;
    }
}
/* V64: the CPU no longer waits for a 3D list at the VBlank that publishes
   it. The GE runs queued lists in order, so the present list queued after
   it already sees the finished frame. Each 3D list ends by drawing one
   white pixel at fence slot 2+buffer; the CPU waits for that pixel only
   where it needs the list finished: reusing its list memory (the frame
   after next), reading its frame back, or (present_psp.h) before rewriting
   the 2D buffers a queued present still reads. A list that never signals
   (should not happen) is waited for with sceGeDrawSync after 250 ms.
   autotest gesync=1 / ge3d_sync_publish=1 restores the old wait. */
static unsigned ge3d_list_busy[2], ge3d_sync_publish, ge3d_fence_timeouts;
static volatile uint32_t *ge3d_fence_px(unsigned i) { return (volatile uint32_t*)(0x44000000u+GE3D_FENCE)+i; }
static int ge3d_fence_wait(unsigned i) { /* 1 if it had to wait */
    if((*ge3d_fence_px(i)&0xFFFFFFu)==0xFFFFFFu) return 0;
    unsigned t0=sceKernelGetSystemTimeLow();
    while((*ge3d_fence_px(i)&0xFFFFFFu)!=0xFFFFFFu) {
        if(sceKernelGetSystemTimeLow()-t0>250000u) { ++ge3d_fence_timeouts; sceGeDrawSync(0); break; }
        sceKernelDelayThread(50);
    }
    ge3d_wait_us+=sceKernelGetSystemTimeLow()-t0; ++ge3d_waits;
    return 1;
}
static void ge3d_wait_buf(unsigned b) {
    if(!ge3d_list_busy[b]) return;
    ge3d_fence_wait(2u+b); ge3d_list_busy[b]=0;
}
static unsigned ge3d_list_overflow, ge3d_tex_converted, ge3d_tex_hits, ge3d_tex_bytes, ge3d_frames, ge3d_readback_us;

typedef struct { float u, v; unsigned int color; float x, y, z; } Ge3dVertex;
#define GE3D_VTYPE (GU_TEXTURE_32BITF|GU_COLOR_8888|GU_VERTEX_32BITF|GU_TRANSFORM_3D)
#define GE3D_BATCH 384u
static Ge3dVertex ge3d_batch[GE3D_BATCH];
static unsigned ge3d_batch_n;

/* ---- texture cache ---------------------------------------------------- */
typedef struct {
    uint32_t param, palette, sig; void *pixels;
    unsigned off, psm;                 /* pool offset; GU_PSM_5551 or GU_PSM_8888 */
    unsigned w, h, bytes, stamp, swz;
} Ge3dTex;
/* V64: textures are stored swizzled (16-byte x 8-row blocks, the layout the
   GE texture cache reads fastest) and sampled nearest-texel, as the DS does.
   autotest swizzle=0 / texlinear=1 restore the V63 behaviour. */
static unsigned ge3d_swizzle=1, ge3d_tex_linear;
/* Byte offset of texel byte bx in row y of a texture whose rows are rb bytes. */
static inline unsigned ge3d_swz_off(unsigned bx,unsigned y,unsigned rb) {
    return (((bx>>4)+(y>>3)*(rb>>4))<<7)+((y&7u)<<4)+(bx&15u);
}
#define GE3D_TEX_SLOTS 256u
/* Converted textures live in one pool from free partition memory (the
   newlib heap is 1 MB), used as a ring: a new texture overwrites the oldest
   region and drops the textures that lived there. */
static unsigned char *ge3d_pool;
static unsigned ge3d_pool_size, ge3d_pool_head, ge3d_tex_alloc_fail;
static Ge3dTex ge3d_tex[GE3D_TEX_SLOTS];
static uint32_t ge3d_bank_gen[9];
static unsigned ge3d_stamp;

static unsigned ge3d_bank_of(uint32_t phys) {
    unsigned b=0; while(b<8u && phys>=vram_offset[b+1u]) ++b; return b;
}
/* Signature of the VRAM a texture reads: which physical pages back its
   texel, palette (and 4x4 attribute) ranges, and how often those banks have
   been written. Same signature = same texels. */
static uint32_t ge3d_range_sig(uint32_t sig,unsigned start,unsigned bytes,unsigned palette) {
    unsigned limit=palette?0x18000u:0x80000u;
    if(bytes>limit) bytes=limit;
    for(unsigned off=start&~0x3FFFu; off<start+bytes; off+=0x4000u) {
        unsigned page=(off%limit)>>14;
        int32_t phys=vram_tex_page[palette?1:0][page];
        sig=sig*0x01000193u^(uint32_t)phys;
        if(phys>=0) sig=sig*0x01000193u^ge3d_bank_gen[ge3d_bank_of((uint32_t)phys)];
        else if(phys==-2) for(unsigned b=0;b<9;b++) sig=sig*0x01000193u^ge3d_bank_gen[b];
    }
    return sig;
}
static uint32_t ge3d_tex_sig(uint32_t param,uint32_t palette_base) {
    if(!vram_map_current()) vram_map_rebuild();
    if(vram_dirty_banks) {
        for(unsigned b=0;b<9;b++) if(vram_dirty_banks&(1u<<b)) ++ge3d_bank_gen[b];
        vram_dirty_banks=0;
    }
    unsigned format=(param>>26)&7u, w=8u<<((param>>20)&7u), h=8u<<((param>>23)&7u);
    static const unsigned bpp[8]={0,8,2,4,8,2,8,16};
    static const unsigned colors[8]={0,32,4,16,256,0,8,0};
    unsigned base=(param&0xFFFFu)*8u;
    uint32_t sig=ge3d_range_sig(2166136261u,base,w*h*bpp[format]/8u,0);
    if(format==5u) { /* 4x4: block attributes in slot 1, palette anywhere */
        unsigned a=0x20000u+((base&0x1FFFFu)>>1)+((base&0x40000u)>>2);
        sig=ge3d_range_sig(sig,a,w*h/16u*2u,0);
        sig=ge3d_range_sig(sig,0,0x18000u,1);
    } else if(colors[format]) {
        unsigned pal=palette_base*(format==2?8u:16u);
        sig=ge3d_range_sig(sig,pal,colors[format]*2u,1);
    }
    return sig;
}
static void *ge3d_pool_alloc(unsigned bytes,unsigned *off) {
    bytes=(bytes+63u)&~63u;
    if(!ge3d_pool || bytes>ge3d_pool_size) { ++ge3d_tex_alloc_fail; return NULL; }
    if(ge3d_pool_head+bytes>ge3d_pool_size) ge3d_pool_head=0;
    unsigned lo=ge3d_pool_head, hi=lo+bytes;
    for(unsigned i=0;i<GE3D_TEX_SLOTS;i++) {
        Ge3dTex *t=&ge3d_tex[i];
        if(t->pixels && t->off<hi && t->off+t->bytes>lo) { t->pixels=NULL; ge3d_tex_bytes-=t->bytes; }
    }
    *off=lo; ge3d_pool_head=hi;
    return ge3d_pool+lo;
}
/* Current texture (gx3d_tex_param / gx3d_palette_base) as a GE texture. */
static const Ge3dTex *ge3d_texture(void) {
    uint32_t param=gx3d_tex_param, format=(param>>26)&7u;
    uint32_t palette=(format==7u)?0u:gx3d_palette_base;
    uint32_t key=param&0x3FFFFFFFu, sig=ge3d_tex_sig(param,palette);
    unsigned slot=(key*2654435761u^palette*40503u^sig)&(GE3D_TEX_SLOTS-1u);
    for(unsigned probe=0;probe<8u;probe++) {
        Ge3dTex *t=&ge3d_tex[(slot+probe)&(GE3D_TEX_SLOTS-1u)];
        if(t->pixels && t->param==key && t->palette==palette && t->sig==sig) {
            t->stamp=++ge3d_stamp; ++ge3d_tex_hits; return t;
        }
    }
    unsigned w=8u<<((param>>20)&7u), h=8u<<((param>>23)&7u);
    unsigned gw=((param>>16)&1u)&&((param>>18)&1u)?2u*w:w;
    unsigned gh=((param>>17)&1u)&&((param>>19)&1u)?2u*h:h;
    if(gw>512u || gh>512u) return NULL;
    Ge3dTex *t=&ge3d_tex[slot];
    for(unsigned probe=0;probe<8u;probe++) {
        Ge3dTex *c=&ge3d_tex[(slot+probe)&(GE3D_TEX_SLOTS-1u)];
        if(!c->pixels) { t=c; break; }
        if(c->stamp<t->stamp) t=c;
    }
    if(t->pixels) { ge3d_tex_bytes-=t->bytes; t->pixels=NULL; }
    /* 5551 holds DS colours exactly; only A3I5 and A5I3 need graded alpha. */
    unsigned graded=format==1u || format==6u;
    unsigned bytes=((gw*gh*(graded?4u:2u))+63u)&~63u, off;
    void *mem=ge3d_pool_alloc(bytes,&off);
    if(!mem) return NULL;
    vram_texture_begin();
    unsigned swz=ge3d_swizzle && gh>=8u && ((gw*(graded?4u:2u))&15u)==0u;
    unsigned saved[8]; memcpy(saved,gx3d_texture_samples,sizeof(saved));
    if(graded) {
        uint32_t *px=(uint32_t*)mem;
        for(unsigned y=0;y<gh;y++) for(unsigned x=0;x<gw;x++) {
            unsigned alpha;
            uint16_t c=gx3d_sample_texture((int32_t)(x<<4),(int32_t)(y<<4),&alpha);
            unsigned r=c&31u, g=(c>>5)&31u, b=(c>>10)&31u;
            uint32_t v=alpha ? ((alpha*255u/31u)<<24)|(((b<<3)|(b>>2))<<16)|(((g<<3)|(g>>2))<<8)|((r<<3)|(r>>2)) : 0u;
            if(swz) *(uint32_t*)((unsigned char*)px+ge3d_swz_off(x*4u,y,gw*4u))=v; else px[y*gw+x]=v;
        }
    } else {
        uint16_t *px=(uint16_t*)mem;
        for(unsigned y=0;y<gh;y++) for(unsigned x=0;x<gw;x++) {
            unsigned alpha;
            uint16_t c=gx3d_sample_texture((int32_t)(x<<4),(int32_t)(y<<4),&alpha);
            uint16_t v=alpha?(uint16_t)(0x8000u|(c&0x7FFFu)):0u; /* alpha is 0 or 31 here */
            if(swz) *(uint16_t*)((unsigned char*)px+ge3d_swz_off(x*2u,y,gw*2u))=v; else px[y*gw+x]=v;
        }
    }
    memcpy(gx3d_texture_samples,saved,sizeof(saved));
    sceKernelDcacheWritebackRange(mem,bytes);
    t->param=key; t->palette=palette; t->sig=sig; t->pixels=mem; t->off=off; t->psm=graded?GU_PSM_8888:GU_PSM_5551; t->swz=swz;
    t->w=gw; t->h=gh; t->bytes=bytes; t->stamp=++ge3d_stamp;
    ge3d_tex_bytes+=bytes; ++ge3d_tex_converted;
    return t;
}

/* ---- per-frame display list ------------------------------------------ */
static struct {
    unsigned valid, textured, mode, alpha, depth_write, blend, alpha_test, split, tid;
    uint32_t param, palette; const Ge3dTex *tex;
    unsigned proj; float pa, pb;
    int32_t vx, vy, vw, vh;
    unsigned xf, cull;
} ge3d_state;
/* GE vertex transform (fast mode): the GE does the position x projection
   transform, perspective, clipping and face culling of the game's raw 16-bit
   vertices. The CPU only assembles primitives and keeps colours/UVs. */
typedef struct { float u, v; unsigned int color; short x, y, z, pad; } Ge3dXV;
/* pad: bits 0-5 outside x>w, x<-w, y>w, y<-w, z>w, z<-w (as GX3D_OUTCODE);
   bit 8 = outside the GE's safe range (needs the CPU path). */
/* UVs as float texels (the old path's units): 16-bit UVs went wrong on some
   wall textures (V57 hardware: shimmering walls; PPSSPP walk frame 8687). */
#define GE3D_XVTYPE (GU_TEXTURE_32BITF|GU_COLOR_8888|GU_VERTEX_16BIT|GU_TRANSFORM_3D)
static Ge3dXV ge3d_xbatch[GE3D_BATCH];
static unsigned ge3d_xbatch_n;
static unsigned gx3d_ge_xf=1;      /* wanted (autotest xf=0 turns it off) */
static unsigned ge3d_xf_now;       /* the triangle being added uses the GE transform */
static unsigned ge3d_xf_flip=1;    /* front-face winding: 1 matches the CPU path (PPSSPP check, room frame 8690); autotest xfflip=0 reverses */
static unsigned gx3d_clip_gen=1, ge3d_xf_loaded;
static unsigned gx3d_xf_prim;      /* the open primitive goes through the GE transform */
static unsigned ge3d_xf_tris, ge3d_xf_matrix_loads, ge3d_xf_fallback, ge3d_xf_uv_wide;
static int gx3d_budget_available(void);
static void gx3d_draw_triangle(const Gx3dVertex *a,const Gx3dVertex *b,const Gx3dVertex *c);
static void gx3d_apply_matrix(const int32_t *m,int32_t *x,int32_t *y,int32_t *z,int32_t *w);
static unsigned ge3d_mark_tid=64u; /* translucent ID the written bits belong to; 64 = none */

static void ge3d_flush(void) {
    if(!ge3d_batch_n && !ge3d_xbatch_n) return;
    unsigned xf=ge3d_xbatch_n!=0, n=xf?ge3d_xbatch_n:ge3d_batch_n;
    int vtype=xf?GE3D_XVTYPE:GE3D_VTYPE;
    unsigned bytes=xf?n*sizeof(Ge3dXV):n*sizeof(Ge3dVertex);
    unsigned char *cur=(unsigned char*)((uintptr_t)gu_list_current());
    if(cur+bytes+4096u>(unsigned char*)((uintptr_t)ge3d_list[ge3d_cur]|0x40000000u)+GE3D_LIST_BYTES) {
        ++ge3d_list_overflow; ge3d_batch_n=0; ge3d_xbatch_n=0; return;
    }
    void *v=sceGuGetMemory(bytes);
    memcpy(v,xf?(const void*)ge3d_xbatch:(const void*)ge3d_batch,bytes);
#undef GE3D_VTYPE_N
#define GE3D_DRAW() sceGuDrawArray(GU_TRIANGLES,vtype,(int)n,0,v)
    if(ge3d_state.split) {
        /* Translucent pixels, as gx3d_draw_triangle_body: rejected where this
           polygon ID already drew (since the ID last changed), blended only
           over covered pixels, alpha = max(alpha, coverage). Stencil:
           bit 7 uncovered, bit 6 fresh, bit 5 written (= !fresh), bits 0-4
           coverage alpha. The pixel mask limits which stencil bits a pass
           writes (set bits are kept). A second triangle of the batch on the
           same pixel finds it written, as on the DS. */
        int a=(int)ge3d_state.alpha;
        sceGuStencilFunc(GU_LEQUAL,0x40|a,0x5F); sceGuStencilOp(GU_KEEP,GU_KEEP,GU_INVERT);
        sceGuPixelMask(0x9F000000u);           /* P1 fresh, alpha >= a: blend, mark written */
        GE3D_DRAW();
        sceGuStencilFunc(GU_GREATER,a,0xBF); sceGuStencilOp(GU_KEEP,GU_KEEP,GU_REPLACE);
        sceGuPixelMask(0xE0000000u);           /* P2a fresh, alpha < a: blend, alpha = a */
        GE3D_DRAW();
        sceGuStencilFunc(GU_LEQUAL,0x40|a,0x5F); sceGuStencilOp(GU_KEEP,GU_KEEP,GU_INVERT);
        sceGuPixelMask(0x9FFFFFFFu);           /* P2b mark P2a's pixels written, no colour */
        GE3D_DRAW();
        sceGuDisable(GU_BLEND);
        sceGuStencilFunc(GU_NOTEQUAL,0x20|a,0x80); sceGuStencilOp(GU_KEEP,GU_KEEP,GU_REPLACE);
        sceGuPixelMask(0);                     /* P3 uncovered: unblended, alpha = a, written */
        GE3D_DRAW();
        if(ge3d_state.blend) sceGuEnable(GU_BLEND);
        sceGuStencilFunc(GU_ALWAYS,0x5F,0xFF);
    } else
    GE3D_DRAW();
    ge3d_batch_n=0; ge3d_xbatch_n=0;
#undef GE3D_DRAW
}
static void ge3d_identity(ScePspFMatrix4 *m) {
    memset(m,0,sizeof(*m)); m->x.x=m->y.y=m->z.z=m->w.w=1.0f;
}
/* Projection: 0 = vertices are NDC (w'=1); 1 = vertices are (x,y,w) clip
   coordinates and z'=a*w+b, so the GE divides by the real w (perspective-
   correct textures) and depth is z/w as on the DS. */
static void ge3d_set_projection(unsigned proj,float a,float b) {
    if(ge3d_state.valid && ge3d_state.proj==proj && (!proj || (ge3d_state.pa==a && ge3d_state.pb==b))) return;
    ge3d_flush();
    ScePspFMatrix4 m; ge3d_identity(&m);
    if(proj) { m.z.z=a; m.z.w=1.0f; m.w.z=b; m.w.w=0.0f; }
    sceGuSetMatrix(GU_PROJECTION,&m);
    ge3d_state.proj=proj; ge3d_state.pa=a; ge3d_state.pb=b;
}
static void ge3d_begin_frame(void) {
    if(ge3d_sync_publish) ge3d_sync_pending();
    ge3d_cur^=1u;
    ge3d_wait_buf(ge3d_cur); /* its list memory and frame buffer: the list two frames back */
    if(ge3d_readback_pending && ge3d_shown_valid && ge3d_cur==ge3d_shown_buf) gx3d_ge_readback();
    /* Built whole and queued at the swap (GU_SEND, not GU_DIRECT), so the
       present list (present_psp.h) never waits behind an open 3D list. */
    sceGuStart(GU_SEND,ge3d_list[ge3d_cur]);
    ge3d_open=1; ge3d_tris=0; ge3d_batch_n=0; ge3d_xbatch_n=0; ge3d_state.valid=0; ge3d_mark_tid=64u;
    sceGuDrawBufferList(GU_PSM_8888,(void*)(ge3d_cur?GE3D_FB1:GE3D_FB0),GE3D_STRIDE);
    sceGuDepthBuffer((void*)GE3D_ZB,GE3D_STRIDE);
    sceGuOffset(2048-ge3d_w/2u,2048-ge3d_h/2u);
    sceGuDispBuffer((int)ge3d_w,(int)ge3d_h,(void*)GE3D_FB0,GE3D_STRIDE); /* drawing region */
    sceGuScissor(0,0,(int)ge3d_w,(int)ge3d_h); sceGuEnable(GU_SCISSOR_TEST);
    sceGuDepthRange(65535,0); sceGuDepthFunc(GU_GEQUAL); sceGuEnable(GU_DEPTH_TEST);
    sceGuDisable(GU_CULL_FACE); sceGuEnable(GU_CLIP_PLANES); sceGuDisable(GU_DITHER);
    sceGuDisable(GU_LIGHTING); sceGuShadeModel(GU_SMOOTH);
    sceGuEnable(GU_STENCIL_TEST); sceGuStencilOp(GU_KEEP,GU_KEEP,GU_REPLACE);
    sceGuClearColor(0); sceGuClearDepth(0); sceGuClearStencil(0x80); /* uncovered */
    sceGuClear(GU_COLOR_BUFFER_BIT|GU_DEPTH_BUFFER_BIT|GU_STENCIL_BUFFER_BIT);
    /* Smooth textures when drawn larger than the DS draws them. */
    if(ge3d_w>256u && ge3d_tex_linear) sceGuTexFilter(GU_LINEAR,GU_LINEAR); else sceGuTexFilter(GU_NEAREST,GU_NEAREST);
    ScePspFMatrix4 m; ge3d_identity(&m);
    sceGuSetMatrix(GU_VIEW,&m); sceGuSetMatrix(GU_MODEL,&m);
    /* ge3d_set_projection() skips unchanged matrices: load the one it
       assumes (identity, mode 0) so the first triangle of a frame is right. */
    sceGuSetMatrix(GU_PROJECTION,&m); ge3d_state.proj=0; ge3d_state.pa=ge3d_state.pb=0;
    sceGuTexFlush();
}
static unsigned ge3d_color(unsigned c15,unsigned alpha) {
    unsigned r=c15&31u, g=(c15>>5)&31u, b=(c15>>10)&31u;
    return ((alpha*255u/31u)<<24)|(((b<<3)|(b>>2))<<16)|(((g<<3)|(g>>2))<<8)|((r<<3)|(r>>2));
}
/* A new translucent ID: every covered pixel becomes fresh (bit 6 set, bit 5
   clear). The callers set the drawing state again afterwards. */
static void ge3d_fresh(void) {
    typedef struct { unsigned int color; short x, y, z; short pad; } Ge3dSprite;
    Ge3dSprite *q=(Ge3dSprite*)sceGuGetMemory(2*sizeof(Ge3dSprite));
    q[0].color=q[1].color=0xFFFFFFFFu; q[0].x=0; q[0].y=0; q[1].x=(short)ge3d_w; q[1].y=(short)ge3d_h; q[0].z=q[1].z=0; q[0].pad=q[1].pad=0;
    sceGuDisable(GU_DEPTH_TEST); sceGuDisable(GU_TEXTURE_2D); sceGuDisable(GU_BLEND); sceGuDisable(GU_ALPHA_TEST);
    sceGuStencilFunc(GU_EQUAL,0x40,0x80); sceGuStencilOp(GU_KEEP,GU_KEEP,GU_REPLACE);
    sceGuPixelMask(0x9FFFFFFFu);
    sceGuDrawArray(GU_SPRITES,GU_COLOR_8888|GU_VERTEX_16BIT|GU_TRANSFORM_2D,2,0,q);
    sceGuPixelMask(0);
    sceGuEnable(GU_DEPTH_TEST);
}
static void ge3d_apply_state(void) {
    unsigned alpha=(gx3d_polygon_attr>>16)&31u; if(!alpha) alpha=31u; /* wireframe: filled, as the software renderer */
    unsigned mode=(gx3d_polygon_attr>>4)&3u;
    unsigned textured=(gx3d_disp_control&1u) && (gx3d_tex_param&(7u<<26));
    unsigned depth_write=alpha==31u || (gx3d_polygon_attr&(1u<<11));
    unsigned blend=(gx3d_disp_control&8u)!=0;
    unsigned alpha_test=(gx3d_disp_control&4u)?gx3d_alpha_ref:0u;
    uint32_t palette=gx3d_palette_base;
    unsigned fmt=(gx3d_tex_param>>26)&7u;
    /* Pixels below full alpha: translucent polygons, and graded-alpha
       textures (A3I5, A5I3). */
    unsigned split=alpha<31u || (textured && (fmt==1u || fmt==6u));
    unsigned tid=(gx3d_polygon_attr>>24)&63u;
    if(!ge3d_state.valid || ge3d_state.vx!=gx3d_viewport_x || ge3d_state.vy!=gx3d_viewport_y ||
       ge3d_state.vw!=gx3d_viewport_width || ge3d_state.vh!=gx3d_viewport_height) {
        ge3d_flush();
        float kx=(float)ge3d_w/256.0f, ky=(float)ge3d_h/192.0f;
        sceGuViewport(2048-(int)ge3d_w/2+(int)((float)gx3d_viewport_x*kx+(float)gx3d_viewport_width*kx*0.5f),
                      2048-(int)ge3d_h/2+(int)((float)gx3d_viewport_y*ky+(float)gx3d_viewport_height*ky*0.5f),
                      (int)((float)gx3d_viewport_width*kx+0.5f),(int)((float)gx3d_viewport_height*ky+0.5f));
        ge3d_state.vx=gx3d_viewport_x; ge3d_state.vy=gx3d_viewport_y;
        ge3d_state.vw=gx3d_viewport_width; ge3d_state.vh=gx3d_viewport_height;
    }
    unsigned xf=ge3d_xf_now, cull=xf?((gx3d_polygon_attr>>6)&3u):3u;
    if(ge3d_state.valid && ge3d_state.xf==xf && ge3d_state.cull==cull && ge3d_state.textured==textured && ge3d_state.mode==mode &&
       ge3d_state.alpha==alpha && ge3d_state.depth_write==depth_write && ge3d_state.blend==blend &&
       ge3d_state.alpha_test==alpha_test && ge3d_state.split==split && (!split || ge3d_state.tid==tid) && (!textured || (ge3d_state.param==gx3d_tex_param && ge3d_state.palette==palette)))
        return;
    ge3d_flush();
    if(split && tid!=ge3d_mark_tid) { ge3d_fresh(); ge3d_mark_tid=tid; }
    const Ge3dTex *tex=textured?ge3d_texture():NULL;
    if(textured && tex) {
        sceGuEnable(GU_TEXTURE_2D);
        sceGuTexMode((int)tex->psm,0,0,(int)tex->swz);
        sceGuTexImage(0,(int)tex->w,(int)tex->h,(int)tex->w,tex->pixels);
        sceGuTexWrap((gx3d_tex_param&(1u<<16))?GU_REPEAT:GU_CLAMP,(gx3d_tex_param&(1u<<17))?GU_REPEAT:GU_CLAMP);
        sceGuTexFunc(mode==1u?GU_TFX_DECAL:GU_TFX_MODULATE,GU_TCC_RGBA);
        /* 16-bit UVs (GE transform) arrive as value/32768; DS UVs are 1/16 texel. */
        sceGuTexScale(1.0f/(float)tex->w,1.0f/(float)tex->h);
        sceGuTexOffset(0.0f,0.0f);
        sceGuTexFlush();
    } else sceGuDisable(GU_TEXTURE_2D);
    /* Face culling: the CPU culls its own triangles (cull=3, none here);
       GE-transformed ones keep only the faces the polygon attributes ask for
       (bit 7 front, bit 6 back). */
    if(cull==3u) sceGuDisable(GU_CULL_FACE);
    else { sceGuEnable(GU_CULL_FACE); sceGuFrontFace(((cull==2u)^ge3d_xf_flip)?GU_CW:GU_CCW); }
    sceGuDepthMask(depth_write?GU_FALSE:GU_TRUE);
    if(blend) { sceGuEnable(GU_BLEND); sceGuBlendFunc(GU_ADD,GU_SRC_ALPHA,GU_ONE_MINUS_SRC_ALPHA,0,0); }
    else sceGuDisable(GU_BLEND);
    sceGuEnable(GU_ALPHA_TEST); sceGuAlphaFunc(GU_GREATER,(int)(alpha_test*255u/31u),0xFF);
    sceGuStencilFunc(GU_ALWAYS,0x40|(int)alpha,0xFF); /* opaque: fresh, as translucent_id=255 */
    ge3d_state.xf=xf; ge3d_state.cull=cull;
    ge3d_state.valid=1; ge3d_state.textured=textured && tex; ge3d_state.mode=mode; ge3d_state.alpha=alpha;
    ge3d_state.depth_write=depth_write; ge3d_state.blend=blend; ge3d_state.alpha_test=alpha_test; ge3d_state.split=split; ge3d_state.tid=tid;
    ge3d_state.param=gx3d_tex_param; ge3d_state.palette=palette; ge3d_state.tex=tex;
    if(textured && !tex) ge3d_state.textured=0;
}
static void gx3d_ge_triangle(const Gx3dVertex *a,const Gx3dVertex *b,const Gx3dVertex *c) {
    if(a->w<=0 || b->w<=0 || c->w<=0) { ++gx3d_reject_w; return; }
    if(!ge3d_open) ge3d_begin_frame();
    /* List nearly full: drop the triangle before writing any state, so the
       list can never run past its end (state commands are not checked one
       by one; a full room overran the old 512 KB list and hung the GE). */
    if((unsigned char*)gu_list_current()+(GE3D_BATCH*sizeof(Ge3dVertex)+GE3D_LIST_MARGIN)
       >(unsigned char*)((uintptr_t)ge3d_list[ge3d_cur]|0x40000000u)+GE3D_LIST_BYTES) {
        ++ge3d_list_overflow; return;
    }
    if(ge3d_xbatch_n) ge3d_flush();
    ge3d_xf_now=0;
    ge3d_apply_state();
    const Gx3dVertex *v[3]={a,b,c};
    unsigned alpha=ge3d_state.alpha;
    /* Choose how positions reach the GE (see ge3d_set_projection). */
    float w0=(float)a->w, w1=(float)b->w, w2=(float)c->w;
    float z0=(float)a->z, z1=(float)b->z, z2=(float)c->z;
    unsigned proj=0; float pa=0, pb=0;
    if(a->w!=b->w || a->w!=c->w) {
        float d01=w1-w0, d02=w2-w0;
        float wa=(d01*d01>=d02*d02)?w1:w2, za=(d01*d01>=d02*d02)?z1:z2;
        pa=(za-z0)/(wa-w0); pb=z0-pa*w0;
        float wx=(wa==w1)?w2:w1, zx=(wa==w1)?z2:z1, err=zx-(pa*wx+pb);
        float span=w0>w1?w0:w1; if(w2>span) span=w2;
        if(err*err<=1e-6f*span*span) {
            proj=1;
            /* Snap to the previous projection when within rounding, so one
               mesh does not reload the matrix per triangle. */
            if(ge3d_state.proj==1) {
                float ea=pa-ge3d_state.pa, eb=pb-ge3d_state.pb;
                if(ea*ea<=1e-8f*(pa*pa+1e-12f) && eb*eb<=1e-6f*(span*span)) { pa=ge3d_state.pa; pb=ge3d_state.pb; }
            }
        }
    }
    ge3d_set_projection(proj,pa,pb);
    if(ge3d_batch_n+3u>GE3D_BATCH) ge3d_flush();
    for(unsigned i=0;i<3;i++) {
        Ge3dVertex *o=&ge3d_batch[ge3d_batch_n++];
        float w=(float)v[i]->w;
        o->u=(float)v[i]->s/16.0f; o->v=(float)v[i]->t/16.0f;
        o->color=ge3d_color(v[i]->color&0x7FFFu,alpha);
        if(proj) { o->x=(float)v[i]->x; o->y=(float)v[i]->y; o->z=w; }
        else { o->x=(float)v[i]->x/w; o->y=(float)v[i]->y/w; o->z=(float)v[i]->z/w; }
    }
    ++ge3d_tris; ++gx3d_triangle_count; ++gx3d_frame_triangles;
}
/* A triangle with a vertex outside the GE's safe range (behind or at the
   near plane, past the far plane, or so far off to the side that the GE would
   drop the whole triangle: the near floor in a room walk) takes the exact CPU
   path: the vertices are transformed as gx3d_submit_vertex does, then culled
   and clipped by gx3d_draw_triangle. */
static void ge3d_xf_fallback_tri(const Ge3dXV *const *s) {
    Gx3dVertex v[3];
    for(unsigned i=0;i<3u;i++) {
        v[i].x=s[i]->x; v[i].y=s[i]->y; v[i].z=s[i]->z; v[i].w=GX3D_Q12;
        v[i].color=s[i]->color; v[i].s=(int32_t)(s[i]->u*16.0f); v[i].t=(int32_t)(s[i]->v*16.0f);
        gx3d_apply_matrix(gx3d_clip_cache,&v[i].x,&v[i].y,&v[i].z,&v[i].w);
    }
    ++ge3d_xf_fallback;
    gx3d_draw_triangle(&v[0],&v[1],&v[2]);
}
static void ge3d_xf_tri(const Ge3dXV *a,const Ge3dXV *b,const Ge3dXV *c) {
    /* Wholly outside one plane: the DS clipper returns nothing (as
       gx3d_draw_triangle_body's outcode test). */
    if(a->pad&b->pad&c->pad&0x3F) {
        if(!gx3d_skip_build && gx3d_budget_available()) { ++gx3d_triangle_attempts; ++gx3d_reject_clip; }
        return;
    }
    if((a->pad|b->pad|c->pad)&0x100) { const Ge3dXV *s[3]={a,b,c}; ge3d_xf_fallback_tri(s); return; }
    if(gx3d_skip_build || !gx3d_budget_available()) return;
    ++gx3d_triangle_attempts;
    if(!(gx3d_polygon_attr&0xC0u)) { ++gx3d_reject_cull; return; }
    if(!ge3d_open) ge3d_begin_frame();
    if((unsigned char*)gu_list_current()+(GE3D_BATCH*sizeof(Ge3dVertex)+GE3D_LIST_MARGIN)
       >(unsigned char*)((uintptr_t)ge3d_list[ge3d_cur]|0x40000000u)+GE3D_LIST_BYTES) {
        ++ge3d_list_overflow; return;
    }
    if(ge3d_batch_n) ge3d_flush();
    ge3d_xf_now=1;
    ge3d_apply_state();
    if(ge3d_state.proj!=3u || ge3d_xf_loaded!=gx3d_clip_gen) {
        /* DS clip matrix (Q12): x,y,z rows scaled for value/32768 inputs. */
        ge3d_flush();
        ScePspFMatrix4 m; const int32_t *k=gx3d_clip_cache; const float s=1.0f/512.0f, t=1.0f/4096.0f;
        m.x.x=(float)k[0]*s;  m.x.y=(float)k[1]*s;  m.x.z=(float)k[2]*s;  m.x.w=(float)k[3]*s;
        m.y.x=(float)k[4]*s;  m.y.y=(float)k[5]*s;  m.y.z=(float)k[6]*s;  m.y.w=(float)k[7]*s;
        m.z.x=(float)k[8]*s;  m.z.y=(float)k[9]*s;  m.z.z=(float)k[10]*s; m.z.w=(float)k[11]*s;
        m.w.x=(float)k[12]*t; m.w.y=(float)k[13]*t; m.w.z=(float)k[14]*t; m.w.w=(float)k[15]*t;
        sceGuSetMatrix(GU_PROJECTION,&m);
        ge3d_state.proj=3u; ge3d_xf_loaded=gx3d_clip_gen; ++ge3d_xf_matrix_loads;
    }
    if(ge3d_xbatch_n+3u>GE3D_BATCH) ge3d_flush();
    unsigned alpha=ge3d_state.alpha;
    Ge3dXV *o=&ge3d_xbatch[ge3d_xbatch_n]; ge3d_xbatch_n+=3u;
    o[0]=*a; o[1]=*b; o[2]=*c;
    o[0].color=ge3d_color(a->color&0x7FFFu,alpha); o[1].color=ge3d_color(b->color&0x7FFFu,alpha); o[2].color=ge3d_color(c->color&0x7FFFu,alpha);
    ++ge3d_tris; ++gx3d_triangle_count; ++gx3d_frame_triangles; ++ge3d_xf_tris;
}
static Ge3dXV ge3d_xv[4];
static float ge3d_xf_fm[16]; static unsigned ge3d_xf_fm_gen;
static void gx3d_xf_vertex(int32_t x,int32_t y,int32_t z) {
    Ge3dXV v; v.u=(float)gx3d_tex_coord[0]*(1.0f/16.0f); v.v=(float)gx3d_tex_coord[1]*(1.0f/16.0f); v.color=gx3d_color;
    v.x=(short)x; v.y=(short)y; v.z=(short)z;
    {   /* Safe-range test in float (clip units, Q12 like the DS): in front
           of the near plane, before the far plane, |x|,|y| < 8w so the
           projected vertex stays well inside the GE's 4096-pixel space. */
        if(ge3d_xf_fm_gen!=gx3d_clip_gen) {
            for(unsigned i=0;i<12u;i++) ge3d_xf_fm[i]=(float)gx3d_clip_cache[i]*(1.0f/4096.0f);
            for(unsigned i=12;i<16u;i++) ge3d_xf_fm[i]=(float)gx3d_clip_cache[i];
            ge3d_xf_fm_gen=gx3d_clip_gen;
        }
        const float *m=ge3d_xf_fm; float fx=(float)v.x, fy=(float)v.y, fz=(float)v.z;
        float cw=m[3]*fx+m[7]*fy+m[11]*fz+m[15];
        float cx=m[0]*fx+m[4]*fy+m[8]*fz+m[12];
        float cy=m[1]*fx+m[5]*fy+m[9]*fz+m[13];
        float cz=m[2]*fx+m[6]*fy+m[10]*fz+m[14];
        float lim=8.0f*cw;
        unsigned oc=(cx>cw)|((cx<-cw)<<1)|((cy>cw)<<2)|((cy<-cw)<<3)|((cz>cw)<<4)|((cz<-cw)<<5);
        /* UVs travel as 16-bit: generated ones (texture matrix) can be wider. */
        int32_t s0=(int32_t)gx3d_tex_coord[0], t0=(int32_t)gx3d_tex_coord[1];
        unsigned uv_ok=s0>=-32768 && s0<=32767 && t0>=-32768 && t0<=32767;
        unsigned safe=cw>64.0f && !(oc&0x30u) && cx<lim && cx>-lim && cy<lim && cy>-lim;
        if(!uv_ok) ++ge3d_xf_uv_wide;
        v.pad=(short)(oc|(safe?0u:0x100u));
    }
    if(gx3d_primitive==0) {
        ge3d_xv[gx3d_vertex_slot++%3u]=v;
        if(gx3d_vertex_slot>=3u) { ge3d_xf_tri(&ge3d_xv[0],&ge3d_xv[1],&ge3d_xv[2]); gx3d_vertex_slot=0; }
    } else if(gx3d_primitive==1) {
        ge3d_xv[gx3d_vertex_slot++%4u]=v;
        if(gx3d_vertex_slot==4u) {
            ge3d_xf_tri(&ge3d_xv[0],&ge3d_xv[1],&ge3d_xv[2]); ge3d_xf_tri(&ge3d_xv[0],&ge3d_xv[2],&ge3d_xv[3]);
            gx3d_vertex_slot=0;
        }
    } else if(gx3d_primitive==2) {
        if(gx3d_vertex_slot<2u) ge3d_xv[gx3d_vertex_slot++]=v;
        else {
            ge3d_xv[2]=v;
            if(!(gx3d_vertex_slot&1u)) ge3d_xf_tri(&ge3d_xv[0],&ge3d_xv[1],&ge3d_xv[2]);
            else ge3d_xf_tri(&ge3d_xv[1],&ge3d_xv[0],&ge3d_xv[2]);
            ge3d_xv[0]=ge3d_xv[1]; ge3d_xv[1]=ge3d_xv[2];
            ++gx3d_vertex_slot;
        }
    } else if(gx3d_primitive==3) {
        ge3d_xv[gx3d_vertex_slot++&3u]=v;
        if(gx3d_vertex_slot==4u) {
            ge3d_xf_tri(&ge3d_xv[0],&ge3d_xv[1],&ge3d_xv[2]); ge3d_xf_tri(&ge3d_xv[1],&ge3d_xv[3],&ge3d_xv[2]);
            gx3d_vertex_slot=2u; ge3d_xv[0]=ge3d_xv[2]; ge3d_xv[1]=ge3d_xv[3];
        }
    }
}
/* SwapBuffers: hand the frame to the GE (it may already be drawing). */
static void gx3d_ge_swap(void) {
    if(ge3d_sync_publish) ge3d_sync_pending(); /* two swaps before a VBlank */
    if(ge3d_open) {
        ge3d_flush();
        { /* fence: one white pixel at slot 2+buffer after the frame */
            typedef struct { unsigned int color; short x, y, z, pad; } Ge3dFenceV;
            Ge3dFenceV *q=(Ge3dFenceV*)sceGuGetMemory(2*sizeof(Ge3dFenceV));
            q[0].color=q[1].color=0xFFFFFFFFu; q[0].x=(short)(2u+ge3d_cur); q[0].y=0; q[1].x=(short)(3u+ge3d_cur); q[1].y=1;
            q[0].z=q[1].z=0; q[0].pad=q[1].pad=0;
            sceGuDisable(GU_DEPTH_TEST); sceGuDisable(GU_TEXTURE_2D); sceGuDisable(GU_BLEND); sceGuDisable(GU_ALPHA_TEST);
            sceGuDisable(GU_STENCIL_TEST); sceGuDisable(GU_SCISSOR_TEST); sceGuPixelMask(0);
            sceGuDrawBufferList(GU_PSM_8888,(void*)GE3D_FENCE,64);
            sceGuOffset(2048,2048); sceGuScissor(0,0,64,1);
            sceGuDrawArray(GU_SPRITES,GU_COLOR_8888|GU_VERTEX_16BIT|GU_TRANSFORM_2D,2,0,q);
        }
        *ge3d_fence_px(2u+ge3d_cur)=0; ge3d_list_busy[ge3d_cur]=1;
        unsigned int *start=gu_list->start;
        sceGuFinish();
        ge3d_pending_qid=sceGeListEnQueue(start,NULL,-1,NULL); ge3d_enq_t=sceKernelGetSystemTimeLow();
        ge3d_pending_buf=ge3d_cur; ge3d_pending_state=1; ge3d_pending_synced=0; ge3d_open=0;
    } else ge3d_pending_state=gx3d_skip_build?0u:2u; /* skipped: keep; empty: clear */
    ++ge3d_frames;
}
/* Step 3 (fast mode, full-screen GE present): render2d composes only the
   2D layers into an RGBA overlay and the GE blends it over its own 3D
   frame, so the 3D frame is read back into gx3d_displayed only when
   something reads it (display capture, exact composition, savestates,
   test dumps): ~10 ms per 3D frame on the PSP (uncached VRAM reads). */
static int render_ge2d_on; /* set by the PSP front end */
static unsigned dispcap_active; /* display_bus.h */
static void gx3d_ge_readback(void) {
    if(!ge3d_readback_pending) return;
    ge3d_readback_pending=0;
    ge3d_wait_buf(ge3d_shown_buf);
    unsigned t0=sceKernelGetSystemTimeLow();
    const uint32_t *base=(const uint32_t*)(0x44000000u+(ge3d_shown_buf?GE3D_FB1:GE3D_FB0));
    for(unsigned i=0;i<256u*192u;i++) {
        uint32_t p=base[ge3d_mapy[i>>8]*GE3D_STRIDE+ge3d_mapx[i&255u]]; unsigned st=p>>24;
        if(st&0x80u) { gx3d_displayed[i]=0; gx3d_displayed_alpha[i]=0; continue; }
        gx3d_displayed[i]=(uint16_t)(0x8000u|((p>>3)&31u)|(((p>>11)&31u)<<5)|(((p>>19)&31u)<<10));
        gx3d_displayed_alpha[i]=(uint8_t)(st&31u);
    }
    ge3d_readback_us+=sceKernelGetSystemTimeLow()-t0;
}
/* VBlank: the frame the game swapped becomes the displayed 3D frame. */
static void gx3d_ge_publish(void) {
    if(ge3d_pending_state==2u) {
        ge3d_readback_pending=0;
        memset(gx3d_displayed,0,sizeof(gx3d_displayed));
        memset(gx3d_displayed_alpha,0,sizeof(gx3d_displayed_alpha));
    } else if(ge3d_pending_state==1u) {
        if(ge3d_sync_publish) ge3d_sync_pending();
        ge3d_shown_buf=ge3d_pending_buf; ge3d_shown_valid=1;
        ge3d_readback_pending=1;
        if(!render_ge2d_on || !m5_fast || dispcap_active) gx3d_ge_readback();
    }
    if(ge3d_pending_state==2u) ge3d_shown_valid=0;
    ge3d_pending_state=0;
}

static void gx3d_ge_init(void) {
    /* The lists are written through the uncached alias: drop any cache
       lines left from zeroing BSS so none is later written back over them. */
    if(!ge3d_list[0]) {
        SceUID lb=sceKernelAllocPartitionMemory(2,"ge3dlist",PSP_SMEM_Low,(SceSize)(2u*GE3D_LIST_BYTES+64u),NULL);
        if(lb<0) { report("GE3D_LIST alloc failed %08X: 3D on CPU\n",(unsigned)lb); gx3d_ge_on=0; return; }
        unsigned char *base=(unsigned char*)(((uintptr_t)sceKernelGetBlockHeadAddr(lb)+63u)&~(uintptr_t)63u);
        ge3d_list[0]=(unsigned int*)base; ge3d_list[1]=(unsigned int*)(base+GE3D_LIST_BYTES);
        report("GE3D_LIST kb=%u\n",2u*GE3D_LIST_BYTES/1024u);
    }
    sceKernelDcacheWritebackInvalidateRange(ge3d_list[0],2u*GE3D_LIST_BYTES);
    if(!ge3d_pool) {
        int free_bytes=sceKernelMaxFreeMemSize(), size=free_bytes-2*1024*1024;
        if(size>6*1024*1024) size=6*1024*1024;
        if(size>=512*1024) {
            SceUID block=sceKernelAllocPartitionMemory(2,"ge3dtex",PSP_SMEM_Low,(SceSize)size+64,NULL);
            if(block>=0) {
                ge3d_pool=(unsigned char*)(((uintptr_t)sceKernelGetBlockHeadAddr(block)+63u)&~(uintptr_t)63u);
                ge3d_pool_size=(unsigned)size;
            }
        }
        report("GE3D_POOL free_kb=%d pool_kb=%u\n",free_bytes/1024,ge3d_pool_size/1024u);
    }
    sceGuInit();
    sceGuStart(GU_DIRECT,ge3d_list[0]);
    /* sceGuDrawBuffer, not ...List: only it records the pixel format that
       sceGuClear uses to place the clear stencil (else 8888 clears put the
       stencil at bit 31 and 0x80 becomes 0). */
    for(unsigned x=0;x<256u;x++) ge3d_mapx[x]=(uint16_t)((x*ge3d_w+ge3d_w/2u)/256u);
    for(unsigned y=0;y<192u;y++) ge3d_mapy[y]=(uint16_t)((y*ge3d_h+ge3d_h/2u)/192u);
    sceGuDrawBuffer(GU_PSM_8888,(void*)GE3D_FB0,GE3D_STRIDE);
    sceGuDepthBuffer((void*)GE3D_ZB,GE3D_STRIDE);
    /* sceGuClear and the drawing region take their size from here. The GU
       display is never switched on (sceGuDisplay), so the PSP screen stays
       the CPU-drawn framebuffer. */
    sceGuDispBuffer((int)ge3d_w,(int)ge3d_h,(void*)GE3D_FB0,GE3D_STRIDE);
    sceGuFinish();
    sceGuSync(0,0);
    memset(&ge3d_state,0,sizeof(ge3d_state));
    gx3d_ge_on=1;
}

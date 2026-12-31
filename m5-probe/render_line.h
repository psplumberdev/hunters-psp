/* Line-at-a-time 2D compositor: the same results as render_composite_pixel()
   for x=0..width-1 (checked pixel for pixel by M5_RENDER_CHECK on the host),
   with registers decoded once per line and VRAM read through the per-page
   bank-mask cache instead of vram_read()'s nine-bank loop per pixel. */
static const uint16_t *render_page_mask;
static inline void render_vram_begin(void) {
    if(!vram_map_current()) vram_map_rebuild();
    render_page_mask=vram_mask_cache[CurCPU&1u];
}
static inline __attribute__((always_inline)) unsigned render_page_bits(uint32_t a) {
    uint16_t *e=(uint16_t*)&render_page_mask[(a>>14)&1023u];
    if(*e==0xFFFFu) *e=(uint16_t)vram_mask_compute(a);
    return *e;
}
/* Bytes of VRAM at a, contiguous to the end of its 16 KiB page, when that
   page maps to exactly one bank; render_zero_bytes when it maps to none
   (rv8/rv16 read 0 there); NULL when banks overlap (use rv8/rv16). */
static const uint8_t render_zero_bytes[1024];
static inline __attribute__((always_inline)) const uint8_t *render_vram_ptr(uint32_t a) {
    unsigned m=render_page_bits(a);
    if(m&(m-1u)) return NULL;
    if(!m) return render_zero_bytes;
    unsigned b=(unsigned)__builtin_ctz(m);
    return vram+vram_offset[b]+(a&(vram_size[b]-1u));
}
/* a is always in 0x06xxxxxx here (BG/OBJ engine windows). */
static inline unsigned rv8(uint32_t a) {
    unsigned m=render_page_bits(a);
    if(!(m&(m-1u))) {
        if(!m) return 0;
        unsigned b=(unsigned)__builtin_ctz(m);
        return vram[vram_offset[b]+(a&(vram_size[b]-1u))];
    }
    return vram_read(a,1);
}
static inline unsigned rv16(uint32_t a) {
    a&=~1u;
    unsigned m=render_page_bits(a);
    if(!(m&(m-1u))) {
        if(!m) return 0;
        unsigned b=(unsigned)__builtin_ctz(m);
        const uint8_t *p=vram+vram_offset[b]+(a&(vram_size[b]-1u));
        return p[0]|((unsigned)p[1]<<8);
    }
    return vram_read(a,2);
}
static inline uint16_t rpal(unsigned engine,unsigned index) {
    const uint8_t *p=(const uint8_t*)palette_ram+engine*0x400u+index*2u;
    return (uint16_t)((p[0]|(p[1]<<8))&0x7FFFu);
}

static void render_text_line(unsigned engine,unsigned bg,uint32_t cnt,unsigned y0,
                             unsigned width_px,uint16_t *out) {
    unsigned control=render_reg16(engine,8+bg*2);
    unsigned size=control>>14, width=(size&1u)?512:256, height=(size&2u)?512:256;
    unsigned hofs=render_reg16(engine,0x10+bg*4);
    unsigned y=(y0+render_reg16(engine,0x12+bg*4))&(height-1);
    uint32_t base=engine?0x06200000u:0x06000000u;
    unsigned screen_base=((control>>8)&31u)*0x800u;
    unsigned char_base=((control>>2)&15u)*0x4000u;
    if(!engine) { screen_base+=((cnt>>27)&7u)*0x10000u; char_base+=((cnt>>24)&7u)*0x10000u; }
    unsigned is8=(control&0x80u)!=0;
    uint32_t row_base=base+screen_base+(y>>8)*(width>>8)*0x800u+((y&255u)>>3)*64u;
    unsigned last_tile=~0u, entry=0;
    /* A tile row (8 or 4 bytes, aligned) never crosses a 16 KiB page: find
       its bytes once per tile instead of once per pixel. */
    uint32_t row_addr=0; const uint8_t *row=NULL;
    for(unsigned x0=0;x0<width_px;x0++) {
        unsigned x=(x0+hofs)&(width-1);
        unsigned tile=x>>3;
        if(tile!=last_tile) {
            entry=rv16(row_base+(x>>8)*0x800u+((x&255u)>>3)*2u);
            last_tile=tile;
            unsigned ty=y&7u;
            if(entry&0x800u) ty^=7u;
            row_addr=is8 ? base+char_base+(entry&1023u)*64u+ty*8u
                         : base+char_base+(entry&1023u)*32u+ty*4u;
            row=render_vram_ptr(row_addr);
            /* A wholly transparent tile row, entered at its first pixel:
               its eight pixels are 0 whatever the flips and palette. */
            if(row && !(x&7u) && x0+8u<=width_px &&
               !(is8 ? (row[0]|row[1]|row[2]|row[3]|row[4]|row[5]|row[6]|row[7]) : (row[0]|row[1]|row[2]|row[3]))) {
                if(x==0 && y==0) { render_bg_entry_sample[engine][bg]=entry; render_bg_index_sample[engine][bg]=0; }
                for(unsigned k=0;k<8u;k++) out[x0+k]=0;
                x0+=7u; continue;
            }
        }
        if(x==0 && y==0) render_bg_entry_sample[engine][bg]=entry;
        unsigned tx=x&7u;
        if(entry&0x400u) tx^=7u;
        unsigned index;
        if(is8) index=row?row[tx]:rv8(row_addr+tx);
        else {
            index=row?row[tx/2u]:rv8(row_addr+tx/2u);
            index=(index>>((tx&1u)*4))&15u;
            if(index) index+=((entry>>12)&15u)*16u;
        }
        if(x==0 && y==0) render_bg_index_sample[engine][bg]=index;
        out[x0]=index?(uint16_t)(0x8000u|rpal(engine,index)):0;
    }
}

static void render_affine_line(unsigned engine,unsigned bg,unsigned kind,unsigned y,
                               unsigned width_px,uint16_t *out) {
    unsigned control=render_reg16(engine,8+bg*2), affine=0x20u+(bg-2u)*16u;
    int32_t refx=(int32_t)(render_reg32(engine,affine+8)<<4)>>4;
    int32_t refy=(int32_t)(render_reg32(engine,affine+12)<<4)>>4;
    int32_t pa=(int16_t)render_reg16(engine,affine), pb=(int16_t)render_reg16(engine,affine+2);
    int32_t pc=(int16_t)render_reg16(engine,affine+4), pd=(int16_t)render_reg16(engine,affine+6);
    unsigned size=control>>14, bitmap=kind==3 && (control&0x80u);
    unsigned width=bitmap ? (size==0?128:size==1?256:512) : 128u<<size;
    unsigned height=bitmap ? (size==0?128:size==3?512:256) : width;
    unsigned wrap=(control&0x2000u)!=0;
    uint32_t base=engine?0x06200000u:0x06000000u;
    unsigned char_base=((control>>2)&15u)*0x4000u, screen_base=((control>>8)&31u)*0x800u;
    if(!engine) {
        uint32_t cnt=render_reg32(engine,0);
        char_base+=((cnt>>24)&7u)*0x10000u; screen_base+=((cnt>>27)&7u)*0x10000u;
    }
    uint32_t bitmap_base=base+((control>>8)&31u)*0x4000u;
    /* Same 32-bit wrapping arithmetic as render_affine_pixel. */
    int32_t fx=(int32_t)((uint32_t)refx+(uint32_t)(pb*(int32_t)y));
    int32_t fy=(int32_t)((uint32_t)refy+(uint32_t)(pd*(int32_t)y));
    /* Unscaled, unrotated 16-bit bitmap row wholly inside the bitmap: the
       pixels are consecutive halfwords; copy them a VRAM page at a time. */
    if(bitmap && !(control&4u) && pa==256 && pc==0) { /* same for 8-bit indices */
        int px0=fx>>8, py=fy>>8;
        if(px0>=0 && py>=0 && py<(int)height && px0+(int)width_px<=(int)width) {
            uint32_t addr=bitmap_base+(unsigned)py*width+(unsigned)px0;
            for(unsigned x=0;x<width_px;) {
                unsigned left=0x4000u-(addr&0x3FFFu);
                if(left>width_px-x) left=width_px-x;
                const uint8_t *p=render_vram_ptr(addr);
                for(unsigned k=0;k<left;k++) {
                    unsigned index=p?p[k]:rv8(addr+k);
                    out[x+k]=index?(uint16_t)(0x8000u|rpal(engine,index)):0;
                }
                x+=left; addr+=left;
            }
            return;
        }
    }
    if(bitmap && (control&4u) && pa==256 && pc==0) {
        int px0=fx>>8, py=fy>>8;
        if(px0>=0 && py>=0 && py<(int)height && px0+(int)width_px<=(int)width) {
            uint32_t addr=bitmap_base+2u*((unsigned)py*width+(unsigned)px0);
            for(unsigned x=0;x<width_px;) {
                unsigned left=(0x4000u-(addr&0x3FFFu))/2u;
                if(left>width_px-x) left=width_px-x;
                const uint8_t *p=render_vram_ptr(addr);
                if(p) for(unsigned k=0;k<left;k++) out[x+k]=(uint16_t)(p[2u*k]|((unsigned)p[2u*k+1u]<<8));
                else for(unsigned k=0;k<left;k++) out[x+k]=(uint16_t)rv16(addr+2u*k);
                x+=left; addr+=2u*left;
            }
            return;
        }
    }
    for(unsigned x=0;x<width_px;x++,fx=(int32_t)((uint32_t)fx+(uint32_t)pa),fy=(int32_t)((uint32_t)fy+(uint32_t)pc)) {
        int px=fx>>8, py=fy>>8;
        if(!wrap && (px<0 || py<0 || px>=(int)width || py>=(int)height)) { out[x]=0; continue; }
        unsigned tx=(unsigned)px&(width-1), ty=(unsigned)py&(height-1);
        if(bitmap) {
            if(control&4u) { out[x]=(uint16_t)rv16(bitmap_base+2u*(ty*width+tx)); continue; }
            unsigned index=rv8(bitmap_base+ty*width+tx);
            out[x]=index?(uint16_t)(0x8000u|rpal(engine,index)):0;
            continue;
        }
        unsigned map_index=(ty/8u)*(width/8u)+tx/8u, tile;
        if(kind==2) tile=rv8(base+screen_base+map_index);
        else tile=rv16(base+screen_base+map_index*2u);
        tx&=7; ty&=7;
        if(tile&0x400u) tx^=7;
        if(tile&0x800u) ty^=7;
        unsigned index=rv8(base+char_base+(tile&1023u)*64u+ty*8u+tx);
        out[x]=index?(uint16_t)(0x8000u|rpal(engine,index)):0;
    }
}

/* OBJ line: objects in OAM order; a later object replaces only with a
   strictly lower priority value (render_obj_pixel's tie rule). */
/* Objects that can show at all (not disabled, shape not 3), in OAM order,
   with their top and height: built once per snapshot and engine (OAM cannot
   change while a snapshot composes), so a line visits only these. Shape 3
   still makes every line report unsupported, as the full scan did. */
static uint8_t render_objl_idx[2][128], render_objl_n[2], render_objl_bad[2];
static int16_t render_objl_sy[2][128]; static uint8_t render_objl_h[2][128];
static unsigned render_objl_epoch[2];
static unsigned render_obj_line_any; /* the last line drew into its buffers */
static unsigned render_obj_line_draw(unsigned engine,uint32_t cnt,unsigned y,unsigned width_px,
                                     uint16_t *color_out,uint8_t *prio_out,uint8_t *semi_out) {
    static const unsigned sq[4]={8,16,32,64}, hz[4]={8,8,16,32}, vt[4]={16,32,32,64};
    static const unsigned square[4]={8,16,32,64};
    static const unsigned horizontal[4][2]={{16,8},{32,8},{32,16},{64,32}};
    static const unsigned vertical[4][2]={{8,16},{8,32},{16,32},{32,64}};
    uint32_t base=engine?0x06600000u:0x06400000u;
    if(render_objl_epoch[engine]!=render_epoch) {
        unsigned n=0, any_bad=0;
        for(unsigned object=0;object<128;object++) {
            unsigned attr0=render_oam16(engine,object*4u), attr1=render_oam16(engine,object*4u+1u);
            unsigned affine_mode=(attr0>>8)&3u, shape=(attr0>>14)&3u, size=attr1>>14;
            if(affine_mode==2u) continue;
            if(shape==3u) { any_bad=1; continue; }
            unsigned h=shape==0u?sq[size]:shape==1u?hz[size]:vt[size];
            if(affine_mode==3u) h*=2u;
            int sy=(int)(attr0&0xFFu); if(sy>=192) sy-=256;
            /* sy is -64..191, so the wrapped test (sy+256) never meets a
               visible line: an object above the screen can never draw. */
            if(sy+(int)h<=0) continue;
            render_objl_idx[engine][n]=(uint8_t)object; render_objl_sy[engine][n]=(int16_t)sy; render_objl_h[engine][n]=(uint8_t)h; ++n;
        }
        render_objl_n[engine]=(uint8_t)n; render_objl_bad[engine]=(uint8_t)any_bad; render_objl_epoch[engine]=render_epoch;
    }
    unsigned bad=render_objl_bad[engine], drew=0;
    for(unsigned k=0;k<render_objl_n[engine];k++) {
        unsigned object=render_objl_idx[engine][k];
        int sy=render_objl_sy[engine][k]; unsigned h=render_objl_h[engine][k];
        int by=(int)y-sy;
        if(!(by>=0 && by<(int)h)) {
            by=(int)y-(sy+256);
            if(!(by>=0 && by<(int)h)) continue;
        }
        if(!drew) { for(unsigned x=0;x<width_px;x++) { prio_out[x]=4; color_out[x]=0; semi_out[x]=0; } drew=1; }
        unsigned attr0=render_oam16(engine,object*4u), attr1=render_oam16(engine,object*4u+1u);
        unsigned affine_mode=(attr0>>8)&3u, shape=(attr0>>14)&3u, size=attr1>>14;
        unsigned attr2=render_oam16(engine,object*4u+2u);
        unsigned width,height;
        if(shape==0u) width=height=square[size];
        else if(shape==1u) { width=horizontal[size][0]; height=horizontal[size][1]; }
        else { width=vertical[size][0]; height=vertical[size][1]; }
        unsigned affine=affine_mode&1u, box_w=width;
        if(affine_mode==3u) box_w*=2u;
        unsigned object_mode=(attr0>>10)&3u;
        if(object_mode==2u) continue;
        unsigned object_priority=(attr2>>10)&3u;
        int sx=(int)(attr1&0x1FFu); if(sx>=256) sx-=512;
        int pa=0,pb=0,pc=0,pd=0;
        if(affine) {
            unsigned group=(attr1>>9)&31u;
            pa=(int16_t)render_oam16(engine,group*16u+3u);
            pb=(int16_t)render_oam16(engine,group*16u+7u);
            pc=(int16_t)render_oam16(engine,group*16u+11u);
            pd=(int16_t)render_oam16(engine,group*16u+15u);
        }
        unsigned box_h=affine_mode==3u?height*2u:height;
        int x_start=sx<0?0:sx, x_end=sx+(int)box_w;
        if(x_end>(int)width_px) x_end=(int)width_px;
        unsigned tile=(attr2&0x3FFu);
        unsigned is8=(attr0>>13)&1u;
        for(int x=x_start;x<x_end;x++) {
            if(object_priority>=prio_out[x]) continue;
            int bx=x-sx;
            int px,py;
            if(affine) {
                int dx=bx-(int)box_w/2, dy=by-(int)box_h/2;
                px=((pa*dx+pb*dy)>>8)+(int)width/2;
                py=((pc*dx+pd*dy)>>8)+(int)height/2;
                if(px<0 || py<0 || px>=(int)width || py>=(int)height) continue;
            } else {
                px=bx; py=by;
                if((attr1>>12)&1u) px=(int)width-1-px;
                if((attr1>>13)&1u) py=(int)height-1-py;
            }
            unsigned color;
            if(object_mode==3u) {
                uint32_t address;
                if(cnt&(1u<<6)) address=tile*(128u<<((cnt>>22)&1u))+((unsigned)py*width+(unsigned)px)*2u;
                else {
                    unsigned wide=(cnt>>5)&1u, mask=wide?31u:15u, stride=wide?256u:128u;
                    address=((tile&mask)*8u+((tile/(mask+1u))*8u+(unsigned)py)*stride+(unsigned)px)*2u;
                }
                unsigned value=rv16(base+address);
                if(!(value&0x8000u) || !(attr2>>12)) continue;
                color=value&0x7FFFu;
            } else {
                unsigned tiles_x=width/8u, tile_row=(unsigned)py/8u, tile_col=(unsigned)px/8u;
                unsigned tile_bytes=is8?64u:32u, t=tile, offset;
                if(cnt&(1u<<4)) {
                    unsigned boundary=32u<<((cnt>>20)&3u);
                    offset=t*boundary+(tile_row*tiles_x+tile_col)*tile_bytes;
                } else {
                    if(is8) t&=~1u;
                    offset=t*32u+tile_row*1024u+tile_col*tile_bytes;
                }
                unsigned tx=(unsigned)px&7u, ty=(unsigned)py&7u;
                uint32_t address=base+offset;
                unsigned index;
                if(is8) index=rv8(address+ty*8u+tx);
                else {
                    unsigned packed=rv8(address+ty*4u+tx/2u);
                    index=(packed>>((tx&1u)*4u))&15u;
                    if(index) index+=(attr2>>12)*16u;
                }
                if(!index) continue;
                color=rpal(engine,0x100u+(index&255u));
            }
            prio_out[x]=(uint8_t)object_priority;
            semi_out[x]=object_mode==1u;
            color_out[x]=(uint16_t)(0x8000u|color);
            ++render_obj_pixels[engine];
        }
    }
    render_obj_line_any=drew;
    return bad;
}

#if M5_LEAN_BANKS_BUILT
/* Fast builds: text BG lines are kept from one snapshot to the next and
   reused while nothing they read has changed: the engine, DISPCNT's mode and
   base bits, the BG's control and scroll, VRAM contents (render_vram_gen) and
   mapping, palette RAM (graphics_palette_writes). A snapshot composes y=0..
   191 in order with no guest code in between, so the key is taken at y=0. */
#define RENDER_BGC 1
typedef struct { uint32_t engine, cnt, control, hofs, vofs, vgen, pgen; uint8_t vctl[9]; } RenderBgKey;
static RenderBgKey render_bgc_key[4];
static unsigned render_bgc_valid[4], render_bgc_mode[4]; /* mode: 1 reuse, 2 fill */
static uint16_t render_bgc_line[4][192][256];
static uint8_t render_bgc_opaque[4][192];
static uint16_t render_bgc_sample[4][2];
#endif
static void render_composite_line(unsigned engine,uint32_t cnt,unsigned y,unsigned width_px,
                                  uint16_t *out,unsigned *unsupported) {
    static uint16_t bgline[4][256], objline[256];
    static uint8_t alpha3d[256], objprio[256], objsemi[256];
    unsigned layers=(cnt>>8)&15u, bg_mode=cnt&7u;
    unsigned powered=(video_power&(engine?0x200u:2u))!=0;
    unsigned active[4], rank[4], n=0, obj=0;
    const uint16_t *src[4];
    /* 3D alpha by x: read only where the 3D pixel is opaque (bit 15), where
       the copy would hold gx3d_displayed_alpha's own value. */
    const uint8_t *a3p=alpha3d;
#ifdef M5_GE3D
    if(!engine && (cnt&8u) && !render_ge2d_line_over) gx3d_ge_readback();
#endif
    render_vram_begin();
#ifdef RENDER_BGC
    /* Only whole snapshots (render_snapshot) use the cache: a display-capture
       line is composed mid-frame, while the game may be changing VRAM. */
    if(!render_bgc_on) { for(unsigned bg=0;bg<4;bg++) render_bgc_mode[bg]=0; }
    else if(!y) for(unsigned bg=0;bg<4;bg++) {
        render_bgc_mode[bg]=0;
        if(width_px!=256u || !powered || !(layers&(1u<<bg)) || (!engine && !bg && (cnt&8u)) || render_bg_kind(bg_mode,bg)!=1u) continue;
        RenderBgKey k; memset(&k,0,sizeof k);
        k.engine=engine; k.cnt=cnt&0x7F000007u; k.control=render_reg16(engine,8+bg*2);
        k.hofs=render_reg16(engine,0x10+bg*4); k.vofs=render_reg16(engine,0x12+bg*4);
        { /* text BG reads its map (up to 8 KiB) and tiles (up to 64 KiB) */
          uint32_t base=engine?0x06200000u:0x06000000u;
          unsigned sb=((k.control>>8)&31u)*0x800u, cb=((k.control>>2)&15u)*0x4000u;
          if(!engine) { sb+=((cnt>>27)&7u)*0x10000u; cb+=((cnt>>24)&7u)*0x10000u; }
          unsigned banks=0;
          for(uint32_t a=(base+sb)&~0x3FFFu;a<base+sb+0x2000u;a+=0x4000u) banks|=render_page_bits(a);
          for(uint32_t a=base+cb;a<base+cb+0x10000u;a+=0x4000u) banks|=render_page_bits(a);
          uint32_t g=banks*2654435761u;
          while(banks) { g+=vram_bank_gen[__builtin_ctz(banks)]; banks&=banks-1u; }
          k.vgen=g; }
        k.pgen=graphics_palette_writes;
        for(unsigned b=0;b<9;b++) k.vctl[b]=vram_control[b];
#ifdef PROBE_HOST_TEST
        { static int st=-1; static unsigned long hit,miss,why[4]; if(st<0) st=getenv("M5_BGC_STATS")!=0;
          if(st) { if(render_bgc_valid[bg] && !memcmp(&k,&render_bgc_key[bg],sizeof k)) ++hit; else { ++miss;
              if(k.vgen!=render_bgc_key[bg].vgen) ++why[0]; if(k.pgen!=render_bgc_key[bg].pgen) ++why[1];
              if(k.hofs!=render_bgc_key[bg].hofs || k.vofs!=render_bgc_key[bg].vofs) ++why[2]; if(k.control!=render_bgc_key[bg].control || k.cnt!=render_bgc_key[bg].cnt) ++why[3]; }
            if(((hit+miss)&1023u)==0) fprintf(stderr,"BGC hit=%lu miss=%lu vram=%lu pal=%lu scroll=%lu ctl=%lu\n",hit,miss,why[0],why[1],why[2],why[3]); } }
#endif
        if(render_bgc_valid[bg] && !memcmp(&k,&render_bgc_key[bg],sizeof k)) {
            render_bgc_mode[bg]=1;
            render_bg_entry_sample[engine][bg]=render_bgc_sample[bg][0];
            render_bg_index_sample[engine][bg]=render_bgc_sample[bg][1];
        } else { render_bgc_key[bg]=k; render_bgc_valid[bg]=0; render_bgc_mode[bg]=2; }
    }
#endif
    if(powered) {
        for(unsigned bg=0;bg<4;bg++) if(layers&(1u<<bg)) {
            unsigned p=render_reg16(engine,8+bg*2)&3u;
            unsigned is3d=!engine && !bg && (cnt&8u);
            if(is3d) {
                src[bg]=bgline[bg];
                unsigned hofs=render_reg16(engine,0x10);
                if(render_ge2d_line_over) { /* GE compose: the 3D layer counts as opaque everywhere */
                    src[bg]=render_ge2d_opaque;
                } else
                if(!(hofs&511u) && y<GX3D_HEIGHT && width_px<=256u) { /* unscrolled: the row itself */
                    src[bg]=&gx3d_displayed[y*256u];
                    a3p=&gx3d_displayed_alpha[y*256u];
                } else
                for(unsigned x=0;x<width_px;x++) {
                    unsigned sx=(x+hofs)&511u;
                    uint16_t pixel=gx3d_pixel(sx,y);
                    alpha3d[x]=(pixel && sx<256u)?gx3d_displayed_alpha[y*256u+sx]:31u;
                    bgline[bg][x]=pixel;
                }
            } else {
                unsigned kind=render_bg_kind(bg_mode,bg);
                if(!kind) continue;
                src[bg]=bgline[bg];
#ifdef RENDER_BGC
                if(render_bgc_mode[bg]==1u) {
                    if(!render_bgc_opaque[bg][y]) continue; /* empty line: never shows */
                    src[bg]=render_bgc_line[bg][y];
                } else if(render_bgc_mode[bg]==2u) {
                    uint16_t *l=render_bgc_line[bg][y]; unsigned any=0;
                    render_text_line(engine,bg,cnt,y,width_px,l);
                    for(unsigned x=0;x<256u;x++) any|=l[x];
                    render_bgc_opaque[bg][y]=(uint8_t)(any>>15);
                    if(!y) { render_bgc_sample[bg][0]=render_bg_entry_sample[engine][bg]; render_bgc_sample[bg][1]=render_bg_index_sample[engine][bg]; }
                    if(y==191u) render_bgc_valid[bg]=1;
                    if(!(any>>15)) continue;
                    src[bg]=l;
                } else
#endif
                if(kind==1) render_text_line(engine,bg,cnt,y,width_px,bgline[bg]);
                else render_affine_line(engine,bg,kind,y,width_px,bgline[bg]);
            }
            active[n]=bg; rank[n]=p*8u+1u+bg; ++n;
        }
        if(cnt&(1u<<12)) {
            obj=1;
            if(render_obj_line_draw(engine,cnt,y,width_px,objline,objprio,objsemi)) *unsupported|=1;
            obj=render_obj_line_any;
        }
    }
    uint16_t backdrop=rpal(engine,0);
    unsigned control=render_reg16(engine,0x50), effect=(control>>6)&3u;
    unsigned blend=render_reg16(engine,0x52), eva=blend&31u, evb=(blend>>8)&31u;
    unsigned bright=render_reg16(engine,0x54)&31u;
    /* Layer ranks are fixed for the line and all distinct (BG p*8+1+bg,
       OBJ prio*8, backdrop 40), so render_insert_layer()'s front/back pair is
       the two lowest ranks present: sort the BGs once, then per pixel take
       the first opaque BG and, when a second target is enabled, the next. */
    const uint16_t *lines[4]; unsigned srank[4], sid[4];
    for(unsigned i=0;i<n;i++) {
        unsigned k=i;
        while(k && srank[k-1]>rank[i]) { lines[k]=lines[k-1]; srank[k]=srank[k-1]; sid[k]=sid[k-1]; --k; }
        lines[k]=src[active[i]]; srank[k]=rank[i]; sid[k]=active[i];
#ifndef RENDER_BGC
        unsigned count=0; const uint16_t *l=src[active[i]];
        for(unsigned x=0;x<width_px;x++) count+=l[x]>>15;
        render_layer_pixels[engine][active[i]]+=count;
#endif
    }
    unsigned line3d=!engine && (cnt&8u); /* BG0 is the 3D layer */
    uint8_t bright_lut[32]; /* render_brightness() per channel, for this line */
    if(effect>=2u) { for(unsigned c=0;c<32u;c++) bright_lut[c]=(uint8_t)(render_brightness((uint16_t)c,effect-1u,bright)&31u); }
    if(render_ge2d_line_over && line3d) {
        /* Step 3, GE compose: the 2D result as an RGBA overlay the GE blends
           over its own 3D frame (alpha 0 where the 3D shows), and per pixel
           the colour below the 3D layer (shown where the 3D frame has no
           pixel). The 3D layer is taken as opaque with alpha 31. */
        /* Premultiplied: the GE adds the overlay colour to the 3D colour times
           (1 - alpha), so a DS blend f*eva/16 + 3D*evb/16 is colour f*eva/16
           with alpha 1-evb/16, and a fade of the 3D to white/black is colour
           white*evy/16 (or 0) with alpha evy/16. */
        uint32_t *ov=render_ge2d_line_over; uint16_t *un=render_ge2d_line_under;
        unsigned evy=bright>16u?16u:bright, wa=eva>16u?16u:eva, wb=evb>16u?16u:evb;
        unsigned a8=evy*255u/16u, blend_alpha=255u-wb*255u/16u;
        uint32_t bright_ov=effect==2u?((a8<<24)|(a8<<16)|(a8<<8)|a8):effect==3u?(a8<<24):0u;
        unsigned under_uniform=1;
        /* V61: the 3D layer (opaque everywhere here) at sorted index k3. A
           pixel with no opaque BG above it and no OBJ pixel takes the loop
           below's f_id==0 exit with the same values: first opaque layer
           after k3 (else the backdrop) underneath. */
        unsigned k3=n;
        for(unsigned i=0;i<n;i++) if(!sid[i]) { k3=i; break; }
        uint32_t ov3d=((control&1u) && effect>=2u)?bright_ov:0u;
        for(unsigned x=0;x<width_px;x++) {
            if(k3<n && !(obj && objline[x])) {
                unsigned above=0;
                for(unsigned i=0;i<k3;i++) above|=lines[i][x];
                if(!(above&0x8000u)) {
                    unsigned bc=backdrop;
                    for(unsigned j=k3+1;j<n;j++) { unsigned p2=lines[j][x]; if(p2&0x8000u) { bc=p2&0x7fffu; break; } }
                    ov[x]=ov3d; un[x]=(uint16_t)bc;
                    if(bc!=backdrop) under_uniform=0;
                    continue;
                }
            }
            unsigned f_color=backdrop, f_rank=40, f_id=5, f_semi=0;
            unsigned b_color=backdrop, b_rank=40, b_id=5;
            for(unsigned i=0;i<n;i++) {
                unsigned pixel=lines[i][x];
                if(pixel&0x8000u) {
                    f_color=pixel&0x7fffu; f_rank=srank[i]; f_id=sid[i];
                    b_color=backdrop; b_rank=40; b_id=5;
                    for(unsigned j=i+1;j<n;j++) {
                        unsigned p2=lines[j][x];
                        if(p2&0x8000u) { b_color=p2&0x7fffu; b_rank=srank[j]; b_id=sid[j]; break; }
                    }
                    break;
                }
            }
            if(obj && objline[x]) {
                unsigned r=objprio[x]*8u;
                if(r<f_rank) { b_color=f_color; b_rank=f_rank; b_id=f_id;
                    f_color=objline[x]&0x7fffu; f_rank=r; f_id=4; f_semi=objsemi[x]; }
                else if(r<b_rank) { b_color=objline[x]&0x7fffu; b_rank=r; b_id=4; }
            }
            unsigned first=control&(1u<<f_id);
            if(f_id==0u) { /* the 3D layer in front */
                ov[x]=(first && effect>=2u)?bright_ov:0u;
                un[x]=(uint16_t)b_color;
                if(b_color!=backdrop) under_uniform=0;
                continue;
            }
            unsigned target2=b_rank<255u && (control&(1u<<(8+b_id)));
            uint32_t color, alpha=255u, scale=16u;
            if(b_id==0u && target2 && (f_semi || (first && effect==1u))) { color=f_color; alpha=blend_alpha; scale=wa; }
            else if(target2 && (f_semi || (first && effect==1u)))
                color=render_alpha_mix((uint16_t)f_color,(uint16_t)b_color,eva,evb);
            else if(first && effect>=2u)
                color=bright_lut[f_color&31u]|(bright_lut[(f_color>>5)&31u]<<5)|(bright_lut[(f_color>>10)&31u]<<10);
            else color=f_color;
            unsigned r=color&31u, g=(color>>5)&31u, b=(color>>10)&31u;
            r=((r<<3)|(r>>2))*scale/16u; g=((g<<3)|(g>>2))*scale/16u; b=((b<<3)|(b>>2))*scale/16u;
            ov[x]=(alpha<<24)|(b<<16)|(g<<8)|r;
            un[x]=backdrop;
        }
        if(!under_uniform) render_ge2d_under_uniform=0;
        return;
    }
    unsigned need_back=(control&0x3F00u)!=0;
    if(!need_back) {
        /* No second target: no blending of any kind (3D alpha, semi-transparent
           OBJ and effect 1 all need one); only OBJ priority and brightness. */
        unsigned first_mask=effect>=2u?(control&0x3Fu):0u;
        for(unsigned x=0;x<width_px;x++) {
            unsigned f_color=backdrop, f_rank=40, f_id=5;
            for(unsigned i=0;i<n;i++) {
                unsigned pixel=lines[i][x];
                if(pixel&0x8000u) { f_color=pixel&0x7fffu; f_rank=srank[i]; f_id=sid[i]; break; }
            }
            if(obj && objline[x] && objprio[x]*8u<f_rank) { f_color=objline[x]&0x7fffu; f_id=4; }
            if(first_mask&(1u<<f_id))
                f_color=bright_lut[f_color&31u]|(bright_lut[(f_color>>5)&31u]<<5)|(bright_lut[(f_color>>10)&31u]<<10);
            out[x]=(uint16_t)f_color;
        }
        return;
    }
    /* Plain-3D pixels: the 3D layer opaque with alpha 31, no BG above it
       opaque and no OBJ in front: render_composite() gives the 3D colour
       (weights 32,0 with a second target; unchanged without one) unless
       brightness applies to BG0 as first target. */
    unsigned k3=n;
    if(line3d && !((control&1u) && effect>=2u)) for(unsigned i=0;i<n;i++) if(!sid[i]) { k3=i; break; }
    for(unsigned x=0;x<width_px;x++) {
        if(k3<n) {
            unsigned d=lines[k3][x];
            if((d&0x8000u) && a3p[x]==31u && !(obj && objline[x] && objprio[x]*8u<srank[k3])) {
                unsigned above=0;
                for(unsigned i=0;i<k3;i++) above|=lines[i][x];
                if(!(above&0x8000u)) { out[x]=(uint16_t)(d&0x7fffu); continue; }
            }
        }
        unsigned f_color=backdrop, f_rank=40, f_id=5, f_semi=0;
        unsigned b_color=0, b_rank=255, b_id=5;
        for(unsigned i=0;i<n;i++) {
            unsigned pixel=lines[i][x];
            if(pixel&0x8000u) {
                f_color=pixel&0x7fffu; f_rank=srank[i]; f_id=sid[i];
                b_color=backdrop; b_rank=40; b_id=5;
                if(need_back) for(unsigned j=i+1;j<n;j++) {
                    unsigned p2=lines[j][x];
                    if(p2&0x8000u) { b_color=p2&0x7fffu; b_rank=srank[j]; b_id=sid[j]; break; }
                }
                break;
            }
        }
        if(obj && objline[x]) {
            unsigned r=objprio[x]*8u;
            if(r<f_rank) { b_color=f_color; b_rank=f_rank; b_id=f_id;
                f_color=objline[x]&0x7fffu; f_rank=r; f_id=4; f_semi=objsemi[x]; }
            else if(r<b_rank) { b_color=objline[x]&0x7fffu; b_rank=r; b_id=4; }
        }
        unsigned f_3d=line3d && f_id==0u, f_alpha=f_3d?a3p[x]:31u;
        /* render_composite() with the line's registers. */
        unsigned target2=b_rank<255u && (control&(1u<<(8+b_id)));
        uint16_t color;
        unsigned first=control&(1u<<f_id);
        if(target2 && f_3d && f_alpha==31u) color=(uint16_t)f_color; /* weights 32,0: the 3D colour */
        else if(target2 && f_3d)
            color=gx3d_mix32((uint16_t)f_color,(uint16_t)b_color,f_alpha+1u,31u-f_alpha);
        else if(target2 && (f_semi || (first && effect==1u)))
            color=render_alpha_mix((uint16_t)f_color,(uint16_t)b_color,eva,evb);
        else if(first && effect>=2u)
            color=(uint16_t)(bright_lut[f_color&31u]|(bright_lut[(f_color>>5)&31u]<<5)|(bright_lut[(f_color>>10)&31u]<<10));
        else color=(uint16_t)f_color;
        out[x]=color;
    }
}

/* Host check (M5_RENDER_CHECK=1): recompose each line with the per-pixel
   reference and stop at the first difference. Diagnostic counters are
   counted twice while checking. */
static void render_line_check(unsigned engine,uint32_t cnt,unsigned y,unsigned width_px,const uint16_t *line) {
#ifdef PROBE_HOST_TEST
    static int enabled=-1;
    if(enabled<0) enabled=getenv("M5_RENDER_CHECK")!=NULL;
    if(!enabled) return;
    static unsigned long checked;
    unsigned ignored=0;
    for(unsigned x=0;x<width_px;x++) {
        uint16_t ref=render_composite_pixel(engine,cnt,x,y,&ignored);
        if(ref!=line[x]) {
            fprintf(stderr,"RENDER_CHECK MISMATCH engine=%u y=%u x=%u line=%04X ref=%04X cnt=%08X frame=%u\n",
                    engine,y,x,line[x],ref,cnt,display_frames);
            exit(9);
        }
    }
    if(!(++checked%100000u)) fprintf(stderr,"RENDER_CHECK lines=%lu\n",checked);
#else
    (void)engine; (void)cnt; (void)y; (void)width_px; (void)line;
#endif
}

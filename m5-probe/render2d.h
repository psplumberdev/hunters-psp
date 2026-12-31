/* Bounded software scanout for the first ROM-authored 2D screen.
   Supports text backgrounds and LCDC direct display. Unimplemented layers
   are reported; they must never be mistaken for a complete game frame. */
static uint16_t rendered_screen[2][256*192];
/* POWCNT1 bit 15 when rendered_screen was composed (1 = engine A on top).
   Games toggle it in the VBlank handler, so read it with the pixels. */
static uint16_t rendered_power=0x8000u;
static unsigned render_unsupported[2], render_nonuniform[2];
static unsigned render_obj_pixels[2];
static unsigned render_source_nonzero[2], render_layer_pixels[2][4];
static unsigned render_bg_entry_sample[2][4], render_bg_index_sample[2][4];
static uint32_t render_hash[2];
static unsigned render_epoch=1, render_obj_epoch_seen[2], render_obj_line_y[2];
static unsigned render_obj_line_n[2], render_obj_line_bad[2];
static uint8_t render_obj_line[2][128];
static uint16_t render_reg16(unsigned engine,unsigned offset) {
    return display_regs[engine][offset]|((uint16_t)display_regs[engine][offset+1]<<8);
}
static uint32_t render_reg32(unsigned engine,unsigned offset) {
    return render_reg16(engine,offset)|((uint32_t)render_reg16(engine,offset+2)<<16);
}
static uint16_t render_palette(unsigned engine,unsigned index) {
    const uint8_t *p=(const uint8_t*)palette_ram+engine*0x400u+(index&255u)*2u;
    return (uint16_t)((p[0]|(p[1]<<8))&0x7FFFu);
}
static uint16_t render_obj_palette(unsigned engine,unsigned index) {
    const uint8_t *p=(const uint8_t*)palette_ram+engine*0x400u+(0x100u+(index&255u))*2u;
    return (uint16_t)((p[0]|(p[1]<<8))&0x7FFFu);
}
static uint16_t render_oam16(unsigned engine,unsigned index) {
    const uint8_t *p=(const uint8_t*)oam_ram+engine*0x400u+index*2u;
    return (uint16_t)(p[0]|(p[1]<<8));
}
/* OBJ sprites: normal and affine (incl. double-size), 4/8bpp tiles and
   16-bit bitmap OBJ. Window OBJ only shape windows and draw nothing; mosaic is
   drawn unmosaiced. Reserved shapes remain explicit renderer boundaries. */
static uint16_t render_obj_pixel(unsigned engine,uint32_t cnt,unsigned x,unsigned y,
                                unsigned *priority,unsigned *unsupported,unsigned *semi) {
    unsigned best=4;
    uint16_t result=0;
    uint32_t base=engine?0x06600000u:0x06400000u;
    /* Per-line candidate list: objects whose box (or its y wrap) covers
       line y, in OAM order.  Built once per line per composition pass;
       no guest code runs within a pass, so OAM cannot change under it. */
    if(render_obj_epoch_seen[engine]!=render_epoch || render_obj_line_y[engine]!=y) {
        static const unsigned sq[4]={8,16,32,64}, hz[4]={8,8,16,32}, vt[4]={16,32,32,64};
        unsigned n=0, bad=0;
        for(unsigned object=0;object<128;object++) {
            unsigned attr0=render_oam16(engine,object*4u), attr1=render_oam16(engine,object*4u+1u);
            unsigned affine_mode=(attr0>>8)&3u, shape=(attr0>>14)&3u, size=attr1>>14;
            if(affine_mode==2u) continue;
            if(shape==3u) { bad=1; continue; }
            unsigned h=shape==0u?sq[size]:shape==1u?hz[size]:vt[size];
            if(affine_mode==3u) h*=2u;
            int sy=(int)(attr0&0xFFu); if(sy>=192) sy-=256;
            int by=(int)y-sy, by2=(int)y-(sy+256);
            if((by>=0 && by<(int)h) || (by2>=0 && by2<(int)h)) render_obj_line[engine][n++]=(uint8_t)object;
        }
        render_obj_line_n[engine]=n; render_obj_line_bad[engine]=bad;
        render_obj_line_y[engine]=y; render_obj_epoch_seen[engine]=render_epoch;
    }
    if(render_obj_line_bad[engine]) *unsupported=1;
    for(unsigned k=0;k<render_obj_line_n[engine];k++) {
        unsigned object=render_obj_line[engine][k];
        unsigned attr0=render_oam16(engine,object*4u);
        unsigned attr1=render_oam16(engine,object*4u+1u);
        unsigned attr2=render_oam16(engine,object*4u+2u);
        unsigned affine_mode=(attr0>>8)&3u;
        if(affine_mode==2u) continue;                 /* disabled */
        unsigned shape=(attr0>>14)&3u, size=attr1>>14;
        static const unsigned square[4]={8,16,32,64};
        static const unsigned horizontal[4][2]={{16,8},{32,8},{32,16},{64,32}};
        static const unsigned vertical[4][2]={{8,16},{8,32},{16,32},{32,64}};
        unsigned width,height;
        if(shape==0u) width=height=square[size];
        else if(shape==1u) { width=horizontal[size][0]; height=horizontal[size][1]; }
        else if(shape==2u) { width=vertical[size][0]; height=vertical[size][1]; }
        else { *unsupported=1; continue; }
        unsigned affine=affine_mode&1u, box_w=width, box_h=height;
        if(affine_mode==3u) { box_w*=2u; box_h*=2u; }
        int sx=(int)(attr1&0x1FFu), sy=(int)(attr0&0xFFu);
        if(sx>=256) sx-=512;
        if(sy>=192) sy-=256;
        int bx=(int)x-sx, by=(int)y-sy;
        if(bx<0 || by<0 || bx>=(int)box_w || by>=(int)box_h) {
            /* Vertical wrap: an OBJ near y=255 continues at the top. */
            by=(int)y-(sy+256);
            if(bx<0 || by<0 || bx>=(int)box_w || by>=(int)box_h) continue;
        }
        unsigned object_mode=(attr0>>10)&3u;
        if(object_mode==2u) continue;                 /* window OBJ: no pixels */
        int px,py;
        if(affine) {
            unsigned group=(attr1>>9)&31u;
            int pa=(int16_t)render_oam16(engine,group*16u+3u);
            int pb=(int16_t)render_oam16(engine,group*16u+7u);
            int pc=(int16_t)render_oam16(engine,group*16u+11u);
            int pd=(int16_t)render_oam16(engine,group*16u+15u);
            int dx=bx-(int)box_w/2, dy=by-(int)box_h/2;
            px=((pa*dx+pb*dy)>>8)+(int)width/2;
            py=((pc*dx+pd*dy)>>8)+(int)height/2;
            if(px<0 || py<0 || px>=(int)width || py>=(int)height) continue;
        } else {
            px=bx; py=by;
            if((attr1>>12)&1u) px=(int)width-1-px;
            if((attr1>>13)&1u) py=(int)height-1-py;
        }
        unsigned tile=(attr2&0x3FFu), color;
        if(object_mode==3u) {                         /* 16-bit bitmap OBJ */
            uint32_t address;
            if(cnt&(1u<<6)) address=tile*(128u<<((cnt>>22)&1u))+((unsigned)py*width+(unsigned)px)*2u;
            else {
                unsigned wide=(cnt>>5)&1u, mask=wide?31u:15u, stride=wide?256u:128u;
                address=((tile&mask)*8u+((tile/(mask+1u))*8u+(unsigned)py)*stride+(unsigned)px)*2u;
            }
            unsigned value=vram_read(base+address,2);
            if(!(value&0x8000u) || !(attr2>>12)) continue;
            color=value&0x7FFFu;
        } else {
            unsigned is8=(attr0>>13)&1u;
            unsigned tiles_x=width/8u, tile_row=(unsigned)py/8u, tile_col=(unsigned)px/8u;
            unsigned tile_bytes=is8?64u:32u;
            unsigned offset;
            if(cnt&(1u<<4)) {
                unsigned boundary=32u<<((cnt>>20)&3u);
                offset=tile*boundary+(tile_row*tiles_x+tile_col)*tile_bytes;
            } else {
                if(is8) tile&=~1u;
                offset=tile*32u+tile_row*1024u+tile_col*tile_bytes;
            }
            unsigned tx=(unsigned)px&7u, ty=(unsigned)py&7u;
            uint32_t address=base+offset;
            unsigned index;
            if(is8) index=vram_read(address+ty*8u+tx,1);
            else {
                unsigned packed=vram_read(address+ty*4u+tx/2u,1);
                index=(packed>>((tx&1u)*4u))&15u;
                if(index) index+=(attr2>>12)*16u;
            }
            if(!index) continue;
            color=render_obj_palette(engine,index);
        }
        unsigned object_priority=(attr2>>10)&3u;
        if(object_priority>=best) continue; /* lower OAM index wins ties */
        best=object_priority;
        *semi=object_mode==1u;
        result=0x8000u|color;
        ++render_obj_pixels[engine];
    }
    if(result) *priority=best;
    return result;
}
static uint16_t render_text_pixel(unsigned engine,unsigned bg,unsigned x,unsigned y) {
    uint32_t cnt=render_reg32(engine,0), control=render_reg16(engine,8+bg*2);
    unsigned size=control>>14, width=(size&1u)?512:256, height=(size&2u)?512:256;
    x=(x+render_reg16(engine,0x10+bg*4))&(width-1);
    y=(y+render_reg16(engine,0x12+bg*4))&(height-1);
    uint32_t base=engine?0x06200000u:0x06000000u;
    unsigned screen_base=((control>>8)&31u)*0x800u;
    unsigned char_base=((control>>2)&15u)*0x4000u;
    if(!engine) { screen_base+=((cnt>>27)&7u)*0x10000u; char_base+=((cnt>>24)&7u)*0x10000u; }
    unsigned block=(y>>8)*(width>>8)+(x>>8);
    unsigned entry=vram_read(base+screen_base+block*0x800u+(((y&255u)>>3)*32u+((x&255u)>>3))*2u,2);
    if(x==0 && y==0) render_bg_entry_sample[engine][bg]=entry;
    unsigned tx=x&7u, ty=y&7u;
    if(entry&0x400u) tx^=7u;
    if(entry&0x800u) ty^=7u;
    unsigned index;
    if(control&0x80u) index=vram_read(base+char_base+(entry&1023u)*64u+ty*8u+tx,1);
    else {
        index=vram_read(base+char_base+(entry&1023u)*32u+ty*4u+tx/2u,1);
        index=(index>>((tx&1u)*4))&15u;
        if(index) index+=((entry>>12)&15u)*16u;
    }
    if(x==0 && y==0) render_bg_index_sample[engine][bg]=index;
    return index?(uint16_t)(0x8000u|render_palette(engine,index)):0;
}
/* 0 absent, 1 text, 2 affine tiles, 3 extended tiles/bitmap. */
static unsigned render_bg_kind(unsigned mode,unsigned bg) {
    if(mode>5) return 0;
    if(bg<2) return 1;
    if(bg==2) return mode==0 || mode==1 || mode==3 ? 1 : mode==5 ? 3 : 2;
    return mode==0 ? 1 : mode<3 ? 2 : 3;
}
static uint16_t render_affine_pixel(unsigned engine,unsigned bg,unsigned kind,unsigned x,unsigned y) {
    unsigned control=render_reg16(engine,8+bg*2), affine=0x20u+(bg-2u)*16u;
    int32_t refx=(int32_t)(render_reg32(engine,affine+8)<<4)>>4;
    int32_t refy=(int32_t)(render_reg32(engine,affine+12)<<4)>>4;
    int32_t fx=refx+(int16_t)render_reg16(engine,affine)*(int)x+
        (int16_t)render_reg16(engine,affine+2)*(int)y;
    int32_t fy=refy+(int16_t)render_reg16(engine,affine+4)*(int)x+
        (int16_t)render_reg16(engine,affine+6)*(int)y;
    unsigned size=control>>14, bitmap=kind==3 && (control&0x80u);
    unsigned width=bitmap ? (size==0?128:size==1?256:512) : 128u<<size;
    unsigned height=bitmap ? (size==0?128:size==3?512:256) : width;
    int px=fx>>8, py=fy>>8;
    if(!(control&0x2000u) && (px<0 || py<0 || px>=(int)width || py>=(int)height)) return 0;
    unsigned tx=(unsigned)px&(width-1), ty=(unsigned)py&(height-1);
    uint32_t base=engine?0x06200000u:0x06000000u;
    if(bitmap) {
        unsigned address=base+((control>>8)&31u)*0x4000u;
        if(control&4u) return vram_read(address+2u*(ty*width+tx),2);
        unsigned index=vram_read(address+ty*width+tx,1);
        return index?0x8000u|render_palette(engine,index):0;
    }
    unsigned char_base=((control>>2)&15u)*0x4000u, screen_base=((control>>8)&31u)*0x800u;
    if(!engine) {
        unsigned cnt=render_reg32(engine,0);
        char_base+=((cnt>>24)&7u)*0x10000u; screen_base+=((cnt>>27)&7u)*0x10000u;
    }
    unsigned map_index=(ty/8u)*(width/8u)+tx/8u, tile;
    if(kind==2) tile=vram_read(base+screen_base+map_index,1);
    else tile=vram_read(base+screen_base+map_index*2u,2);
    tx&=7; ty&=7;
    if(tile&0x400u) tx^=7;
    if(tile&0x800u) ty^=7;
    unsigned index=vram_read(base+char_base+(tile&1023u)*64u+ty*8u+tx,1);
    return index?0x8000u|render_palette(engine,index):0;
}
static uint16_t render_brightness(uint16_t color,unsigned mode,unsigned factor) {
    if(factor>16) factor=16;
    unsigned result=0;
    for(unsigned shift=0;shift<15;shift+=5) {
        unsigned c=(color>>shift)&31u;
        if(mode==1) c+=((31u-c)*factor)/16u;
        if(mode==2) c-=c*factor/16u;
        result|=c<<shift;
    }
    return result;
}
typedef struct {
    uint16_t color;
    unsigned rank, id, alpha, is3d, semi;
} RenderLayer;

static void render_insert_layer(RenderLayer *front,RenderLayer *back,RenderLayer layer) {
    if(layer.rank<front->rank) { *back=*front; *front=layer; }
    else if(layer.rank<back->rank) *back=layer;
}

static uint16_t render_alpha_mix(uint16_t a,uint16_t b,unsigned eva,unsigned evb) {
    if(eva>16u) eva=16u;
    if(evb>16u) evb=16u;
    unsigned out=0;
    for(unsigned shift=0;shift<15;shift+=5) {
        unsigned c=((((a>>shift)&31u)*eva+((b>>shift)&31u)*evb)>>4);
        out|=(c>31u?31u:c)<<shift;
    }
    return (uint16_t)out;
}

static uint16_t render_composite(unsigned engine,RenderLayer front,RenderLayer back) {
    unsigned control=render_reg16(engine,0x50), effect=(control>>6)&3u;
    unsigned target2=back.rank<255u && (control&(1u<<(8+back.id)));
    /* Only the next visible layer is eligible, never a deeper selected layer.
       3D and semi-transparent OBJ have implicit first-target selection. */
    if(target2 && front.is3d)
        return gx3d_mix_colors(front.color,back.color,front.alpha+1u,31u-front.alpha,32);
    unsigned first=control&(1u<<front.id);
    if(target2 && (front.semi || (first && effect==1u))) {
        unsigned alpha=render_reg16(engine,0x52);
        return render_alpha_mix(front.color,back.color,alpha&31u,(alpha>>8)&31u);
    }
    if(first && effect>=2u) return render_brightness(front.color,effect-1u,render_reg16(engine,0x54)&31u);
    return front.color;
}

/* Shared pre-master-brightness engine output: display capture must not read
   rendered_screen, which can be stale, brightness-adjusted or LCDC scanout. */
static uint16_t render_composite_pixel(unsigned engine,uint32_t cnt,unsigned x,unsigned y,unsigned *unsupported) {
    unsigned layers=(cnt>>8)&15u, bg_mode=cnt&7u;
    RenderLayer front={render_palette(engine,0),40,5,31,0,0}, back={0,255,5,31,0,0};
    if(video_power&(engine?0x200u:2u)) {
        for(unsigned bg=0;bg<4;bg++) if(layers&(1u<<bg)) {
            unsigned p=render_reg16(engine,8+bg*2)&3u;
            unsigned is3d=!engine && !bg && (cnt&8u), alpha=31u;
            uint16_t pixel;
            if(is3d) {
                unsigned sx=(x+render_reg16(engine,0x10))&511u;
                pixel=gx3d_pixel(sx,y);
                if(pixel && sx<256u) alpha=gx3d_displayed_alpha[y*256u+sx];
            } else {
                unsigned kind=render_bg_kind(bg_mode,bg);
                if(!kind) continue;
                pixel=kind==1?render_text_pixel(engine,bg,x,y):render_affine_pixel(engine,bg,kind,x,y);
            }
            if(pixel&0x8000u) {
                ++render_layer_pixels[engine][bg];
                RenderLayer layer={pixel&0x7fffu,p*8u+1u+bg,bg,alpha,is3d,0};
                render_insert_layer(&front,&back,layer);
            }
        }
        if(cnt&(1u<<12)) {
            unsigned p=4, obj_unsupported=0, semi=0;
            uint16_t object=render_obj_pixel(engine,cnt,x,y,&p,&obj_unsupported,&semi);
            if(obj_unsupported) *unsupported|=1;
            if(object) {
                RenderLayer layer={object&0x7fffu,p*8u,4,31,0,semi};
                render_insert_layer(&front,&back,layer);
            }
        }
    }
    return render_composite(engine,front,back);
}

static void render_composite_line(unsigned engine,uint32_t cnt,unsigned y,unsigned width_px,uint16_t *out,unsigned *unsupported);
static void render_line_check(unsigned engine,uint32_t cnt,unsigned y,unsigned width_px,const uint16_t *line);
/* PSP single-screen view: -1 composes both screens; 0 only the upper
   screen, 1 only the touch screen. The picture is all composition makes
   (display capture has its own path), so skipping the unseen screen does
   not change the game. */
static int render_view_only=-1;
/* V48 PSP full-screen present: bit 15 of rendered_screen = 1 where the
   composed pixel is not plain 3D (2D, blended, faded or no 3D), 0 where it
   is exactly the 3D pixel, which the GE then shows from its larger 3D frame.
   Off (0) everywhere else: bit 15 stays clear. */
static int render_bgc_on; /* set while render_snapshot composes (render_line.h cache) */
/* Step 3 GE compose (see render_composite_line): this snapshot's upper-screen
   overlay (RGBA8888, GE byte order) and the colour below the 3D layer. */
#ifndef M5_GE3D
static int render_ge2d_on;
#endif
static uint32_t *render_ge2d_line_over; static uint16_t *render_ge2d_line_under;
static uint16_t render_ge2d_opaque[256];
static unsigned render_ge2d_under_uniform, render_ge2d_frame;
static uint32_t __attribute__((aligned(64))) render_ge2d_over[256*192];
static uint16_t __attribute__((aligned(64))) render_ge2d_under[256*192];
static int render_mark_3d, render_marked[2]; /* marked: this snapshot's pixels carry the bit */
/* The step-3 GE overlay (render_ge2d_over/under) depends only on engine A's
   registers, VRAM contents and mapping, palette RAM, OAM and power: none of
   the 3D pixels. In a room walk it is the same as the last frame's ~95% of
   the time; when none of those inputs changed, the last overlay is kept.
   Returns 1 when the inputs equal the last call's (and records them). */
typedef struct { uint8_t regs[0x70]; uint8_t vctl[9]; uint32_t vgen, pgen, ogen, power; } RenderGe2dKey;
static RenderGe2dKey render_ge2d_key;
static unsigned render_ge2d_frame_kept_ok, render_ge2d_prev_ok; /* the buffers hold the last frame's GE overlay */
static unsigned render_ge2d_key_valid, render_ge2d_kept, render_ge2d_built, render_ge2d_kept_unsupported;
static int render_ge2d_key_same(void) {
    RenderGe2dKey k;
    memcpy(k.regs,display_regs[0],sizeof k.regs);
    for(unsigned b=0;b<9;b++) k.vctl[b]=vram_control[b];
    k.vgen=render_vram_cgen; k.pgen=graphics_palette_writes; k.power=video_power;
    { /* OAM by content: the game rewrites it every frame, mostly unchanged */
      uint32_t h=2166136261u; for(unsigned i=0;i<0x100u;i++) h=(h^oam_ram[i])*16777619u; k.ogen=h; }
    int same=render_ge2d_key_valid && !memcmp(&k,&render_ge2d_key,sizeof k);
#ifdef PROBE_HOST_TEST
    { static unsigned long why[6], n; if(render_ge2d_key_valid && !same) {
        if(memcmp(k.regs,render_ge2d_key.regs,sizeof k.regs)) { ++why[0]; static int sh; if(sh<6) { ++sh; for(unsigned i=0;i<0x70;i++) if(k.regs[i]!=render_ge2d_key.regs[i]) fprintf(stderr,"GE2D_KEY reg %02X %02X->%02X\n",i,render_ge2d_key.regs[i],k.regs[i]); } }
        if(memcmp(k.vctl,render_ge2d_key.vctl,9)) ++why[1];
        if(k.vgen!=render_ge2d_key.vgen) ++why[2];
        if(k.pgen!=render_ge2d_key.pgen) ++why[3];
        if(k.ogen!=render_ge2d_key.ogen) ++why[4];
        if(k.power!=render_ge2d_key.power) ++why[5];
        if(!(++n%100u)) fprintf(stderr,"GE2D_KEY changed=%lu regs=%lu vctl=%lu vram=%lu pal=%lu oam=%lu power=%lu\n",n,why[0],why[1],why[2],why[3],why[4],why[5]); } }
#endif
    render_ge2d_key=k; render_ge2d_key_valid=1;
    return same;
}
#if defined(M5_GE3D) && !defined(PROBE_HOST_TEST)
static void psp_present_idle(void); /* present_psp.h */
#endif
static void render_snapshot(void) {
#if defined(M5_GE3D) && !defined(PROBE_HOST_TEST)
    psp_present_idle();
#endif
    unsigned saved_cpu=CurCPU; CurCPU=0;
    rendered_power=video_power;
    ++render_epoch;
    render_bgc_on=1;
    /* POWCNT1 bit 15: 1 = engine A on the upper screen. */
    int skip=render_view_only<0?-1:(int)(((rendered_power&0x8000u)?0u:1u)^(unsigned)render_view_only^1u);
    for(unsigned engine=0;engine<2;engine++) {
        if((int)engine==skip) { render_nonuniform[engine]=0; continue; }
        render_marked[engine]=0;
        uint32_t cnt=render_reg32(engine,0);
        unsigned mode=(cnt>>16)&(engine?1u:3u), bg_mode=cnt&7u;
        unsigned layers=(cnt>>8)&15u, unsupported=0;
        render_obj_pixels[engine]=0;
        render_source_nonzero[engine]=0;
        memset(render_layer_pixels[engine],0,sizeof(render_layer_pixels[engine]));
        memset(render_bg_entry_sample[engine],0,sizeof(render_bg_entry_sample[engine]));
        memset(render_bg_index_sample[engine],0,sizeof(render_bg_index_sample[engine]));
        if(mode==1 && !(cnt&0x80u)) {
            if(cnt&(7u<<13)) unsupported|=2; /* windows */
            if(cnt&(1u<<30)) unsupported|=4; /* extended palettes */
            if(!engine && (layers&1) && (cnt&8) && !gx3d_has_frame()) unsupported|=8; /* 3D */
            for(unsigned bg=0;bg<4;bg++) if(layers&(1u<<bg)) {
                if(!render_bg_kind(bg_mode,bg)) unsupported|=16;
                if((engine || bg || !(cnt&8u)) && (render_reg16(engine,8+bg*2)&0x40u)) unsupported|=32; /* mosaic */
            }
        }
        if(mode==3) unsupported|=128; /* main-memory FIFO */
        render_unsupported[engine]=unsupported;
        render_nonuniform[engine]=0; render_hash[engine]=2166136261u;
        unsigned bright=render_reg16(engine,0x6C);
        uint16_t line[256];
#if M5_LEAN_BANKS_BUILT
        /* Fast builds: the usual case (display on, engine on, BG/OBJ mode)
           without the per-pixel calls and diagnostic hash: the same pixels,
           brightness through a per-channel table (render_brightness treats
           the channels alike), and render_nonuniform as a 0/1 flag (all the
           runtime needs; the hash is log-only). */
        if(!engine) { render_ge2d_frame=0; render_ge2d_prev_ok=render_ge2d_frame_kept_ok; render_ge2d_frame_kept_ok=0; }
#ifdef PROBE_HOST_TEST
        { static int dbg=-1; if(dbg<0) dbg=getenv("M5_GE2D_CHECK")!=0;
          if(dbg && !engine && !(display_frames%100u)) fprintf(stderr,"GE2D_DBG frame=%u power=%X cnt=%08X mode=%u layers=%X bg0h=%X\n",display_frames,video_power,cnt,mode,layers,render_reg16(0,0x10)); }
#endif
        if((video_power&1u) && !(cnt&0x80u) && mode==1) {
            unsigned bm=bright>>14, nonuni=0;
            /* Step 3: the GE composes the upper screen (fast mode, full-screen
               GE present, 3D on BG0 unscrolled, no master fade, no capture). */
            if(!engine && render_ge2d_on && m5_fast && render_mark_3d && (layers&1u) && (cnt&8u) && !(render_reg16(0,0x10)&511u) &&
               !((bm==1u || bm==2u) && (bright&31u)) && !dispcap_active
#ifdef M5_GE3D
               && ge3d_shown_valid
#endif
               ) {
                if(!(render_ge2d_opaque[0]&0x8000u)) for(unsigned x=0;x<256u;x++) render_ge2d_opaque[x]=0x8000u;
                if(render_ge2d_prev_ok && render_ge2d_key_same()) {
                    ++render_ge2d_kept; unsupported=render_ge2d_kept_unsupported;
                } else {
                render_ge2d_key_same(); /* record the inputs this overlay is built from */
                render_ge2d_under_uniform=1;
                for(unsigned y=0;y<192;y++) {
                    render_ge2d_line_over=&render_ge2d_over[y*256u]; render_ge2d_line_under=&render_ge2d_under[y*256u];
                    render_composite_line(engine,cnt,y,256,line,&unsupported);
                }
                render_ge2d_line_over=NULL; render_ge2d_line_under=NULL;
                ++render_ge2d_built; render_ge2d_kept_unsupported=unsupported;
                }
                render_ge2d_frame_kept_ok=1;
                render_ge2d_frame=1;
                render_nonuniform[engine]=1;
                render_unsupported[engine]=unsupported;
                render_marked[engine]=1;
                continue;
            }
            uint8_t lut[32];
            for(unsigned c=0;c<32u;c++) lut[c]=(uint8_t)(render_brightness((uint16_t)c,bm,bright&31u)&31u);
            uint16_t first=0;
            for(unsigned y=0;y<192;y++) {
                uint16_t *dst=&rendered_screen[engine][y*256u];
                render_composite_line(engine,cnt,y,256,line,&unsupported);
                render_line_check(engine,cnt,y,256,line); /* host, M5_RENDER_CHECK=1 */
#ifdef PROBE_HOST_TEST
                /* M5_GE2D_CHECK=1: compose the line the step-3 GE way too, blend
                   it over the 3D frame as the GE would and count differences
                   from the exact line (more than 1 step per channel). */
                { static int chk=-1; static unsigned long px,bad,bad3d,lines; if(chk<0) chk=getenv("M5_GE2D_CHECK")!=0;
                  if(chk && !engine && (layers&1u) && (cnt&8u) && !(render_reg16(0,0x10)&511u)) {
                    static uint32_t o[256]; static uint16_t u[256];
                    if(!(render_ge2d_opaque[0]&0x8000u)) for(unsigned x=0;x<256u;x++) render_ge2d_opaque[x]=0x8000u;
                    render_ge2d_line_over=o; render_ge2d_line_under=u;
                    uint16_t tmp[256]; unsigned un2=0;
                    render_composite_line(engine,cnt,y,256,tmp,&un2);
                    render_ge2d_line_over=NULL; render_ge2d_line_under=NULL;
                    { /* how often the 2D overlay is unchanged from the last frame */
                      static uint32_t h, prev, same, frames; static unsigned lastf=~0u;
                      static int ksame; static unsigned bad_keep;
                      if(y==0) { h=2166136261u; ksame=render_ge2d_key_same(); }
                      for(unsigned x=0;x<256u;x++) { h=(h^o[x])*16777619u; h=(h^u[x])*16777619u; }
                      if(y==191) { ++frames; if(h==prev) ++same; if(ksame && h!=prev) ++bad_keep; if(ksame) ++render_ge2d_kept; prev=h; if(!(frames%100u)) fprintf(stderr,"GE2D_SAME frames=%u same=%u key_kept=%u WRONG_KEPT=%u (frame %u)\n",frames,same,render_ge2d_kept,bad_keep,display_frames); (void)lastf; } }
                    for(unsigned x=0;x<256u;x++) {
                        uint16_t d3=gx3d_displayed[y*256u+x]; uint32_t base=(d3&0x8000u)?d3:u[x];
                        unsigned A=o[x]>>24, res=0;
                        for(unsigned c=0;c<3;c++) {
                            unsigned s8=(o[x]>>(c*8))&255u, b5=(base>>(c*5))&31u, b8=(b5<<3)|(b5>>2);
                            unsigned r8=s8+(b8*(255u-A)+127u)/255u; if(r8>255u) r8=255u; res|=(r8>>3)<<(c*5);
                        }
                        unsigned ex=line[x]&0x7FFFu, diff=0;
                        for(unsigned c=0;c<3;c++) { int a=(int)((res>>(c*5))&31u), b=(int)((ex>>(c*5))&31u); if(a-b>1 || b-a>1) diff=1; }
                        ++px; if(diff) { ++bad; if((d3&0x8000u) && gx3d_displayed_alpha[y*256u+x]<31u) ++bad3d;
                          static unsigned shown; if(shown<8) { ++shown; fprintf(stderr,"GE2D_DIFF frame=%u y=%u x=%u exact=%04X ge=%04X over=%08X under=%04X d3=%04X a3=%u\n",display_frames,y,x,ex,res,o[x],u[x],d3,gx3d_displayed_alpha[y*256u+x]); } }
                    }
                    if(y==191u && !(++lines%50u)) fprintf(stderr,"GE2D_CHECK frames=%lu px=%lu bad=%lu bad_translucent3d=%lu\n",lines,px,bad,bad3d);
                  } }
#endif
                int faded=(bm==1u || bm==2u) && (bright&31u);
                if(faded) for(unsigned x=0;x<256;x++) {
                    unsigned c=line[x];
                    dst[x]=(uint16_t)(lut[c&31u]|(lut[(c>>5)&31u]<<5)|(lut[(c>>10)&31u]<<10));
                } else for(unsigned x=0;x<256;x++) dst[x]=(uint16_t)(line[x]&0x7FFFu);
                if(!y) first=dst[0];
                if(!nonuni) for(unsigned x=0;x<256;x++) if(dst[x]!=first) { nonuni=1; break; }
                if(render_mark_3d) {
                    if(!faded && !engine && (layers&1u) && (cnt&8u) && !(render_reg16(0,0x10)&511u)) {
                        const uint16_t *d3=&gx3d_displayed[y*256u];
                        const uint8_t *a3=&gx3d_displayed_alpha[y*256u];
                        for(unsigned x=0;x<256;x++)
                            if(!(d3[x]&0x8000u) || a3[x]<31u || ((d3[x]^dst[x])&0x7FFFu)) dst[x]|=0x8000u;
                    } else for(unsigned x=0;x<256;x++) dst[x]|=0x8000u;
                }
            }
            render_nonuniform[engine]=nonuni;
            render_unsupported[engine]=unsupported;
            render_marked[engine]=render_mark_3d;
            continue;
        }
#endif
        for(unsigned y=0;y<192;y++) for(unsigned x=0;x<256;x++) {
            uint16_t color=0x7FFF;
            if(!x && (video_power&1u) && !(cnt&0x80u) && mode==1) {
                render_composite_line(engine,cnt,y,256,line,&unsupported);
                render_line_check(engine,cnt,y,256,line);
            }
            if(!(video_power&1u)) color=0;
            else if(!(cnt&0x80u) && mode==2) {
                unsigned bank=(cnt>>18)&3u;
                color=(vram_control[bank]&0x87u)==0x80u ?
                    vram_read(0x06800000u+bank*0x20000u+(y*256+x)*2u,2)&0x7FFFu:0;
            } else if(!(cnt&0x80u) && mode==1) {
                color=line[x];
            }
            /* Master brightness is applied after composition, including OBJ. */
            if(mode && !(cnt&0x80u)) color=render_brightness(color,bright>>14,bright&31u);
            if(color) ++render_source_nonzero[engine];
            unsigned i=y*256+x;
            rendered_screen[engine][i]=color;
            if(i && color!=rendered_screen[engine][0]) ++render_nonuniform[engine];
            render_hash[engine]=(render_hash[engine]^color)*16777619u;
        }
        render_unsupported[engine]=unsupported;
    }
    render_bgc_on=0;
    CurCPU=saved_cpu;
}
static unsigned render_rgb888(uint16_t color) {
    unsigned r=color&31u, g=(color>>5)&31u, b=(color>>10)&31u;
    return ((r<<3)|(r>>2))|(((g<<3)|(g>>2))<<8)|(((b<<3)|(b>>2))<<16);
}
static int render_dump(const char *path) {
    FILE *file=fopen(path,"wb");
    if(!file) return 0;
    fprintf(file,"P6\n256 384\n255\n");
    int ok=1;
    for(unsigned screen=0;screen<2;screen++) {
        unsigned engine=(rendered_power&0x8000u)?screen:screen^1u;
        for(unsigned y=0;y<192;y++) {
            uint8_t row[256*3];
            for(unsigned x=0;x<256;x++) {
                unsigned color=render_rgb888(rendered_screen[engine][y*256+x]);
                row[x*3]=color; row[x*3+1]=color>>8; row[x*3+2]=color>>16;
            }
            if(fwrite(row,1,sizeof(row),file)!=sizeof(row)) ok=0;
        }
    }
    return fclose(file)==0 && ok;
}

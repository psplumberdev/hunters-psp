/* Bounded software scanout for the first ROM-authored 2D screen.
   Supports text backgrounds and LCDC direct display. Unimplemented layers
   are reported; they must never be mistaken for a complete game frame. */
static uint16_t rendered_screen[2][256*192];
static unsigned render_unsupported[2], render_nonuniform[2];
static uint32_t render_hash[2];
static uint16_t render_reg16(unsigned engine,unsigned offset) {
    return display_regs[engine][offset]|((uint16_t)display_regs[engine][offset+1]<<8);
}
static uint32_t render_reg32(unsigned engine,unsigned offset) {
    return render_reg16(engine,offset)|((uint32_t)render_reg16(engine,offset+2)<<16);
}
static uint16_t render_palette(unsigned engine,unsigned index) {
    uint16_t value;
    memcpy(&value,(uint8_t*)palette_ram+engine*0x400u+(index&255u)*2u,2);
    return value&0x7FFFu;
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
static void render_snapshot(void) {
    unsigned saved_cpu=CurCPU; CurCPU=0;
    for(unsigned engine=0;engine<2;engine++) {
        uint32_t cnt=render_reg32(engine,0);
        unsigned mode=(cnt>>16)&(engine?1u:3u), bg_mode=cnt&7u;
        unsigned layers=(cnt>>8)&15u, unsupported=0;
        if(mode==1 && !(cnt&0x80u)) {
            if(cnt&(1u<<12)) unsupported|=1; /* OBJ */
            if(cnt&(7u<<13)) unsupported|=2; /* windows */
            if(cnt&(1u<<30)) unsupported|=4; /* extended palettes */
            if((layers&1) && (cnt&8)) unsupported|=8; /* 3D */
            for(unsigned bg=0;bg<4;bg++) if(layers&(1u<<bg)) {
                if(!render_bg_kind(bg_mode,bg)) unsupported|=16;
                if(render_reg16(engine,8+bg*2)&0x40u) unsupported|=32; /* mosaic */
            }
            if(render_reg16(engine,0x50)&0xC0u) unsupported|=64; /* blending */
        }
        if(mode==3) unsupported|=128; /* main-memory FIFO */
        render_unsupported[engine]=unsupported;
        render_nonuniform[engine]=0; render_hash[engine]=2166136261u;
        unsigned bright=render_reg16(engine,0x6C);
        for(unsigned y=0;y<192;y++) for(unsigned x=0;x<256;x++) {
            uint16_t color=0x7FFF;
            if(!(video_power&1u)) color=0;
            else if(!(cnt&0x80u) && mode==2) {
                unsigned bank=(cnt>>18)&3u;
                color=(vram_control[bank]&0x87u)==0x80u ?
                    vram_read(0x06800000u+bank*0x20000u+(y*256+x)*2u,2)&0x7FFFu:0;
            } else if(!(cnt&0x80u) && mode==1) {
                color=render_palette(engine,0);
                unsigned priority=4;
                if(video_power&(engine?0x200u:2u))
                    for(unsigned bg=0;bg<4;bg++) if(layers&(1u<<bg)) {
                        unsigned kind=render_bg_kind(bg_mode,bg);
                        if(!kind || (!bg && (cnt&8u))) continue;
                        unsigned p=render_reg16(engine,8+bg*2)&3u;
                        if(p>=priority) continue;
                        uint16_t pixel=kind==1?render_text_pixel(engine,bg,x,y):render_affine_pixel(engine,bg,kind,x,y);
                        if(pixel&0x8000u) { color=pixel&0x7FFFu; priority=p; }
                    }
            }
            /* Master brightness does not affect forced blank/display-off. */
            if(mode && !(cnt&0x80u)) color=render_brightness(color,bright>>14,bright&31u);
            unsigned i=y*256+x;
            rendered_screen[engine][i]=color;
            if(i && color!=rendered_screen[engine][0]) ++render_nonuniform[engine];
            render_hash[engine]=(render_hash[engine]^color)*16777619u;
        }
    }
    CurCPU=saved_cpu;
}
static unsigned render_rgb888(uint16_t color) {
    unsigned r=color&31u, g=(color>>5)&31u, b=(color>>10)&31u;
    return ((r<<3)|(r>>2))|(((g<<3)|(g>>2))<<8)|(((b<<3)|(b>>2))<<16);
}
#ifdef PROBE_HOST_TEST
static int render_dump(const char *path) {
    FILE *file=fopen(path,"wb");
    if(!file) return 0;
    fprintf(file,"P6\n256 384\n255\n");
    int ok=1;
    for(unsigned screen=0;screen<2;screen++) {
        unsigned engine=(video_power&0x8000u)?screen:screen^1u;
        for(unsigned i=0;i<256*192;i++) {
            unsigned color=render_rgb888(rendered_screen[engine][i]);
            uint8_t rgb[3]={color,color>>8,color>>16};
            if(fwrite(rgb,1,3,file)!=3) ok=0;
        }
    }
    return fclose(file)==0 && ok;
}
#endif

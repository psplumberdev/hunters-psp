/* Independently implemented DS texture/lighting subset. See GBATEK's texture
   formats, texture-coordinate transforms and lighting register descriptions.
   Edge coverage, translucent sorting and fixed-point quirks are not a claim
   of bit-exact DS rasterization. Included after the geometry state. */
#ifndef GX3D_VRAM_READ
#error Supply the geometry engine VRAM reader, separate from CPU VRAM windows
#endif

static unsigned gx3d_texture_axis(int32_t coordinate,unsigned size,unsigned repeat,unsigned flip) {
    int32_t texel=coordinate>>4;
    if(!repeat) return texel<0?0u:(unsigned)texel>=size?size-1u:(unsigned)texel;
    unsigned wrapped=(unsigned)texel&(size-1u);
    return flip && ((unsigned)texel&size) ? size-1u-wrapped : wrapped;
}

/* Inlined so constant denominators (2, 8, 32) become shifts. */
static inline __attribute__((always_inline)) uint16_t gx3d_mix_colors(uint16_t a,uint16_t b,unsigned wa,unsigned wb,unsigned denominator) {
    unsigned result=0;
    for(unsigned shift=0;shift<15;shift+=5)
        result|=((((a>>shift)&31u)*wa+((b>>shift)&31u)*wb)/denominator)<<shift;
    return (uint16_t)result;
}

/* gx3d_mix_colors(a,b,wa,wb,32) for wa+wb==32, all channels at once:
   R, B, G spread to bits 0, 10, 21; each weighted sum is at most 31*32=992,
   so no field carries into the next. Same results, two multiplies. */
static inline __attribute__((always_inline)) uint16_t gx3d_mix32(uint16_t a,uint16_t b,unsigned wa,unsigned wb) {
    uint32_t sa=(a&0x7C1Fu)|((uint32_t)(a&0x03E0u)<<16), sb=(b&0x7C1Fu)|((uint32_t)(b&0x03E0u)<<16);
    uint32_t m=(sa*wa+sb*wb)>>5;
    return (uint16_t)((m&0x7C1Fu)|((m>>16)&0x03E0u));
}

static uint16_t gx3d_sample_texture(int32_t s,int32_t t,unsigned *alpha) {
    uint32_t param=gx3d_tex_param;
    unsigned format=(param>>26)&7u, width=8u<<((param>>20)&7u), height=8u<<((param>>23)&7u);
    unsigned x=gx3d_texture_axis(s,width,param&(1u<<16),param&(1u<<18));
    unsigned y=gx3d_texture_axis(t,height,param&(1u<<17),param&(1u<<19));
    unsigned base=(param&0xFFFFu)*8u, offset=y*width+x;
    unsigned palette=gx3d_palette_base*(format==2?8u:16u), index=0;
    *alpha=31;
    ++gx3d_texture_samples[format];
    switch(format) {
    case 0: return 0x7FFFu;
    case 7: {
        unsigned color=GX3D_VRAM_READ(base+offset*2u,2,0);
        *alpha=(color&0x8000u)?31u:0u;
        return color&0x7FFFu;
    }
    case 1: case 6: {
        unsigned packed=GX3D_VRAM_READ(base+offset,1,0);
        if(format==1) { index=packed&31u; *alpha=(packed>>5)*4u+(packed>>6); }
        else { index=packed&7u; *alpha=packed>>3; }
        break;
    }
    case 2: index=(GX3D_VRAM_READ(base+offset/4u,1,0)>>((offset&3u)*2u))&3u; break;
    case 3: index=(GX3D_VRAM_READ(base+offset/2u,1,0)>>((offset&1u)*4u))&15u; break;
    case 4: index=GX3D_VRAM_READ(base+offset,1,0); break;
    case 5: {
        unsigned block=(y/4u)*(width/4u)+x/4u, address=(base+block*4u)&0x7FFFFu;
        unsigned packed=GX3D_VRAM_READ(address,4,0);
        index=(packed>>(((y&3u)*4u+(x&3u))*2u))&3u;
        /* Slot 0/2 blocks use the lower/upper half of slot 1 for metadata. */
        unsigned attributes=GX3D_VRAM_READ(0x20000u+((address&0x1FFFFu)>>1)+((address&0x40000u)>>2),2,0);
        unsigned mode=attributes>>14;
        palette+=(attributes&0x3FFFu)*4u;
        if(index==3u && mode<2u) { *alpha=0; return 0; }
        if(index<2u || !(mode&1u)) return GX3D_VRAM_READ(palette+index*2u,2,1)&0x7FFFu;
        uint16_t c0=GX3D_VRAM_READ(palette,2,1), c1=GX3D_VRAM_READ(palette+2u,2,1);
        if(mode==1u) return gx3d_mix_colors(c0,c1,1,1,2);
        return gx3d_mix_colors(c0,c1,index==2u?5u:3u,index==2u?3u:5u,8);
    }
    }
    if(format>=2u && format<=4u && !index && (param&(1u<<29))) *alpha=0;
    return GX3D_VRAM_READ(palette+index*2u,2,1)&0x7FFFu;
}

static unsigned gx3d_expand6(unsigned value) { return value?value*2u+1u:0u; }

static uint16_t gx3d_shade(uint16_t vertex,int32_t s,int32_t t,unsigned *alpha) {
    unsigned mode=(gx3d_polygon_attr>>4)&3u;
    if(mode>=2u) gx3d_unsupported_modes|=1u; /* toon/highlight/shadow */
    if(!(gx3d_disp_control&1u) || !(gx3d_tex_param&(7u<<26))) return vertex;
    unsigned tex_alpha;
    uint16_t texture=gx3d_sample_texture(s,t,&tex_alpha);
    unsigned result=0;
    if(mode!=1u) {
        /* Modulate per channel, from a table of the formula below. A white
           vertex returns the texel itself: ((t6+1)*64-1)/64 = t6. */
        static uint8_t table[32*32]; static int ready;
        if(!ready) {
            for(unsigned v5=0;v5<32;v5++) for(unsigned t5=0;t5<32;t5++)
                table[v5*32u+t5]=(uint8_t)((((gx3d_expand6(t5)+1u)*(gx3d_expand6(v5)+1u)-1u)/64u)>>1);
            ready=1;
        }
        if((vertex&0x7FFFu)==0x7FFFu) result=texture&0x7FFFu;
        else for(unsigned shift=0;shift<15;shift+=5)
            result|=(unsigned)table[((vertex>>shift)&31u)*32u+((texture>>shift)&31u)]<<shift;
        *alpha=((*alpha+1u)*(tex_alpha+1u)-1u)/32u;
        return (uint16_t)result;
    }
    for(unsigned shift=0;shift<15;shift+=5) {
        unsigned vc=gx3d_expand6((vertex>>shift)&31u), tc=gx3d_expand6((texture>>shift)&31u), color;
        if(mode==1u) {
            unsigned ta=gx3d_expand6(tex_alpha);
            color=tex_alpha==0?vc:tex_alpha==31?tc:(tc*ta+vc*(63u-ta))/64u;
        } else color=((tc+1u)*(vc+1u)-1u)/64u;
        result|=(color>>1)<<shift;
    }
    if(mode!=1u) *alpha=((*alpha+1u)*(tex_alpha+1u)-1u)/32u;
    return (uint16_t)result;
}

static int32_t gx3d_signed10(uint32_t value) { return (int32_t)(value&511u)-(int32_t)(value&512u); }

static void gx3d_tex_generate(int32_t x,int32_t y,int32_t z,unsigned shift) {
    for(unsigned i=0;i<2;i++) {
        int64_t sum=(int64_t)x*gx3d_texture[i]+(int64_t)y*gx3d_texture[4+i]+(int64_t)z*gx3d_texture[8+i];
        gx3d_tex_coord[i]=(int16_t)(gx3d_tex_raw[i]+(sum>>shift));
    }
}

static void gx3d_direction_vector(uint32_t packed,int32_t *out) {
    int32_t input[3]={gx3d_signed10(packed),gx3d_signed10(packed>>10),gx3d_signed10(packed>>20)};
    for(unsigned r=0;r<3;r++) {
        int64_t sum=0;
        for(unsigned c=0;c<3;c++) sum+=(int64_t)input[c]*gx3d_direction[c*4u+r];
        out[r]=(int32_t)(sum>>12);
    }
}

static void gx3d_light_vector(uint32_t packed) {
    gx3d_direction_vector(packed,gx3d_light[packed>>30]);
}

static __attribute__((noinline)) void gx3d_normal(uint32_t packed) {
    int32_t normal[3];
    if((gx3d_tex_param>>30)==2u)
        gx3d_tex_generate(gx3d_signed10(packed),gx3d_signed10(packed>>10),gx3d_signed10(packed>>20),17);
    gx3d_direction_vector(packed,normal);
    unsigned result[3]={gx3d_emission&31u,(gx3d_emission>>5)&31u,(gx3d_emission>>10)&31u};
    for(unsigned light=0;light<4;light++) if(gx3d_polygon_attr&(1u<<light)) {
        int64_t dot=0, half_dot=0;
        for(unsigned axis=0;axis<3;axis++) {
            dot-=(int64_t)normal[axis]*gx3d_light[light][axis];
            half_dot-=(int64_t)normal[axis]*((gx3d_light[light][axis]-(axis==2?512:0))/2);
        }
        unsigned diffuse=dot<=0?0u:dot>=262144?512u:(unsigned)(dot>>9);
        unsigned half=half_dot<=0?0u:half_dot>=262144?512u:(unsigned)(half_dot>>9);
        unsigned shine=(half*half)>>9;
        if(gx3d_shininess_enabled) shine=gx3d_shininess[shine>=512?127:shine/4]*2u;
        for(unsigned c=0;c<3;c++) {
            unsigned shift=c*5u, lc=(gx3d_light_color[light]>>shift)&31u;
            result[c]+=((((gx3d_diffuse>>shift)&31u)*diffuse+
                         ((gx3d_specular>>shift)&31u)*shine+
                         ((gx3d_ambient>>shift)&31u)*512u)*lc)>>14;
        }
    }
    gx3d_color=0;
    for(unsigned c=0;c<3;c++) gx3d_color|=(result[c]>31?31:result[c])<<(c*5u);
    ++gx3d_lit_vertices;
}

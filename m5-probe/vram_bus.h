/* CPU-visible VRAM subset, following the pinned runner/src/vram.cpp maps.
   Texture/ext-palette modes retain physical data but are not CPU windows.
   Rendering, display capture, DMA and timing are separate services. */
static uint8_t vram[0xA4000], vram_control[9];
static const uint32_t vram_offset[9]={0,0x20000,0x40000,0x60000,0x80000,0x90000,0x94000,0x98000,0xA0000};
static const uint32_t vram_size[9]={0x20000,0x20000,0x20000,0x20000,0x10000,0x4000,0x4000,0x8000,0x4000};
static unsigned graphics_vram_attempts, graphics_vram_control_writes;
/* Bank mapping is constant within a 16 KiB page and changes only on a
   VRAMCNT write, so vram_mask() results are cached per CPU and page and
   the whole cache is dropped whenever any bank control changes. */
static uint16_t vram_mask_cache[2][1024];
static int32_t vram_tex_page[2][32]; /* physical offset, -1 none, -2 overlap */
static unsigned vram_map_valid;
/* Banks written since the texture cache last looked (bit per bank A..I). */
static unsigned vram_dirty_banks;
/* Bumped on every VRAM content change (the 2D layer-line cache key). */
static unsigned render_vram_gen;
static unsigned render_vram_cgen; /* bumped only when a write changes VRAM bytes (render2d.h's GE overlay key) */
/* Writes per VRAM bank: the 2D line cache keys a BG on the banks it reads. */
static uint32_t vram_bank_gen[9];
#define VRAM_TOUCH(mask) do { unsigned _m=(mask); vram_dirty_banks|=_m; ++render_vram_gen; while(_m) { ++vram_bank_gen[__builtin_ctz(_m)]; _m&=_m-1u; } } while(0)
static uint8_t vram_map_key[9]; /* vram_control the cache was built from */
static void vram_map_changed(void) { vram_map_valid=0; }
/* Also catches direct writes to vram_control (fixtures, state load). */
static inline int vram_map_current(void) {
    /* Byte compares: the PSP compiler turns small memcpy into library calls. */
    if(!vram_map_valid) return 0;
    for(unsigned i=0;i<9;i++) if(vram_control[i]!=vram_map_key[i]) return 0;
    return 1;
}

static int vram_control_index(uint32_t a) {
    if(a>=0x04000240u && a<=0x04000246u) return a-0x04000240u;
    if(a>=0x04000248u && a<=0x04000249u) return a-0x04000241u;
    return -1;
}
static uint8_t vram_control_read(uint32_t a) {
    if(CurCPU==NDS_ARM7) {
        if(a==0x04000240u) return ((vram_control[2]&0x87u)==0x82u) |
            (((vram_control[3]&0x87u)==0x82u)<<1);
        return a==0x04000241u?3:0; /* Supported shared-WRAM mode. */
    }
    if(a==0x04000247u) return 3;
    int bank=vram_control_index(a);
    return bank<0?0:vram_control[bank];
}
static int vram_control_write(uint32_t a,uint32_t value,unsigned width) {
    if(a==0x04000247u && width==1) {
        if(CurCPU==NDS_ARM9 && (value&3u)!=3u) fault("WRAM_BANKING_UNSUPPORTED",a);
        return 1;
    }
    if(vram_control_index(a)<0) return 0;
    if(CurCPU!=NDS_ARM9) return 1;
    /* A word at 244 includes WRAMCNT. Do not silently change its mapping. */
    if(a<=0x04000247u && a+width>0x04000247u &&
       ((value>>((0x04000247u-a)*8u))&3u)!=3u) {
        fault("WRAM_BANKING_UNSUPPORTED",0x04000247u); return 1;
    }
    for(unsigned i=0;i<width;i++) {
        int bank=vram_control_index(a+i);
        if(bank<0) continue;
        unsigned mask=bank<2?0x9Bu:bank<4?0x9Fu:bank==4?0x87u:bank<7?0x9Fu:0x83u;
        vram_control[bank]=(value>>(i*8u))&mask;
        vram_map_changed();
        ++graphics_vram_control_writes;
    }
    return 1;
}
static unsigned vram_mask_compute(uint32_t a) {
    unsigned mask=0, region=(a>>21)&7u;
    for(unsigned b=0;b<9;b++) {
        unsigned cnt=vram_control[b], mode=cnt&7u, ofs=(cnt>>3)&3u;
        int mapped=0;
        if(!(cnt&0x80u)) continue;
        if(CurCPU==NDS_ARM7) {
            mapped=b>=2 && b<=3 && mode==2 && ((a>>17)&1u)==(ofs&1u);
        } else if(region>=4) {
            mapped=mode==0 && a>=0x06800000u+vram_offset[b] &&
                a<0x06800000u+vram_offset[b]+vram_size[b];
        } else {
            unsigned slot=(a>>14)&(region==0?31u:region==2?15u:7u);
            if(b<4 && region==0 && mode==1) mapped=slot>=ofs*8 && slot<ofs*8+8;
            else if(b<2 && region==2 && mode==2) mapped=slot/8==(ofs&1u);
            else if(b==2 && region==1 && mode==4) mapped=1;
            else if(b==3 && region==3 && mode==4) mapped=1;
            else if(b==4 && ((region==0 && mode==1)||(region==2 && mode==2))) mapped=slot<4;
            else if((b==5 || b==6) && ((region==0 && mode==1)||(region==2 && mode==2))) {
                unsigned base=(ofs&1u)+((ofs&2u)<<1);
                mapped=slot==base || slot==base+2;
            } else if(b==7 && region==1 && mode==1) mapped=!(slot&2u);
            else if(b==8 && region==1 && mode==1) mapped=(slot&2u)!=0;
            else if(b==8 && region==3 && mode==2) mapped=1;
        }
        if(mapped) mask|=1u<<b;
    }
    return mask;
}
static void vram_map_rebuild(void) {
    memset(vram_mask_cache,0xFF,sizeof(vram_mask_cache));
    for(unsigned palette=0;palette<2;palette++) for(unsigned page=0;page<32;page++) {
        int32_t phys=-1; unsigned a=page*0x4000u;
        for(unsigned bank=palette?4u:0u;bank<(palette?7u:4u);bank++) {
            unsigned control=vram_control[bank], offset=(control>>3)&3u;
            if((control&0x87u)!=0x83u) continue;
            unsigned base=palette ? (bank==4?0u:((offset&1u)+((offset&2u)<<1))*0x4000u)
                                  : offset*0x20000u;
            if(a>=base && a-base<vram_size[bank]) phys=phys==-1?(int32_t)(vram_offset[bank]+a-base):-2;
        }
        vram_tex_page[palette][page]=phys;
    }
    memcpy(vram_map_key,vram_control,9);
    vram_map_valid=1;
}
static unsigned vram_mask(uint32_t a) {
    if((a>>24)!=6u) return vram_mask_compute(a);
    if(!vram_map_current()) vram_map_rebuild();
    uint16_t *e=&vram_mask_cache[CurCPU&1u][(a>>14)&1023u];
    if(*e==0xFFFFu) *e=(uint16_t)vram_mask_compute(a);
    return *e;
}
static uint32_t vram_read(uint32_t a,unsigned width) {
    unsigned mask=vram_mask(a); uint32_t value=0;
    a&=~(width-1u);
    for(unsigned b=0;b<9;b++) if(mask&(1u<<b)) {
        for(unsigned i=0;i<width;i++)
            value|=(uint32_t)vram[vram_offset[b]+((a+i)&(vram_size[b]-1u))]<<(i*8u);
    }
    return value;
}
static void vram_write(uint32_t a,uint32_t value,unsigned width) {
    unsigned mask=vram_mask(a);
    ++graphics_vram_attempts;
    if(!mask || (CurCPU==NDS_ARM9 && width==1)) return;
    a&=~(width-1u);
    if(!(mask&(mask-1u))) { /* one bank: the usual case */
        unsigned b=(unsigned)__builtin_ctz(mask);
        uint8_t *p=vram+vram_offset[b]+(a&(vram_size[b]-1u));
        /* Caches (2D lines, GE overlay, GE textures) are dropped only when
           the bytes change: the game rewrites much of VRAM unchanged. */
        if(p[0]!=(uint8_t)value || (width>1u && (p[1]!=(uint8_t)(value>>8) || (width>2u && (p[2]!=(uint8_t)(value>>16) || p[3]!=(uint8_t)(value>>24))))))
            { VRAM_TOUCH(mask); ++render_vram_cgen; }
        p[0]=(uint8_t)value;
        if(width>1u) { p[1]=(uint8_t)(value>>8); if(width>2u) { p[2]=(uint8_t)(value>>16); p[3]=(uint8_t)(value>>24); } }
    } else { VRAM_TOUCH(mask); ++render_vram_cgen; for(unsigned b=0;b<9;b++) if(mask&(1u<<b)) {
        for(unsigned i=0;i<width;i++)
            vram[vram_offset[b]+((a+i)&(vram_size[b]-1u))]=(uint8_t)(value>>(i*8u));
    } }
    if(!graphics_vram_writes) { first_vram_addr=a; first_vram_value=value; }
    ++graphics_vram_writes; ++writes[CurCPU];
}

/* The geometry engine has its own VRAM bus. Texture banks are deliberately
   absent from the ARM9 CPU windows; read the selected physical banks here.
   Overlapping mappings are ORed, just like the CPU-side VRAM bus. */
static uint32_t vram_texture_read(unsigned address,unsigned width,unsigned palette) {
    uint32_t result=0;
    if(!vram_map_current()) vram_map_rebuild();
    for(unsigned i=0;i<width;i++) {
        unsigned a=address+i;
        if(!palette) a&=0x7FFFFu;
        if(a<0x80000u) {
            int32_t phys=vram_tex_page[palette?1:0][a>>14];
            if(phys==-1) continue;
            if(phys>=0) { result|=(uint32_t)vram[(uint32_t)phys+(a&0x3FFFu)]<<(i*8u); continue; }
        }
        for(unsigned bank=palette?4u:0u;bank<(palette?7u:4u);bank++) {
            unsigned control=vram_control[bank], offset=(control>>3)&3u;
            if((control&0x87u)!=0x83u) continue;
            unsigned base=palette ? (bank==4?0u:((offset&1u)+((offset&2u)<<1))*0x4000u)
                                  : offset*0x20000u;
            if(a>=base && a-base<vram_size[bank])
                result|=(uint32_t)vram[vram_offset[bank]+a-base]<<(i*8u);
        }
    }
    return result;
}
/* Same result as vram_texture_read for reads inside one mapped 16 KB page.
   The geometry engine calls vram_texture_begin() once per triangle (no VRAM
   control write can happen while one triangle is rasterized). */
static inline void vram_texture_begin(void) { if(!vram_map_current()) vram_map_rebuild(); }
static inline uint32_t vram_texture_read_fast(unsigned address,unsigned width,unsigned palette) {
    unsigned a=palette?address:(address&0x7FFFFu);
    if(a<0x80000u && (a&0x3FFFu)+width<=0x4000u) {
        int32_t phys=vram_tex_page[palette?1:0][a>>14];
        if(phys>=0) {
            const uint8_t *b=vram+(uint32_t)phys+(a&0x3FFFu);
            if(width==1) return b[0];
            if(width==2) return b[0]|((uint32_t)b[1]<<8);
            return b[0]|((uint32_t)b[1]<<8)|((uint32_t)b[2]<<16)|((uint32_t)b[3]<<24);
        }
        if(phys==-1) return 0;
    }
    return vram_texture_read(address,width,palette);
}

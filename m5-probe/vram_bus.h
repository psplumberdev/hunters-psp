/* CPU-visible VRAM subset, following the pinned runner/src/vram.cpp maps.
   Texture/ext-palette modes retain physical data but are not CPU windows.
   Rendering, display capture, DMA and timing are separate services. */
static uint8_t vram[0xA4000], vram_control[9];
static const uint32_t vram_offset[9]={0,0x20000,0x40000,0x60000,0x80000,0x90000,0x94000,0x98000,0xA0000};
static const uint32_t vram_size[9]={0x20000,0x20000,0x20000,0x20000,0x10000,0x4000,0x4000,0x8000,0x4000};
static unsigned graphics_vram_attempts, graphics_vram_control_writes;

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
        ++graphics_vram_control_writes;
    }
    return 1;
}
static unsigned vram_mask(uint32_t a) {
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
    for(unsigned b=0;b<9;b++) if(mask&(1u<<b)) {
        for(unsigned i=0;i<width;i++)
            vram[vram_offset[b]+((a+i)&(vram_size[b]-1u))]=(uint8_t)(value>>(i*8u));
    }
    if(!graphics_vram_writes) { first_vram_addr=a; first_vram_value=value; }
    ++graphics_vram_writes; ++writes[CurCPU];
}

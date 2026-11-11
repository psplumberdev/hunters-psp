/* DS display registers and scanline IRQs. Timing follows the pinned
   ndsrecomp runner/src/io.cpp (system clock: 2130 cycles x 263 lines).
   State belongs to the guest; no startup IRQ or image is injected. */
static uint8_t display_regs[2][0x70];
static uint16_t display_stat[2], display_vcount, display_next_vcount;
static unsigned display_next_valid, display_vblank, display_match[2];
static unsigned display_frames, display_vblank_irqs[2];
static uint64_t display_last, display_next_edge;

static void display_reset(void) {
    memset(display_regs,0,sizeof(display_regs));
    memset(display_stat,0,sizeof(display_stat));
    memset(display_vblank_irqs,0,sizeof(display_vblank_irqs));
    display_vcount=display_next_vcount=0;
    display_next_valid=display_vblank=display_frames=0;
    display_match[0]=display_match[1]=1;
    display_last=0;
    display_next_edge=1606u;
}
static void display_tick(uint64_t now) {
    if(now<=display_last) return;
    /* Most scheduler steps cross no display edge; avoid 64-bit division
       on the PSP's MIPS CPU in that common case. */
    if(now<display_next_edge) { display_last=now; return; }
    uint64_t previous=display_last/2130u, current=now/2130u;
    for(uint64_t line=previous+1;line<=current;line++) {
        if(line%263u==0) { display_vcount=0; ++display_frames; }
        else if(display_next_valid) display_vcount=display_next_vcount;
        else ++display_vcount;
        display_next_valid=0;
        for(unsigned cpu=0;cpu<2;cpu++) {
            unsigned match=((display_stat[cpu]&0x80u)<<1)|(display_stat[cpu]>>8);
            display_match[cpu]=display_vcount==match;
            if(display_match[cpu] && (display_stat[cpu]&0x20u)) {
                IF[cpu]|=4u; irq_recompute(cpu);
            }
        }
        if(display_vcount==262u) display_vblank=0;
        else if(display_vcount==192u) {
            display_vblank=1;
            render_frame_boundary();
            dma_trigger(0,1); dma_trigger(1,1);
            for(unsigned cpu=0;cpu<2;cpu++) if(display_stat[cpu]&8u) {
                IF[cpu]|=1u; ++display_vblank_irqs[cpu]; irq_recompute(cpu);
            }
        }
    }
    /* HBlank IRQs are enabled independently on the two CPUs. */
    for(unsigned cpu=0;cpu<2;cpu++) {
        unsigned edge=cpu?1613u:1606u;
        uint64_t before=display_last<edge?0:(display_last-edge)/2130u+1;
        uint64_t after=now<edge?0:(now-edge)/2130u+1;
        if(after>before && (display_stat[cpu]&0x10u)) {
            IF[cpu]|=2u; irq_recompute(cpu);
        }
        if(cpu==0 && after>before) dma_trigger(0,2);
    }
    display_last=now;
    unsigned phase=now%2130u;
    display_next_edge=now-phase+(phase<1606u?1606u:phase<1613u?1613u:2130u);
}
static uint32_t display_read(uint32_t address) {
    if(address==0x04000004u) {
        unsigned stat=display_stat[CurCPU] | display_vblank |
            (display_match[CurCPU]<<2);
        if(display_last%2130u >= (CurCPU?1613u:1606u)) stat|=2u;
        return stat|((uint32_t)display_vcount<<16);
    }
    if(CurCPU!=NDS_ARM9) return 0;
    unsigned engine=(address>>12)&1u, offset=address&0xFFFu;
    uint32_t value=0;
    for(unsigned i=0;i<4 && offset+i<0x70;i++)
        value|=(uint32_t)display_regs[engine][offset+i]<<(8*i);
    return value;
}
static int display_write(uint32_t address,uint32_t value,unsigned width) {
    if(!is_display_register(address)) return 0;
    if(!graphics_display_writes) first_display_addr=address;
    ++graphics_display_writes; ++writes[CurCPU];
    if(address==0x04000004u || address==0x04000005u) {
        /* The pinned bus ignores byte writes to DISPSTAT/VCOUNT. */
        if(width==1) return 1;
        display_stat[CurCPU]=value&0xFFB8u;
        if(width==4) { display_next_vcount=value>>16; display_next_valid=1; }
        return 1;
    }
    if(address==0x04000006u || address==0x04000007u) {
        if(width==2) { display_next_vcount=value; display_next_valid=1; }
        return 1;
    }
    if(CurCPU!=NDS_ARM9) return 1;
    unsigned engine=(address>>12)&1u, offset=address&0xFFFu;
    for(unsigned i=0;i<width && offset+i<0x70;i++)
        display_regs[engine][offset+i]=value>>(8*i);
    return 1;
}

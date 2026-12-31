#ifndef PROF_BEGIN
#define PROF_BEGIN() do{}while(0)
#define PROF_END(k) do{}while(0)
#endif
/* DS display registers and scanline IRQs. Timing follows the pinned
   ndsrecomp runner/src/io.cpp (system clock: 2130 cycles x 263 lines).
   State belongs to the guest; no startup IRQ or image is injected. */
static uint8_t display_regs[2][0x70];
static uint16_t display_stat[2], display_vcount, display_next_vcount;
static unsigned display_next_valid, display_vblank, display_match[2];
static unsigned display_frames, display_vblank_irqs[2];
static uint64_t display_last, display_next_edge;
static unsigned dispcap_writes, dispcap_active, dispcap_completed;
static unsigned dispcap_lines, dispcap_pixels, dispcap_unsupported;
static uint32_t dispcap_last_value;
static void display_capture_line(unsigned line);
static void display_capture_begin(void) {
    dispcap_active=!!(display_regs[0][0x67]&0x80u);
}

static void display_reset(void) {
    memset(display_regs,0,sizeof(display_regs));
    memset(display_stat,0,sizeof(display_stat));
    memset(display_vblank_irqs,0,sizeof(display_vblank_irqs));
    display_vcount=display_next_vcount=0;
    display_next_valid=display_vblank=display_frames=0;
    display_match[0]=display_match[1]=1;
    display_last=0;
    display_next_edge=1606u;
    dispcap_writes=dispcap_active=dispcap_completed=0;
    dispcap_lines=dispcap_pixels=dispcap_unsupported=0;
    dispcap_last_value=0;
}
static void display_tick(uint64_t now) {
    if(now<=display_last) return;
    if(!display_last) display_capture_begin();
    /* Most scheduler steps cross no display edge; avoid 64-bit division
       on the PSP's MIPS CPU in that common case. */
    if(now<display_next_edge) { display_last=now; return; }
    uint64_t previous=display_last/2130u, current=now/2130u;
    for(uint64_t line=previous+1;line<=current;line++) {
        /* Commit the visible line before VBlank swaps the 3D framebuffer.
           Capture is guest work, even when presentation is skipped/frozen. */
        if(dispcap_active && display_vcount<192u) { PROF_BEGIN(); display_capture_line(display_vcount); PROF_END(PROF_CAPTURE); }
        if(line%263u==0) { display_vcount=0; ++display_frames;
#ifdef PROBE_HOST_TEST
            if(getenv("M5_IRQ_CENSUS") && display_frames%10u==0u) fprintf(stderr,"DSTAT frame=%u stat9=%04X stat7=%04X IE9=%08X IE7=%08X IME9=%u\n",display_frames,display_stat[0],display_stat[1],IE[0],IE[1],IME[0]);
#endif
        }
        else if(display_next_valid) display_vcount=display_next_vcount;
        else ++display_vcount;
        display_next_valid=0;
        if(display_vcount==0) display_capture_begin();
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
            if(dispcap_active) {
                display_regs[0][0x67]&=0x7fu;
                dispcap_active=0; ++dispcap_completed;
            }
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
        if(after>before && (display_stat[cpu]&0x10u) &&
           (!m5_fast || m5_hblank_stride<=1u || display_vcount%m5_hblank_stride==m5_hblank_stride-1u)) {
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
    if(!engine && offset>=0x64u && offset<0x68u) { ++dispcap_writes; dispcap_last_value=value; }
    for(unsigned i=0;i<width && offset+i<0x70;i++)
        display_regs[engine][offset+i]=value>>(8*i);
    return 1;
}

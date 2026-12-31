/* Engine-A capture into physical LCDC VRAM. Register interpretation and
   RGB555 blending follow pinned runner/src/gpu2d.cpp stage_capture.
   The runtime commits at scanline end (not dot-accurate). */
static void display_capture_line(unsigned line) {
    static const unsigned widths[4]={128,256,256,256}, heights[4]={128,64,128,192};
    uint32_t cap=render_reg32(0,0x64), cnt=render_reg32(0,0);
    unsigned size=(cap>>20)&3u, width=widths[size], bank=(cap>>16)&3u;
    unsigned mode=(cap>>29)&3u, srcbank=(cnt>>18)&3u;
    if(line>=heights[size] || (vram_control[bank]&0x87u)!=0x80u ||
       (cnt&0x80u)) return;
    gx3d_capture_recent=8u;
    /* Single-screen view, steady dual-screen flip: engine A is on the hidden
       screen and its capture is shown there next frame. */
    if(gx3d_view_only>=0 && gx3d_flips>=2u && ((video_power>>15)&1u)==(unsigned)gx3d_view_only) {
        gx3d_capture_skipped+=!line; return;
    }
    unsigned dst=(((cap>>18)&3u)*0x8000u+line*width*2u)&0x1ffffu;
    unsigned src=line*512u;
    if(((cnt>>16)&3u)!=2u) src+=((cap>>26)&3u)*0x8000u;
    unsigned eva=cap&31u, evb=(cap>>8)&31u;
    if(eva>16u) eva=16u;
    if(evb>16u) evb=16u;
    unsigned saved_cpu=CurCPU; CurCPU=NDS_ARM9;
    ++render_epoch;
    /* Stage the entire line before writing: source and destination may alias. */
    uint16_t pixels[256], composed[256];
    if(mode!=1u && !(cap&(1u<<24))) {
        render_composite_line(0,cnt,line,width,composed,&dispcap_unsupported);
        render_line_check(0,cnt,line,width,composed);
    }
    for(unsigned x=0;x<width;x++) {
        uint16_t a=0,b=0,out;
        if(mode!=1u) {
            if(cap&(1u<<24)) {
                a=gx3d_pixel(x,line)&0x7fffu;
                if(gx3d_displayed_alpha[line*256u+x]) a|=0x8000u;
            } else {
                a=composed[x]|0x8000u;
                if(cnt&(7u<<13)) dispcap_unsupported|=2u; /* windows */
                if(cnt&(1u<<30)) dispcap_unsupported|=4u; /* extended palettes */
            }
        }
        if(mode!=0u) {
            if(cap&(1u<<25)) dispcap_unsupported|=128u; /* unfed display FIFO */
            else if((vram_control[srcbank]&0x87u)==0x80u) {
                unsigned p=srcbank*0x20000u+((src+x*2u)&0x1ffffu);
                b=vram[p]|((uint16_t)vram[p+1]<<8);
            }
        }
        if(mode==0u) out=a;
        else if(mode==1u) out=b;
        else {
            unsigned wa=(a>>15)*eva, wb=(b>>15)*evb;
            out=(wa || wb)?0x8000u:0;
            for(unsigned shift=0;shift<15;shift+=5) {
                unsigned c=((((a>>shift)&31u)*wa+((b>>shift)&31u)*wb+8u)>>4);
                out|=(c>31u?31u:c)<<shift;
            }
        }
        pixels[x]=out;
    }
    VRAM_TOUCH(1u<<bank); ++render_vram_cgen;
    for(unsigned x=0;x<width;x++) {
        unsigned p=bank*0x20000u+((dst+x*2u)&0x1ffffu);
        vram[p]=pixels[x]; vram[p+1]=pixels[x]>>8;
    }
    CurCPU=saved_cpu;
    ++dispcap_lines; dispcap_pixels+=width;
}

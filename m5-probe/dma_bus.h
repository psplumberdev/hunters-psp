/* Bounded DS DMA for immediate and display-triggered memory transfers.
   Register layout/reload semantics follow pinned runner/src/io.cpp.
   Transfer cycle costs are approximate, as in the CPU diagnostic. */
typedef struct {
    uint32_t src,dst,cnt,current_src,current_dst,remaining;
    unsigned active,mode;
} M5Dma;
static M5Dma dma_channels[2][4];
static uint32_t dma_fill[4];
static unsigned dma_starts,dma_completions,dma_units;
static void dma_reset(void) {
    memset(dma_channels,0,sizeof(dma_channels)); memset(dma_fill,0,sizeof(dma_fill));
    dma_starts=dma_completions=dma_units=0;
}
static void dma_start(unsigned cpu,unsigned ch) {
    M5Dma *d=&dma_channels[cpu][ch];
    if(d->active || !(d->cnt&0x80000000u)) return;
    unsigned mask=cpu?(ch==3?0xFFFFu:0x3FFFu):0x1FFFFFu;
    d->remaining=d->cnt&mask;
    if(!d->remaining) d->remaining=mask+1;
    if((d->cnt&0x600000u)==0x600000u) d->current_dst=d->dst;
    if((d->cnt&0x1800000u)==0x1800000u) d->current_src=d->src;
    d->active=1; ++dma_starts;
#ifdef PROBE_HOST_TEST
    if(!cpu && (d->current_dst&~0x3Fu)==0x04000400u) { static unsigned shown; if(shown++<6) fprintf(stderr,"GXDMA_START ch=%u src=%08X n=%u cnt=%08X frame=%u\n",ch,d->current_src,d->remaining,d->cnt,display_frames); }
    if(!cpu && (d->current_dst&~0x3Fu)==0x04000400u) {
        static unsigned shown;
        for(unsigned o=0;o<4;o++) if(o!=ch && dma_channels[0][o].active && (dma_channels[0][o].current_dst&~0x3Fu)==0x04000400u && shown<20) {
            ++shown; fprintf(stderr,"GXDMA_OVERLAP new ch=%u src=%08X n=%u cnt=%08X | busy ch=%u src=%08X left=%u frame=%u pc=%08X\n",
                ch,d->current_src,d->remaining,d->cnt,o,dma_channels[0][o].current_src,dma_channels[0][o].remaining,display_frames,g_cpu.R[15]);
        }
    }
#endif
}
static void dma_trigger(unsigned cpu,unsigned mode) {
    for(unsigned ch=0;ch<4;ch++)
        if(dma_channels[cpu][ch].mode==mode) dma_start(cpu,ch);
}
static uint32_t dma_read(uint32_t address) {
    if(address>=0x040000E0u) return CurCPU==0?dma_fill[(address-0x040000E0u)/4]:0;
    unsigned offset=address-0x040000B0u;
    M5Dma *d=&dma_channels[CurCPU][offset/12];
    return offset%12==0?d->src:offset%12==4?d->dst:d->cnt;
}
static int dma_run(unsigned cpu,uint64_t target);
static int dma_write(uint32_t address,uint32_t value,unsigned width) {
    if(address<0x040000B0u || address>=0x040000F0u) return 0;
    unsigned shift=(address&3u)*8u;
    uint32_t mask=width==4?0xFFFFFFFFu:((1u<<(width*8))-1u)<<shift;
    if(address>=0x040000E0u) {
        if(CurCPU==0) {
            uint32_t *p=&dma_fill[(address-0x040000E0u)/4];
            *p=(*p&~mask)|((value<<shift)&mask);
        }
        return 1;
    }
    unsigned offset=address-0x040000B0u, ch=offset/12;
    M5Dma *d=&dma_channels[CurCPU][ch];
    unsigned field=(offset%12)/4;
    uint32_t *p=field==0?&d->src:field==1?&d->dst:&d->cnt;
    uint32_t old=*p;
    *p=(old&~mask)|((value<<shift)&mask);
    if(field==2) {
#ifdef PROBE_HOST_TEST
        if(!CurCPU && d->active && !(d->cnt&0x80000000u) && (d->current_dst&~0x3Fu)==0x04000400u) {
            static unsigned shown; if(shown++<10) fprintf(stderr,"GXDMA_CANCEL ch=%u left=%u src_at=%08X pc=%08X frame=%u\n",ch,d->remaining,d->current_src,g_cpu.R[15],display_frames);
        }
#endif
        if(!(d->cnt&0x80000000u)) d->active=0;
#ifdef PROBE_HOST_TEST
        else if((old&0x80000000u) && !CurCPU && ch==3) {
            static unsigned shown; if(shown++<10) fprintf(stderr,"GXDMA_START_IGNORED ch=%u active=%u left=%u width=%u newsrc=%08X cnt=%08X pc=%08X lr=%08X frame=%u\n",
                ch,d->active,d->remaining,width,d->src,d->cnt,g_cpu.R[15],g_cpu.R[14],display_frames);
        }
#endif
        else if(!(old&0x80000000u)) {
            d->current_src=d->src; d->current_dst=d->dst;
            d->mode=CurCPU?(d->cnt>>28)&3u:(d->cnt>>27)&7u;
            if(d->mode==0) {
                /* Immediate DMA stops the CPU until it is done (melonDS
                   DMA::Start -> NDS::StopCPU). Running it on alongside the
                   CPU let Hunters queue the next 118-word geometry chunk on a
                   busy channel: the start was ignored, the chunk lost, and
                   the FIFO stream desynchronised (rooms mostly missing). */
                dma_start(CurCPU,ch);
                while(d->active && !faults) dma_run(CurCPU,UINT64_MAX);
            }
            else if(d->mode==(CurCPU?2u:5u)) {
                /* Gamecard DMA: one unit per ready ROM data word. Start at
                   once if a word is already waiting in the card buffer. */
                if(card.cpu==CurCPU && (card.control&0x00800000u)) dma_start(CurCPU,ch);
            }
            else if(d->mode!=1 && !(CurCPU==0 && d->mode==2))
                fault("UNSUPPORTED_DMA_MODE",d->cnt);
        }
    }
    return 1;
}
#if M5_LEAN_BANKS_BUILT
/* Fast builds: a run of DMA units from plain main RAM to one VRAM bank, with
   the same results as the per-unit loop below (bus_read_*_slow ->
   read_word -> ram[], bus_write_*_slow -> vram_write). Stays inside one 4 KB
   source page and one 16 KB VRAM page; leaves the pages with read_word
   literal overrides, DTCM, an active card (read_word polls it) and anything
   that is not a single mapped bank to the per-unit loop. Returns the number of
   units done (0: do the next unit the normal way). */
static unsigned dma_fast_run(M5Dma *d,unsigned cpu,unsigned width,uint64_t target) {
    if(card.deadline!=UINT64_MAX || card.irq || (card.control&0x00800000u)) return 0;
    uint32_t s=d->current_src&~(width-1u), t=d->current_dst&~(width-1u);
    if(s-RAM_BASE>=0x01000000u || (t>>24)!=6u) return 0;
    if((s&~0xFFFu)==0x02004000u || (s&~0xFFFu)==0x02380000u) return 0; /* literal pages */
    if(dtcm_contains(s&~0xFFFu,4u)) return 0;
    unsigned n=d->remaining, per=cpu?2u:4u;
    unsigned ls=(0x1000u-(s&0xFFFu))/width, lt=(0x4000u-(t&0x3FFFu))/width;
    if(ls<n) n=ls;
    if(lt<n) n=lt;
    { uint64_t left=target-g_runtime_cycles, units=(left+per-1u)/per; if(units<n) n=(unsigned)units; }
    if(!n) return 0;
    unsigned mask=vram_mask(t);
    if(!mask || (mask&(mask-1u))) return 0;
    unsigned b=(unsigned)__builtin_ctz(mask);
    const uint8_t *src=(const uint8_t*)ram+((s-RAM_BASE)&0x3FFFFFu);
    uint8_t *dst=vram+vram_offset[b]+(t&(vram_size[b]-1u));
    unsigned bytes=n*width;
    if((t&(vram_size[b]-1u))+bytes>vram_size[b]) return 0;
    if(!graphics_vram_writes) {
        first_vram_addr=t;
        first_vram_value=width==4?(uint32_t)src[0]|((uint32_t)src[1]<<8)|((uint32_t)src[2]<<16)|((uint32_t)src[3]<<24)
                                 :(uint32_t)src[0]|((uint32_t)src[1]<<8);
    }
    if(memcmp(dst,src,bytes)) { memcpy(dst,src,bytes); ++render_vram_cgen; VRAM_TOUCH(mask); }
    graphics_vram_attempts+=n; graphics_vram_writes+=n; writes[CurCPU]+=n;
    d->current_src+=bytes; d->current_dst+=bytes;
    d->remaining-=n; dma_units+=n;
    g_runtime_cycles+=(uint64_t)n*per;
    return n;
}
#endif
#ifdef PROBE_HOST_TEST
static int gx_dma_in_write;
/* -1: a geometry-FIFO DMA is active but this write is not from it. */
int m5_gx_dma_writing(void) {
    if(gx_dma_in_write) return 1;
    for(unsigned o=0;o<4;o++) if(dma_channels[0][o].active && (dma_channels[0][o].current_dst&~0x3Fu)==0x04000400u) return -1;
    return 0;
}
#define GXW_BEGIN gx_dma_in_write=1;
#define GXW_END gx_dma_in_write=0;
#else
#define GXW_BEGIN
#define GXW_END
#endif
static int dma_run(unsigned cpu,uint64_t target) {
    for(unsigned ch=0;ch<4;ch++) {
        M5Dma *d=&dma_channels[cpu][ch];
        if(!d->active) continue;
        unsigned width=(d->cnt&0x4000000u)?4:2;
        unsigned source_mode=(d->cnt>>23)&3u, dest_mode=(d->cnt>>21)&3u;
        while(d->remaining && g_runtime_cycles<target && !faults) {
#if M5_LEAN_BANKS_BUILT
            if(source_mode==0u && (dest_mode==0u || dest_mode==3u) && dma_fast_run(d,cpu,width,target)) continue;
            /* ARM9 main RAM -> geometry FIFO (fixed 0x04000400-43F): the
               per-unit loop's read ends in ram[] (read_word's main-RAM exit:
               no literal page, no DTCM/ITCM, card idle) and its write reaches
               gx3d_write (no earlier handler claims 0x040004xx on the ARM9). */
            if(!cpu && width==4u && source_mode==0u && dest_mode==2u && (d->current_dst&~3u)-0x04000400u<0x40u &&
               card.deadline==UINT64_MAX && !card.irq && !(card.control&0x00800000u)) {
                uint32_t dest=d->current_dst&~3u, source=0; unsigned did=0;
                (void)dest;
                while(d->remaining && g_runtime_cycles<target && !faults) {
                    source=d->current_src&~3u;
                    if(source-RAM_BASE>=0x01000000u || (source&~0xFFFu)==0x02004000u || (source&~0xFFFu)==0x02380000u ||
                       itcm_contains(source) || dtcm_contains(source,4)) break;
                    /* The checks above hold for the whole 4 KiB page (TCMs
                       are 16 KiB aligned here): feed the FIFO up to its end. */
                    unsigned run=(0x1000u-(source&0xFFFu))/4u;
                    if(run>d->remaining) run=d->remaining;
                    if(itcm_contains(source+run*4u-4u) || dtcm_contains(source+run*4u-4u,4)) run=1;
                    const uint32_t *p=&ram[((source-RAM_BASE)&0x3FFFFFu)/4];
                    read_pc[CurCPU]=g_cpu.R[15];
                    GXW_BEGIN unsigned k=gx3d_fifo_write_block(p,run,target); GXW_END
                    if(!k) break;
                    read_addr[CurCPU]=source+(k-1u)*4u; read_value[CurCPU]=p[k-1u];
                    d->current_src+=4u*k; d->remaining-=k; dma_units+=k; did=1;
                }
                if(did) continue;
            }
#endif
            uint32_t source=d->current_src&~(width-1u), dest=d->current_dst&~(width-1u);
#ifdef PROBE_HOST_TEST
            { static int st=-1; static unsigned long cnt[2][4][4][16], tot; if(st<0) st=getenv("M5_DMA_STATS")!=0;
              if(st) { ++cnt[cpu][source_mode][dest_mode][dest>>24&15]; if(!(++tot%2000000ul)) {
                for(unsigned c=0;c<2;c++) for(unsigned a=0;a<4;a++) for(unsigned b=0;b<4;b++) for(unsigned r=0;r<16;r++) if(cnt[c][a][b][r]>tot/50)
                  fprintf(stderr,"DMA_STATS cpu=%u src_mode=%u dst_mode=%u dst=0%Xxxxxxx width=%u units=%lu of %lu src=%08X\n",c,a,b,r,width,cnt[c][a][b][r],tot,source); } } }
#endif
            /* DMA cannot access ARM9 TCM or write the BIOS region. */
            uint32_t value=source<0x02000000u?0:width==4?bus_read_u32_slow(source):bus_read_u16_slow(source);
            if(dest>=0x02000000u && !faults) {
                GXW_BEGIN
                if(width==4) bus_write_u32_slow(dest,value);
                else bus_write_u16_slow(dest,value);
                GXW_END
            }
            if(source_mode!=2) d->current_src+=source_mode==1?-(uint32_t)width:width;
            if(dest_mode!=2) d->current_dst+=dest_mode==1?-(uint32_t)width:width;
            --d->remaining; ++dma_units;
            g_runtime_cycles+=cpu?2:4;
        }
        if(!d->remaining) {
            d->active=0; ++dma_completions;
            if(!(d->cnt&0x2000000u) || !d->mode) d->cnt&=~0x80000000u;
            if(d->cnt&0x40000000u) { IF[cpu]|=1u<<(8+ch); irq_recompute(cpu); }
        }
        return 1;
    }
    return 0;
}

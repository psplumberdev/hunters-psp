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
        if(!(d->cnt&0x80000000u)) d->active=0;
        else if(!(old&0x80000000u)) {
            d->current_src=d->src; d->current_dst=d->dst;
            d->mode=CurCPU?(d->cnt>>28)&3u:(d->cnt>>27)&7u;
            if(d->mode==0) dma_start(CurCPU,ch);
            else if(d->mode!=1 && !(CurCPU==0 && d->mode==2))
                fault("UNSUPPORTED_DMA_MODE",d->cnt);
        }
    }
    return 1;
}
static int dma_run(unsigned cpu,uint64_t target) {
    for(unsigned ch=0;ch<4;ch++) {
        M5Dma *d=&dma_channels[cpu][ch];
        if(!d->active) continue;
        unsigned width=(d->cnt&0x4000000u)?4:2;
        unsigned source_mode=(d->cnt>>23)&3u, dest_mode=(d->cnt>>21)&3u;
        while(d->remaining && g_runtime_cycles<target && !faults) {
            uint32_t source=d->current_src&~(width-1u), dest=d->current_dst&~(width-1u);
            /* DMA cannot access ARM9 TCM or write the BIOS region. */
            uint32_t value=source<0x02000000u?0:width==4?bus_read_u32_slow(source):bus_read_u16_slow(source);
            if(dest>=0x02000000u && !faults) {
                if(width==4) bus_write_u32_slow(dest,value);
                else bus_write_u16_slow(dest,value);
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

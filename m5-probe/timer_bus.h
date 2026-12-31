/* Four independent timers per CPU, clocked in DS system cycles. The ARM9
   CPU timestamp runs at twice that rate. No host-wall-clock dependency. */
typedef struct { uint16_t reload, count, control; uint64_t phase; } M5Timer;
static M5Timer timers[2][4];
static uint64_t timer_last[2], timer_overflows[2][4];
/* Earliest CPU time at which any running prescaled timer overflows. Cascade
   timers only move when their source overflows, so this bounds them too.
   Performance builds skip timer_tick() in the yield check until then. */
static uint64_t timer_deadline[2];
static unsigned timer_reads[2], timer_writes[2];
static void timer_reset(void) {
    memset(timers,0,sizeof(timers)); memset(timer_last,0,sizeof(timer_last));
    memset(timer_deadline,0,sizeof(timer_deadline));
    memset(timer_overflows,0,sizeof(timer_overflows));
    memset(timer_reads,0,sizeof(timer_reads)); memset(timer_writes,0,sizeof(timer_writes));
}
static int timer_address(uint32_t a) { return a>=0x04000100u && a<0x04000110u; }
static void timer_tick(unsigned cpu,uint64_t cpu_time) {
    uint64_t now=cpu?cpu_time:cpu_time>>1;
    if(now<=timer_last[cpu]) return;
    uint64_t delta=now-timer_last[cpu], carry=0;
    timer_last[cpu]=now;
    for(unsigned i=0;i<4;i++) {
        M5Timer *t=&timers[cpu][i];
        if(!(t->control&0x80u)) { carry=0; continue; }
        uint64_t ticks;
        if(i && (t->control&4u)) ticks=carry;
        else {
            static const unsigned shifts[4]={0,6,8,10};
            unsigned shift=shifts[t->control&3u];
            uint64_t elapsed=delta+t->phase;
            ticks=elapsed>>shift; t->phase=elapsed&((1u<<shift)-1u);
        }
        carry=0;
        uint32_t remaining=65536u-t->count;
        if(ticks<remaining) t->count+=(uint16_t)ticks;
        else {
            ticks-=remaining;
            uint32_t period=65536u-t->reload;
            carry=1u+ticks/period;
            t->count=(uint16_t)(t->reload+ticks%period);
            timer_overflows[cpu][i]+=carry;
            if(t->control&0x40u) { IF[cpu]|=1u<<(3u+i); irq_recompute(cpu); }
        }
    }
    uint64_t next=UINT64_MAX;
    for(unsigned i=0;i<4;i++) {
        M5Timer *t=&timers[cpu][i];
        if(!(t->control&0x80u) || (i && (t->control&4u))) continue;
        static const unsigned shifts[4]={0,6,8,10};
        uint64_t when=timer_last[cpu]+(((uint64_t)(65536u-t->count))<<shifts[t->control&3u])-t->phase;
        if(when<next) next=when;
    }
    timer_deadline[cpu]=next==UINT64_MAX?UINT64_MAX:cpu?next:next<<1;
}
static uint32_t timer_read(uint32_t a) {
    ++timer_reads[CurCPU]; timer_tick(CurCPU,g_runtime_cycles);
    M5Timer *t=&timers[CurCPU][(a-0x04000100u)/4u];
    return t->count|((uint32_t)t->control<<16);
}
static int timer_write(uint32_t a,uint32_t value,unsigned width) {
    if(!timer_address(a)) return 0;
    /* The pinned runner and melonDS ignore byte timer writes. */
    if(width==1u) return 1;
    ++timer_writes[CurCPU]; timer_tick(CurCPU,g_runtime_cycles);
    unsigned i=(a-0x04000100u)/4u, offset=a&3u;
    M5Timer *t=&timers[CurCPU][i];
    timer_deadline[CurCPU]=0; g_nds_fast_limit=0; /* recompute at the next check */
    if(!offset) t->reload=(uint16_t)value;
    if(offset==2u || (!offset && width==4u)) {
        unsigned control=(offset?value:value>>16)&0xc7u;
        if(!i) control&=~4u;
        if((control&0x80u) && !(t->control&0x80u)) { t->count=t->reload; t->phase=0; }
        t->control=control;
    }
    return 1;
}

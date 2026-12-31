/* V59: the DS mixer on the PSP Media Engine (M5_ME_SOUND).

   The main CPU stops mixing. It keeps the sound registers (snd_regs) and a
   closed-form copy of the parts of the mixer the game can see: each
   channel's timer, position and busy bit and each capture unit's timer,
   position and busy bit (me_snd_advance). Those depend only on register
   values and time, never on sample data, so the busy bits the ARM7 driver
   reads are the ones the full mixer would give.

   Every register write goes, with its ARM7 time, into a queue (me_snd_post)
   and the main loop adds a "mix up to now" marker every 16 samples. A second
   instance of sound_bus.h (me_ prefixed names, state in its own 64-byte
   lines) runs on the Media Engine: it takes the queue in order, mixes up to
   each event's time and applies it, exactly as sound_sync + sound_write do
   on one CPU, and fills an output ring the audio thread plays.

   Caches: the two CPUs' data caches are not coherent. The queue, its
   indices and the output ring are used through uncached addresses on both
   sides. Twice a frame the main CPU writes its data cache back and sends a
   marker on which the ME writes back and invalidates its own; the ME then
   reads sample data (and its own capture writes) fresh through its cache.
   Sample data written in the last half frame may be heard from the old
   copy: a Fast-mode shortcut. The exact mode never starts the ME.

   On the host (PROBE_HOST_TEST) the same code runs without an ME: the queue
   is consumed on the main thread, M5_ME_SOUND=1 at every marker, =2 after
   every event with a check of the predicted state against the second
   mixer's (ME_SOUND_CHECK in the log). */
#define ME_SND_Q 4096u                  /* events, power of two */
enum { ME_EV_WRITE=0, ME_EV_SYNC=1, ME_EV_SYNC_WB=2 };
typedef struct { uint32_t t_lo, t_hi, a, v, kind; } MeSndEv;
typedef struct {
    volatile uint32_t head;             /* main writes */
    volatile uint32_t tail;             /* ME writes */
    volatile uint32_t quit, alive, spins;
    volatile uint32_t ring_write, ring_read;
    uint32_t pad[9];
    MeSndEv ev[ME_SND_Q];
} MeSndShared;

/* ---- second mixer instance (runs on the ME) ---- */
#define SND_INSTANCE_ME
#define SND_STATE_HEADER "me_sound_state.h"
#define SND_NOTE_WRITE(a) ((void)0)
#define SndChannel MeSndChannel
#define SndCapture MeSndCapture
#define SndDec MeSndDec
#define snd_channel_layout_check me_snd_channel_layout_check
#define snd_capture_layout_check me_snd_capture_layout_check
#define snd_adpcm_table me_snd_adpcm_table
#define snd_adpcm_index me_snd_adpcm_index
#define snd_reg32 me_snd_reg32
#define snd_reg16 me_snd_reg16
#define snd_mem8 me_snd_mem8
#define snd_mem_write8 me_snd_mem_write8
#define snd_loop_bytes me_snd_loop_bytes
#define snd_len_bytes me_snd_len_bytes
#define snd_sad me_snd_sad
#define snd_channel_start me_snd_channel_start
#define snd_stop me_snd_stop
#define snd_next_p me_snd_next_p
#define snd_pan me_snd_pan
#define snd_next me_snd_next
#define snd_run me_snd_run
#define snd_pan_out me_snd_pan_out
#define snd_capture_run me_snd_capture_run
#define snd_mix_one me_snd_mix_one
#define snd_mix_steps me_snd_mix_steps
#define sound_sync me_sound_sync
#define snd_reg_write me_snd_reg_write
#define snd_host_drain me_snd_host_drain_unused
#include "sound_bus.h"
#undef SND_INSTANCE_ME
#undef SND_STATE_HEADER
#undef SND_NOTE_WRITE
#undef SndChannel
#undef SndCapture
#undef SndDec
#undef snd_channel_layout_check
#undef snd_capture_layout_check
#undef snd_adpcm_table
#undef snd_adpcm_index
#undef snd_reg32
#undef snd_reg16
#undef snd_mem8
#undef snd_mem_write8
#undef snd_loop_bytes
#undef snd_len_bytes
#undef snd_sad
#undef snd_channel_start
#undef snd_stop
#undef snd_next_p
#undef snd_pan
#undef snd_next
#undef snd_run
#undef snd_pan_out
#undef snd_capture_run
#undef snd_mix_one
#undef snd_mix_steps
#undef sound_sync
#undef snd_reg_write
#undef snd_host_drain
#undef snd_regs
#undef snd_ch
#undef snd_cap
#undef snd_time
#undef snd_samples
#undef snd_starts
#undef snd_capture_starts
#undef snd_writes
#undef snd_capture_unsupported
#undef snd_ring
#undef snd_ring_write
#undef snd_ring_read
#undef snd_block_steps

#ifdef PROBE_HOST_TEST
#define ME_UNCACHED(p) (p)
#else
#define ME_UNCACHED(p) ((void *)(0x40000000u | (uint32_t)(p)))
#endif
static int me_snd_mode;                 /* host: 1 consume at markers, 2 after every event */
static uint64_t me_snd_last_sync, me_snd_last_wb;
static uint32_t me_snd_events, me_snd_full_waits, me_snd_mismatch;
static int16_t me_snd_ring_buf[SND_RING*2] __attribute__((aligned(64)));

/* Bring the ME instance to the main side's state (start, and after a load). */
static void me_snd_seed(void) {
    memcpy(me_st->regs,snd_regs,sizeof(snd_regs));
    memcpy(me_st->ch,snd_ch,sizeof(snd_ch));
    memcpy(me_st->cap,snd_cap,sizeof(snd_cap));
    me_st->time=snd_time;
}

/* The ME's loop: the queue in order; never returns until quit. */
#if !defined(PROBE_HOST_TEST)
static void me_dcache_wbinv_all(void) {
    for(int i=0;i<8192;i+=64) {
        __asm__ volatile("cache 0x14, 0(%0)\n\tcache 0x14, 0(%0)" :: "r"(i) : "memory");
    }
    __asm__ volatile("sync" ::: "memory");
}
#else
static void me_dcache_wbinv_all(void) {}
#endif
static void me_snd_take(const MeSndEv *e) {
    uint64_t t=((uint64_t)e->t_hi<<32)|e->t_lo;
    unsigned kind=e->kind&0xFFu;
    if(kind==ME_EV_SYNC_WB) me_dcache_wbinv_all();
    me_sound_sync(t);
    if(kind==ME_EV_WRITE) me_snd_reg_write(e->a,e->v,e->kind>>8);
}
#ifdef PROBE_HOST_TEST
static void me_snd_host_drain(void);
#endif
static void me_snd_consume(void) {
    MeSndShared *sh=me_sh;
    while(sh->tail!=sh->head) {
        MeSndEv e=sh->ev[sh->tail&(ME_SND_Q-1u)];
        me_snd_take(&e);
        sh->tail=sh->tail+1u;
#ifdef PROBE_HOST_TEST
        if(sh->ring_write-sh->ring_read>=SND_RING/2u) me_snd_host_drain();
#endif
    }
}
#if !defined(PROBE_HOST_TEST)
static int me_snd_main(int unused) {
    (void)unused;
    MeSndShared *sh=me_sh;
    sh->alive=1;
    while(!sh->quit) {
        if(sh->tail==sh->head) {        /* idle: do not flood the bus with uncached reads */
            for(volatile int i=0;i<200;i++) {}
            ++sh->spins;
            continue;
        }
        MeSndEv e=sh->ev[sh->tail&(ME_SND_Q-1u)];
        me_snd_take(&e);
        __asm__ volatile("sync" ::: "memory");
        sh->tail=sh->tail+1u;
    }
    me_dcache_wbinv_all();
    sh->alive=0;
    return 0;
}
#endif

/* ---- main side ---- */
static void me_snd_push(uint32_t kind,uint64_t t,uint32_t a,uint32_t v) {
    MeSndShared *sh=me_sh;
    uint32_t h=sh->head;
    if(h-sh->tail>=ME_SND_Q) {
#ifdef PROBE_HOST_TEST
        me_snd_consume();
#else
        ++me_snd_full_waits;
        while(h-sh->tail>=ME_SND_Q) {}
#endif
    }
    MeSndEv *e=&sh->ev[h&(ME_SND_Q-1u)];
    e->t_lo=(uint32_t)t; e->t_hi=(uint32_t)(t>>32); e->a=a; e->v=v; e->kind=kind;
#ifndef PROBE_HOST_TEST
    __asm__ volatile("sync" ::: "memory");
#endif
    sh->head=h+1u;
    ++me_snd_events;
#ifdef PROBE_HOST_TEST
    if(me_snd_mode>=2) me_snd_consume();
#endif
}
static void me_snd_check(const char *where);
static void me_snd_post(uint32_t a,uint32_t v,unsigned width) {
    me_snd_push(ME_EV_WRITE|(width<<8),g_runtime_cycles,a,v);
#ifdef PROBE_HOST_TEST
    if(me_snd_mode>=2) me_snd_check("write");
#endif
}
/* Main loop hook (replaces the periodic sound_sync). */
static void me_snd_tick(uint64_t now) {
    if(now<me_snd_last_sync+16u*1024u) return;
    me_snd_last_sync=now;
    if(now>=me_snd_last_wb+280000u) {   /* about twice a frame */
        me_snd_last_wb=now;
#ifndef PROBE_HOST_TEST
        sceKernelDcacheWritebackAll();
#endif
        me_snd_push(ME_EV_SYNC_WB,now,0,0);
    } else me_snd_push(ME_EV_SYNC,now,0,0);
#ifdef PROBE_HOST_TEST
    if(me_snd_mode==1) me_snd_consume();
#endif
}

/* Closed form of N timer overflows for a position that counts one per
   overflow and, on reaching b, loops to l or stops. Returns 1 for a stop. */
static int me_pos_run(int64_t *pos,uint64_t n,int64_t b,int64_t l,unsigned repeat) {
    if(!(repeat&3u)) { *pos+=(int64_t)n; return 0; }
    uint64_t first=*pos+1>=b ? 1u : (uint64_t)(b-*pos);
    if(n<first) { *pos+=(int64_t)n; return 0; }
    if(!(repeat&1u)) return 1;
    uint64_t r=n-first;
    if(l>=b) *pos=l; else *pos=l+(int64_t)(r%(uint64_t)(b-l));
    return 0;
}
/* Timer: 512 ticks a step, reload on overflow; returns the overflows. */
static uint64_t me_timer_run(uint32_t *timer,uint32_t reload,uint64_t steps) {
    uint64_t t=(uint64_t)*timer+512u*steps;
    if(t<0x10000u) { *timer=(uint32_t)t; return 0; }
    uint64_t p=0x10000u-reload, x=t-0x10000u;
    *timer=reload+(uint32_t)(x%p);
    return 1u+x/p;
}
/* Advance the visible state over the mixer steps up to now (sound_sync's
   step times) without mixing. */
static void me_snd_advance(uint64_t now) {
    if(snd_time>now) return;
    uint64_t k=(now-snd_time)/1024u+1u;
    snd_time+=1024u*k;
    unsigned master=snd_reg16(0x100u);
    if(!(master&0x8000u)) return;
    for(unsigned n=0;n<SND_CHANNELS;n++) {
        uint32_t cnt=snd_reg32(n*16u);
        if(!(cnt&0x80000000u)) continue;
        unsigned format=(cnt>>29)&3u, type=format;
        if(format==3u) { if(n>=14u) type=4u; else if(n>=8u) type=3u; else continue; }
        uint32_t loop=snd_loop_bytes(n), end=loop+snd_len_bytes(n);
        if(type<3u && end<16u) continue;
        SndChannel *c=&snd_ch[n];
        if(c->key_on) { snd_channel_start(n); c->key_on=0; }
        uint64_t ov=me_timer_run(&c->timer,snd_reg16(n*16u+8u),k);
        if(!ov) continue;
        if(type==4u) continue;          /* noise: position unused */
        if(type==3u) { c->pos+=(int32_t)ov; continue; }
        int64_t b, l, pos=c->pos;
        if(type==0u) { b=end; l=loop; }
        else if(type==1u) { b=(end+1u)>>1; l=loop>>1; }
        else { b=(int64_t)end<<1; l=(int64_t)loop<<1; }
        if(me_pos_run(&pos,ov,b,l,(cnt>>27)&3u)) { snd_stop(n); continue; }
        c->pos=(int32_t)pos;
    }
    for(unsigned u=0;u<2;u++) {
        uint8_t *cc=&snd_regs[0x108u+u];
        if(!(*cc&0x80u)) continue;
        SndCapture *kp=&snd_cap[u];
        uint64_t ov=me_timer_run(&kp->timer,snd_reg16((u?3u:1u)*16u+8u),k);
        if(!ov) continue;
        uint32_t len=(uint32_t)snd_reg16(0x114u+u*8u)<<2; if(!len) len=4;
        uint32_t size=(*cc&0x08u)?1u:2u;
        uint64_t first=kp->pos>=len ? 1u : (len-kp->pos+size-1u)/size;
        if(ov<first) { kp->pos+=size*(uint32_t)ov; continue; }
        if(*cc&0x04u) { *cc&=0x7Fu; continue; }
        uint64_t cyc=(len+size-1u)/size;
        kp->pos=size*(uint32_t)((ov-first)%cyc);
    }
}

/* sound_read's hook. */
static void me_snd_read_sync(uint64_t now) {
    me_snd_advance(now);
#ifdef PROBE_HOST_TEST
    if(me_snd_mode>=2) me_snd_check("read");
#endif
}
#ifdef PROBE_HOST_TEST
/* M5_ME_SOUND=2: the second mixer is in step; its visible state must match. */
static void me_snd_check(const char *where) {
    me_snd_push(ME_EV_SYNC,g_runtime_cycles,0,0);
    me_snd_advance(g_runtime_cycles);
    int bad=0;
    if(me_st->time!=snd_time) bad=1;
    for(unsigned n=0;n<SND_CHANNELS && !bad;n++) {
        if(me_st->regs[n*16u+3u]!=snd_regs[n*16u+3u]) bad=2;
        else if(snd_regs[n*16u+3u]&0x80u) {
            const MeSndChannel *m=&me_st->ch[n]; const SndChannel *c=&snd_ch[n];
            uint32_t cnt=snd_reg32(n*16u); unsigned format=(cnt>>29)&3u;
            if(m->key_on!=c->key_on) bad=3;
            else if(!c->key_on && m->timer!=c->timer) bad=4;
            else if(!c->key_on && format!=3u && m->pos!=c->pos) bad=5;
            if(bad && me_snd_mismatch<8) report("ME_SOUND_MISMATCH %s ch=%u kind=%d t=%llu timer=%u/%u pos=%d/%d cnt=%08X\n",
                where,n,bad,(unsigned long long)snd_time,m->timer,c->timer,m->pos,c->pos,cnt);
        }
        else if(bad && me_snd_mismatch<8) report("ME_SOUND_MISMATCH %s ch=%u kind=%d t=%llu reg3=%02X/%02X\n",where,n,bad,(unsigned long long)snd_time,me_st->regs[n*16u+3u],snd_regs[n*16u+3u]);
    }
    for(unsigned u=0;u<2 && !bad;u++) {
        if(me_st->regs[0x108u+u]!=snd_regs[0x108u+u]) bad=6;
        else if((snd_regs[0x108u+u]&0x80u) && (me_st->cap[u].timer!=snd_cap[u].timer || me_st->cap[u].pos!=snd_cap[u].pos)) bad=7;
    }
    if(bad) { if(me_snd_mismatch<8 && bad>=6) report("ME_SOUND_MISMATCH %s kind=%d t=%llu\n",where,bad,(unsigned long long)snd_time); ++me_snd_mismatch; }
}
/* Host: the second mixer's output goes to M5_ME_SOUND_WAV. */
static FILE *me_snd_wav; static uint32_t me_snd_wav_frames;
static void me_snd_wav_header(void) {
    uint32_t data=me_snd_wav_frames*4u, rate=32768u, byte_rate=rate*4u, riff=36u+data;
    uint8_t h[44]={'R','I','F','F',0,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,1,0,2,0,
                   0,0,0,0,0,0,0,0,4,0,16,0,'d','a','t','a',0,0,0,0};
    memcpy(h+4,&riff,4); memcpy(h+24,&rate,4); memcpy(h+28,&byte_rate,4); memcpy(h+40,&data,4);
    fseek(me_snd_wav,0,SEEK_SET); fwrite(h,1,44,me_snd_wav); fseek(me_snd_wav,0,SEEK_END);
}
static void me_snd_host_drain(void) {
    MeSndShared *sh=me_sh;
    while(sh->ring_read!=sh->ring_write) {
        if(me_snd_wav) { fwrite(&me_ring[(sh->ring_read&(SND_RING-1u))*2u],2,2,me_snd_wav); ++me_snd_wav_frames; }
        sh->ring_read=sh->ring_read+1u;
    }
}
static void me_snd_host_close(void) {
    if(!me_snd_on) return;
    me_snd_consume(); me_snd_host_drain();
    if(me_snd_wav) { me_snd_wav_header(); fclose(me_snd_wav); me_snd_wav=NULL; }
    report("ME_SOUND mode=%d events=%u mixed=%u starts=%u capture_starts=%u mismatches=%u\n",
           me_snd_mode,me_snd_events,me_st->samples,me_st->starts,me_st->capture_starts,me_snd_mismatch);
}
#else
static void me_snd_check(const char *where) { (void)where; }
#endif

/* Start: host from M5_ME_SOUND, PSP from psp_me_start (present_psp.h). */
static int me_snd_alloc(void) {
    static MeSndShared *shared; static MeSndState *state;
    if(!shared) shared=(MeSndShared *)memalign(64,(sizeof(MeSndShared)+63u)&~63u);
    if(!state) state=(MeSndState *)memalign(64,(sizeof(MeSndState)+63u)&~63u);
    if(!shared || !state) return 0;
    memset(shared,0,sizeof(*shared)); memset(state,0,sizeof(*state));
    me_sh=(MeSndShared *)ME_UNCACHED(shared);
    me_st=state;
    me_ring=(int16_t *)ME_UNCACHED(me_snd_ring_buf);
    return 1;
}
static int me_snd_begin(void) {
    if(!me_snd_alloc()) return 0;
    me_snd_seed();
    me_snd_last_sync=me_snd_last_wb=snd_time;
    me_snd_on=1;
    return 1;
}
#ifdef PROBE_HOST_TEST
static void me_snd_host_start(void) {
    const char *m=getenv("M5_ME_SOUND");
    if(!m || !*m || *m=='0') return;
    me_snd_mode=atoi(m);
    if(!me_snd_begin()) return;
    const char *p=getenv("M5_ME_SOUND_WAV");
    if(p && (me_snd_wav=fopen(p,"wb"))) me_snd_wav_header();
    atexit(me_snd_host_close);
    report("ME_SOUND host mode=%d\n",me_snd_mode);
}
#endif

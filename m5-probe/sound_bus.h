/* DS sound hardware (ARM7 0x04000400-0x0400051F), after GBATEK "DS Sound"
   and the behaviour of the pinned melonDS SPU (the project's oracle):
   16 channels (PCM8, PCM16, IMA-ADPCM; PSG duty on 8-13, noise on 14-15),
   the readable busy bit, both capture units (mixer -> RAM, the path NitroSDK
   uses for its effect/output routing) and the output selector.
   The game's own ARM7 sound driver programs these registers; nothing here is
   HLE.  Time is ARM7 cycles: one mixer step per 1024 cycles (~32728 Hz);
   channel and capture timers count at ARM7/2, i.e. 512 ticks per step.
   Differences from melonDS, kept small on purpose: sample data is read from
   memory when used (melonDS prefetches 16 bytes through a FIFO) and capture
   writes each sample at once (melonDS flushes every 16 bytes); capture
   "add" and "source" bits are counted, as melonDS also leaves them out. */
#define SND_CHANNELS 16u
#define SND_RING 16384u                /* stereo frames, power of two */
typedef struct {
    int32_t pos;           /* melonDS position semantics (starts -3/-1) */
    uint32_t timer;
    int32_t cur;
    int32_t adpcm_val, adpcm_idx, loop_val, loop_idx;
    uint32_t adpcm_byte, noise, key_on;
} SndChannel;
typedef struct { uint32_t timer, pos; } SndCapture;
/* Saved raw by savestate.h: same layout on x86-64 and the PSP. */
typedef char snd_channel_layout_check[sizeof(SndChannel)==40u?1:-1];
typedef char snd_capture_layout_check[sizeof(SndCapture)==8u?1:-1];
#ifdef SND_STATE_HEADER
/* A second mixer instance (me_sound.h: the PSP Media Engine) keeps its
   state where that header says. */
#include SND_STATE_HEADER
#else
static uint8_t snd_regs[0x120];        /* register bytes 0x400..0x51F */
static SndChannel snd_ch[SND_CHANNELS];
static SndCapture snd_cap[2];
static uint64_t snd_time;              /* ARM7 time of the next mixer step */
static uint32_t snd_samples, snd_starts, snd_capture_starts, snd_writes, snd_capture_unsupported;
static int16_t snd_ring[SND_RING*2];   /* output only, not saved */
static volatile uint32_t snd_ring_write, snd_ring_read;
static uint32_t snd_block_steps; /* samples mixed by snd_mix_steps (reported) */
#endif
#if defined(SND_ME_HOOKS) && !defined(SND_INSTANCE_ME)
static int me_snd_on;                  /* me_sound.h: the ME mixes, this side predicts */
static void me_snd_advance(uint64_t now);
static void me_snd_post(uint32_t a,uint32_t v,unsigned width);
static void me_snd_read_sync(uint64_t now);
#endif
#ifndef SND_NOTE_WRITE
#define SND_NOTE_WRITE(a) ram_note_write(a)
#endif
static const uint16_t snd_adpcm_table[89]={
    7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,88,97,
    107,118,130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,544,598,658,
    724,796,876,963,1060,1166,1282,1411,1552,1707,1878,2066,2272,2499,2749,3024,3327,
    3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,
    15289,16818,18500,20350,22385,24623,27086,29794,32767};
static const int8_t snd_adpcm_index[8]={-1,-1,-1,-1,2,4,6,8};

static inline uint32_t snd_reg32(unsigned off) {
    return snd_regs[off]|((uint32_t)snd_regs[off+1]<<8)|((uint32_t)snd_regs[off+2]<<16)|((uint32_t)snd_regs[off+3]<<24);
}
static inline unsigned snd_reg16(unsigned off) { return snd_regs[off]|((unsigned)snd_regs[off+1]<<8); }
static inline uint8_t snd_mem8(uint32_t a) {
    if(a>=0x02000000u && a<0x03000000u) return ((const uint8_t*)ram)[a&0x3FFFFFu];
    if(arm7_wram_contains(a,1)) return *arm7_wram_ptr(a);
    return 0;
}
static inline void snd_mem_write8(uint32_t a,uint8_t v) {
    if(a>=0x02000000u && a<0x03000000u) { ((uint8_t*)ram)[a&0x3FFFFFu]=v; SND_NOTE_WRITE(a); }
    else if(arm7_wram_contains(a,1)) *arm7_wram_ptr(a)=v;
}
static inline uint32_t snd_loop_bytes(unsigned n) { return (uint32_t)snd_reg16(n*16u+0xAu)<<2; }
static inline uint32_t snd_len_bytes(unsigned n) { return (snd_reg32(n*16u+0xCu)&0x1FFFFFu)<<2; }
static inline uint32_t snd_sad(unsigned n) { return snd_reg32(n*16u+4u)&0x07FFFFFCu; }

static void snd_channel_start(unsigned n) {
    SndChannel *c=&snd_ch[n];
    uint32_t cnt=snd_reg32(n*16u);
    c->timer=snd_reg16(n*16u+8u);
    c->pos=((cnt>>29)&3u)==3u ? -1 : -3;
    c->noise=0x7FFFu; c->cur=0;
    ++snd_starts;
}
static void snd_stop(unsigned n) { snd_ch[n].cur=0; snd_regs[n*16u+3u]&=0x7Fu; }
/* One timer tick of channel n. The register values come in decoded: they
   only change through sound_write, which syncs first (snd_stop clears the
   start bit and the caller stops calling). */
static inline __attribute__((always_inline)) void snd_next_p(unsigned n,unsigned type,uint32_t cnt,uint32_t loop,uint32_t end,uint32_t sad) {
    SndChannel *c=&snd_ch[n];
    unsigned repeat=(cnt>>27)&3u;
    if(type==0u) {
        if(++c->pos<0) return;
        if((uint32_t)c->pos>=end) {
            if(repeat&1u) c->pos=(int32_t)loop;
            else if(repeat&2u) { snd_stop(n); return; }
        }
        c->cur=(int32_t)(int8_t)snd_mem8(sad+(uint32_t)c->pos)*256;
    } else if(type==1u) {
        if(++c->pos<0) return;
        if(((uint32_t)c->pos<<1)>=end) {
            if(repeat&1u) c->pos=(int32_t)(loop>>1);
            else if(repeat&2u) { snd_stop(n); return; }
        }
        uint32_t a=sad+((uint32_t)c->pos<<1);
        c->cur=(int16_t)(snd_mem8(a)|(snd_mem8(a+1)<<8));
    } else if(type==2u) {
        ++c->pos;
        if(c->pos<8) {
            if(c->pos==0) {
                uint32_t h=snd_mem8(sad)|((uint32_t)snd_mem8(sad+1)<<8)|((uint32_t)snd_mem8(sad+2)<<16);
                c->adpcm_val=(int16_t)(h&0xFFFFu);
                c->adpcm_idx=(int32_t)((h>>16)&0x7Fu); if(c->adpcm_idx>88) c->adpcm_idx=88;
                c->loop_val=c->adpcm_val; c->loop_idx=c->adpcm_idx;
            }
            return;
        }
        if(((uint32_t)c->pos>>1)>=end) {
            if(repeat&1u) {
                c->pos=(int32_t)(loop<<1);
                c->adpcm_val=c->loop_val; c->adpcm_idx=c->loop_idx;
                c->adpcm_byte=snd_mem8(sad+loop);
            } else if(repeat&2u) { snd_stop(n); return; }
        } else {
            if(!(c->pos&1)) c->adpcm_byte=snd_mem8(sad+((uint32_t)c->pos>>1));
            else c->adpcm_byte>>=4;
            unsigned nib=c->adpcm_byte;
            uint32_t step=snd_adpcm_table[c->adpcm_idx], diff=step>>3;
            if(nib&1u) diff+=step>>2;
            if(nib&2u) diff+=step>>1;
            if(nib&4u) diff+=step;
            diff&=0xFFFFu;                     /* melonDS keeps diff in u16 */
            if(nib&8u) { c->adpcm_val-=(int32_t)diff; if(c->adpcm_val<-0x7FFF) c->adpcm_val=-0x7FFF; }
            else { c->adpcm_val+=(int32_t)diff; if(c->adpcm_val>0x7FFF) c->adpcm_val=0x7FFF; }
            c->adpcm_idx+=snd_adpcm_index[nib&7u];
            if(c->adpcm_idx<0) c->adpcm_idx=0;
            else if(c->adpcm_idx>88) c->adpcm_idx=88;
            if((uint32_t)c->pos==(loop<<1)) { c->loop_val=c->adpcm_val; c->loop_idx=c->adpcm_idx; }
        }
        c->cur=c->adpcm_val;
    } else if(type==3u) {               /* PSG: high for the last duty+1 of 8 */
        unsigned duty=(cnt>>24)&7u;
        ++c->pos;
        c->cur=(duty<7u && (unsigned)(c->pos&7)>=7u-duty)?0x7FFF:-0x7FFF;
    } else {                            /* noise */
        if(c->noise&1u) { c->noise=(c->noise>>1)^0x6000u; c->cur=-0x7FFF; }
        else { c->noise>>=1; c->cur=0x7FFF; }
    }
}
static inline unsigned snd_pan(unsigned n) { unsigned p=snd_regs[n*16u+2u]&0x7Fu; return p==127u?128u:p; }
static void snd_next(unsigned n,unsigned type) {
    uint32_t loop=snd_loop_bytes(n);
    snd_next_p(n,type,snd_reg32(n*16u),loop,loop+snd_len_bytes(n),snd_sad(n));
}
/* One mixer step of channel n; returns its scaled output (melonDS Run). */
static int32_t snd_run(unsigned n) {
    uint32_t cnt=snd_reg32(n*16u);
    if(!(cnt&0x80000000u)) return 0;
    unsigned format=(cnt>>29)&3u, type=format;
    if(format==3u) { if(n>=14u) type=4u; else if(n>=8u) type=3u; else return 0; }
    if(type<3u && snd_loop_bytes(n)+snd_len_bytes(n)<16u) return 0;
    SndChannel *c=&snd_ch[n];
    if(c->key_on) { snd_channel_start(n); c->key_on=0; }
    uint32_t reload=snd_reg16(n*16u+8u);
    c->timer+=512u;
    while(c->timer>>16) {
        c->timer=reload+(c->timer-0x10000u);
        snd_next(n,type);
        if(!(snd_regs[n*16u+3u]&0x80u)) break;
    }
    static const unsigned shift[4]={4,3,2,0};
    int32_t vol=(int32_t)(cnt&0x7Fu); if(vol==127) vol=128;
    return c->cur*(1<<shift[(cnt>>8)&3u])*vol;
}
static inline void snd_pan_out(unsigned n,int32_t v,int32_t *l,int32_t *r) {
    unsigned p=snd_pan(n);
    *l+=(int32_t)(((int64_t)v*(int32_t)(128u-p))>>10);
    *r+=(int32_t)(((int64_t)v*(int32_t)p)>>10);
}
static void snd_capture_run(unsigned u,int32_t sample) {
    uint8_t *cnt=&snd_regs[0x108u+u];
    SndCapture *k=&snd_cap[u];
    uint32_t reload=snd_reg16((u?3u:1u)*16u+8u);
    uint32_t len=(uint32_t)snd_reg16(0x114u+u*8u)<<2; if(!len) len=4;
    uint32_t dst=snd_reg32(0x110u+u*8u)&0x07FFFFFCu;
    k->timer+=512u;
    while(k->timer>>16) {
        k->timer=reload+(k->timer-0x10000u);
        if(*cnt&0x08u) { snd_mem_write8(dst+k->pos,(uint8_t)(sample>>8)); k->pos+=1; }
        else { snd_mem_write8(dst+k->pos,(uint8_t)sample); snd_mem_write8(dst+k->pos+1,(uint8_t)(sample>>8)); k->pos+=2; }
        if(k->pos>=len) {
            if(*cnt&0x04u) { *cnt&=0x7Fu; return; }
            k->pos=0;
        }
    }
}
static void snd_mix_one(void) {
    unsigned cnt=snd_reg16(0x100u);
    int32_t left=0,right=0,lo=0,ro=0;
    if(cnt&0x8000u) {
        /* A channel whose start bit is clear returns 0 from snd_run before
           touching any state, and adds 0 to both sides: skip it. */
        unsigned act=0;
        for(unsigned n=0;n<SND_CHANNELS;n++) act|=(unsigned)(snd_regs[n*16u+3u]>>7)<<n;
        int32_t ch[4]={0,0,0,0};
        for(unsigned n=0;n<4;n++) if(act&(1u<<n)) ch[n]=snd_run(n);
        if(act&1u) snd_pan_out(0,ch[0],&left,&right);
        if(act&4u) snd_pan_out(2,ch[2],&left,&right);
        if((act&2u) && !(cnt&0x1000u)) snd_pan_out(1,ch[1],&left,&right);
        if((act&8u) && !(cnt&0x2000u)) snd_pan_out(3,ch[3],&left,&right);
        for(unsigned m=act>>4,n=4;m;m>>=1,n++) if(m&1u) snd_pan_out(n,snd_run(n),&left,&right);
        for(unsigned u=0;u<2;u++) if(snd_regs[0x108u+u]&0x80u) {
            int32_t v=(u?right:left)>>8;
            if(v<-0x8000) v=-0x8000; else if(v>0x7FFF) v=0x7FFF;
            snd_capture_run(u,v);
        }
        int64_t p1l=128-(int64_t)snd_pan(1), p3l=128-(int64_t)snd_pan(3);
        int64_t p1r=(int64_t)snd_pan(1), p3r=(int64_t)snd_pan(3);
        switch(cnt&0x300u) {
        case 0x000u: lo=left; break;
        case 0x100u: lo=(int32_t)((ch[1]*p1l)>>10); break;
        case 0x200u: lo=(int32_t)((ch[3]*p3l)>>10); break;
        default: lo=(int32_t)((ch[1]*p1l)>>10)+(int32_t)((ch[3]*p3l)>>10); break;
        }
        switch(cnt&0xC00u) {
        case 0x000u: ro=right; break;
        case 0x400u: ro=(int32_t)((ch[1]*p1r)>>10); break;
        case 0x800u: ro=(int32_t)((ch[3]*p3r)>>10); break;
        default: ro=(int32_t)((ch[1]*p1r)>>10)+(int32_t)((ch[3]*p3r)>>10); break;
        }
    }
    int32_t master=(int32_t)(cnt&0x7Fu); if(master==127) master=128;
    lo=(int32_t)(((int64_t)lo*master)>>7)>>8;
    ro=(int32_t)(((int64_t)ro*master)>>7)>>8;
    if(lo<-0x8000) lo=-0x8000; else if(lo>0x7FFF) lo=0x7FFF;
    if(ro<-0x8000) ro=-0x8000; else if(ro>0x7FFF) ro=0x7FFF;
    uint32_t w=snd_ring_write;
    if(w-snd_ring_read<SND_RING) {     /* full ring: drop (consumer is late) */
        snd_ring[(w&(SND_RING-1u))*2u]=(int16_t)(lo>>1);   /* melonDS halves too */
        snd_ring[(w&(SND_RING-1u))*2u+1u]=(int16_t)(ro>>1);
        snd_ring_write=w+1u;
    }
    ++snd_samples;
}
#ifdef PROBE_HOST_TEST
static void snd_host_drain(void);
#endif
/* Step 2: the mixer as a PSP loop. snd_mix_steps runs n samples in exactly
   snd_mix_one's order (channels, captures, outputs per sample) but decodes
   every register once per call: within one sound_sync no register changes
   except a channel's start bit (snd_stop) and a one-shot capture's busy bit,
   both checked per sample. */
typedef struct { uint32_t cnt, loop, end, sad, reload; int32_t mul; int64_t pl, pr; unsigned type, on; } SndDec;
static void snd_mix_steps(unsigned steps) {
    SndDec dc[SND_CHANNELS];
    unsigned cnt=snd_reg16(0x100u), act=0;
    static const unsigned shift[4]={4,3,2,0};
    snd_block_steps+=steps;
    if(cnt&0x8000u) for(unsigned n=0;n<SND_CHANNELS;n++) {
        SndDec *d=&dc[n];
        d->cnt=snd_reg32(n*16u);
        if(!(d->cnt&0x80000000u)) continue;
        unsigned format=(d->cnt>>29)&3u; d->type=format;
        if(format==3u) { if(n>=14u) d->type=4u; else if(n>=8u) d->type=3u; else continue; }
        d->loop=snd_loop_bytes(n); d->end=d->loop+snd_len_bytes(n); d->sad=snd_sad(n);
        if(d->type<3u && d->end<16u) continue;
        d->reload=snd_reg16(n*16u+8u);
        int32_t vol=(int32_t)(d->cnt&0x7Fu); if(vol==127) vol=128;
        d->mul=(1<<shift[(d->cnt>>8)&3u])*vol;
        unsigned pan=snd_pan(n); d->pl=(int32_t)(128u-pan); d->pr=(int32_t)pan;
        act|=1u<<n;
    }
    int32_t master=(int32_t)(cnt&0x7Fu); if(master==127) master=128;
    const int64_t p1l=128-(int64_t)snd_pan(1), p3l=128-(int64_t)snd_pan(3);
    const int64_t p1r=(int64_t)snd_pan(1), p3r=(int64_t)snd_pan(3);
    for(unsigned i=0;i<steps;i++) {
        int32_t left=0,right=0,lo=0,ro=0;
        if(cnt&0x8000u) {
            int32_t ch[4]={0,0,0,0};
            for(unsigned m=act,n=0;m;m>>=1,n++) if(m&1u) {
                SndDec *d=&dc[n]; SndChannel *c=&snd_ch[n];
                if(!(snd_regs[n*16u+3u]&0x80u)) { act&=~(1u<<n); continue; } /* stopped earlier */
                if(c->key_on) { snd_channel_start(n); c->key_on=0; }
                c->timer+=512u;
                while(c->timer>>16) {
                    c->timer=d->reload+(c->timer-0x10000u);
                    snd_next_p(n,d->type,d->cnt,d->loop,d->end,d->sad);
                    if(!(snd_regs[n*16u+3u]&0x80u)) break;
                }
                int32_t v=c->cur*d->mul;
                if(n<4u) ch[n]=v;
                if(n==1u && (cnt&0x1000u)) continue;
                if(n==3u && (cnt&0x2000u)) continue;
                left+=(int32_t)(((int64_t)v*d->pl)>>10);
                right+=(int32_t)(((int64_t)v*d->pr)>>10);
            }
            for(unsigned u=0;u<2;u++) if(snd_regs[0x108u+u]&0x80u) {
                int32_t v=(u?right:left)>>8;
                if(v<-0x8000) v=-0x8000; else if(v>0x7FFF) v=0x7FFF;
                snd_capture_run(u,v);
            }
            switch(cnt&0x300u) {
            case 0x000u: lo=left; break;
            case 0x100u: lo=(int32_t)((ch[1]*p1l)>>10); break;
            case 0x200u: lo=(int32_t)((ch[3]*p3l)>>10); break;
            default: lo=(int32_t)((ch[1]*p1l)>>10)+(int32_t)((ch[3]*p3l)>>10); break;
            }
            switch(cnt&0xC00u) {
            case 0x000u: ro=right; break;
            case 0x400u: ro=(int32_t)((ch[1]*p1r)>>10); break;
            case 0x800u: ro=(int32_t)((ch[3]*p3r)>>10); break;
            default: ro=(int32_t)((ch[1]*p1r)>>10)+(int32_t)((ch[3]*p3r)>>10); break;
            }
        }
        lo=(int32_t)(((int64_t)lo*master)>>7)>>8;
        ro=(int32_t)(((int64_t)ro*master)>>7)>>8;
        if(lo<-0x8000) lo=-0x8000; else if(lo>0x7FFF) lo=0x7FFF;
        if(ro<-0x8000) ro=-0x8000; else if(ro>0x7FFF) ro=0x7FFF;
        uint32_t w=snd_ring_write;
        if(w-snd_ring_read<SND_RING) {
            snd_ring[(w&(SND_RING-1u))*2u]=(int16_t)(lo>>1);
            snd_ring[(w&(SND_RING-1u))*2u+1u]=(int16_t)(ro>>1);
            snd_ring_write=w+1u;
        }
        ++snd_samples;
    }
}
/* Bring the sound hardware up to ARM7 time now. */
static void sound_sync(uint64_t now) {
    while(snd_time<=now) {
        uint64_t steps=(now-snd_time)/1024u+1u;
        if(steps>1u) {
            if(steps>4096u) steps=4096u;
#if defined(PROBE_HOST_TEST) && !defined(SND_INSTANCE_ME)
            { uint32_t fill=snd_ring_write-snd_ring_read, room=fill<SND_RING/2u?SND_RING/2u-fill:1u; if(steps>room) steps=room; }
#endif
            snd_mix_steps((unsigned)steps);
            snd_time+=1024u*steps;
        } else {
            snd_mix_one();
            snd_time+=1024u;
        }
#if defined(PROBE_HOST_TEST) && !defined(SND_INSTANCE_ME)
        if(snd_ring_write-snd_ring_read>=SND_RING/2u) snd_host_drain();
#endif
    }
}
#ifndef SND_INSTANCE_ME
static int sound_addr(uint32_t a) { return CurCPU==NDS_ARM7 && a>=0x04000400u && a<0x04000520u; }
#endif
#ifndef SND_INSTANCE_ME
static uint32_t sound_read(uint32_t a) {
#ifdef SND_ME_HOOKS
    if(me_snd_on) me_snd_read_sync(g_runtime_cycles); else
#endif
    sound_sync(g_runtime_cycles);
    unsigned off=(a&~3u)-0x04000400u;
    if(off<0x100u) return (off&15u)==0u ? snd_reg32(off) : 0u; /* SAD/TMR/PNT/LEN write-only */
    if(off==0x100u) return snd_reg32(off)&0xFFFFu;            /* SOUNDCNT */
    if(off==0x104u) return snd_reg32(off)&0x3FFu;             /* SOUNDBIAS */
    if(off==0x108u) return snd_reg32(off)&0xFFFFu;            /* SNDCAP0CNT/1CNT */
    return 0u;
}
#endif
/* The register side of a write, with the mixer already at the write's time. */
static void snd_reg_write(uint32_t a,uint32_t v,unsigned width) {
    ++snd_writes;
    static const uint8_t cnt_mask[4]={0x7F,0x83,0x7F,0xFF};
    for(unsigned i=0;i<width;i++) {
        unsigned off=a+i-0x04000400u;
        if(off>=0x120u) break;
        uint8_t byte=(uint8_t)(v>>(i*8u)), old=snd_regs[off];
        if(off<0x100u && (off&15u)<4u) byte&=cnt_mask[off&3u];
        else if(off==0x101u) byte&=0xBFu;
        else if(off==0x108u || off==0x109u) {
            unsigned u=off-0x108u;
            if((byte&0x80u) && !(old&0x80u)) { snd_cap[u].timer=snd_reg16((u?3u:1u)*16u+8u); snd_cap[u].pos=0; ++snd_capture_starts; }
            if(byte&0x03u) ++snd_capture_unsupported;
            byte&=0x8Fu; if(!(byte&0x80u)) byte&=(uint8_t)~0x01u;
        }
        snd_regs[off]=byte;
        if(off<0x100u && (off&15u)==3u && (byte&0x80u) && !(old&0x80u)) snd_ch[off>>4].key_on=1;
    }
}
#ifndef SND_INSTANCE_ME
static int sound_write(uint32_t a,uint32_t v,unsigned width) {
    if(!sound_addr(a)) return 0;
#ifdef SND_ME_HOOKS
    if(me_snd_on) { me_snd_advance(g_runtime_cycles); snd_reg_write(a,v,width); me_snd_post(a,v,width); return 1; }
#endif
    sound_sync(g_runtime_cycles);
    snd_reg_write(a,v,width);
    return 1;
}
#endif
#ifndef SND_INSTANCE_ME
#ifdef PROBE_HOST_TEST
static void snd_host_close(void);
#endif
static void sound_reset(void) {
#ifdef PROBE_HOST_TEST
    static int registered;
    if(!registered) { registered=1; atexit(snd_host_close); }
#endif
    memset(snd_regs,0,sizeof(snd_regs)); memset(snd_ch,0,sizeof(snd_ch)); memset(snd_cap,0,sizeof(snd_cap));
    snd_time=0; snd_samples=snd_starts=snd_capture_starts=snd_writes=snd_capture_unsupported=0;
    snd_ring_write=snd_ring_read=0;
}
#ifdef PROBE_HOST_TEST
/* M5_SOUND_WAV=path: write the mixer output (16-bit stereo, 32768 Hz). */
static FILE *snd_wav; static uint32_t snd_wav_frames; static int snd_wav_tried;
static void snd_wav_header(void) {
    uint32_t data=snd_wav_frames*4u, rate=32768u, byte_rate=rate*4u;
    uint8_t h[44]={'R','I','F','F',0,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,1,0,2,0,
                   0,0,0,0,0,0,0,0,4,0,16,0,'d','a','t','a',0,0,0,0};
    uint32_t riff=36u+data;
    memcpy(h+4,&riff,4); memcpy(h+24,&rate,4); memcpy(h+28,&byte_rate,4); memcpy(h+40,&data,4);
    fseek(snd_wav,0,SEEK_SET); fwrite(h,1,44,snd_wav); fseek(snd_wav,0,SEEK_END);
}
static void snd_host_drain(void) {
    if(!snd_wav_tried) {
        snd_wav_tried=1;
        const char *p=getenv("M5_SOUND_WAV");
        if(p && (snd_wav=fopen(p,"wb"))) snd_wav_header();
    }
    while(snd_ring_read!=snd_ring_write) {
        if(snd_wav) { fwrite(&snd_ring[(snd_ring_read&(SND_RING-1u))*2u],2,2,snd_wav); ++snd_wav_frames; }
        ++snd_ring_read;
    }
}
static void snd_host_close(void) {
    snd_host_drain();
    if(snd_wav) { snd_wav_header(); fclose(snd_wav); snd_wav=NULL; }
}
#endif
#endif /* !SND_INSTANCE_ME */

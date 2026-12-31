/* DS sound hardware (sound_bus.h): channel timing and busy bit, PCM16 and
   ADPCM decoding, PSG duty, loop, capture to RAM, output scaling and the
   save/load round trip. Expected values follow GBATEK and pinned melonDS. */
#define PROBE_HOST_TEST
#define main startup_main
#include "main.c"
#undef main
static unsigned failures;
static void check(const char *name,int64_t actual,int64_t expected) {
    printf("SOUND_HW %s actual=%lld expected=%lld %s\n",name,(long long)actual,(long long)expected,actual==expected?"PASS":"FAIL");
    failures+=actual!=expected;
}
static void w32(uint32_t a,uint32_t v) { CurCPU=NDS_ARM7; bus_write_u32_slow(a,v); }
static uint32_t r32(uint32_t a) { CurCPU=NDS_ARM7; return bus_read_u32_slow(a); }
static int16_t last_left(void) { return snd_ring[((snd_ring_write-1u)&(SND_RING-1u))*2u]; }
static void steps(unsigned n) { while(n--) snd_mix_one(); }
static void w16ram(uint32_t a,uint16_t v) { ((uint8_t*)ram)[a&0x3FFFFFu]=(uint8_t)v; ((uint8_t*)ram)[(a+1)&0x3FFFFFu]=(uint8_t)(v>>8); }
int main(void) {
    reset_test(); g_runtime_cycles=0;
    for(unsigned i=0;i<8;i++) w16ram(0x02100000u+i*2u,(uint16_t)(1000u*(i+1u)));
    w32(0x04000500u,0x807Fu);                       /* enable, master 127 */
    w32(0x04000404u,0x02100000u);                   /* SAD */
    w32(0x04000408u,0x0000FE00u);                   /* TMR=FE00 (1 sample/step), PNT=0 */
    w32(0x0400040Cu,4u);                            /* LEN 4 words = 8 PCM16 samples */
    w32(0x04000400u,0x80000000u|(1u<<29)|(2u<<27)|(64u<<16)|127u); /* PCM16 one-shot pan 64 vol 127 */
    check("busy-after-start",(int64_t)(r32(0x04000400u)>>31),1);
    steps(2); check("start-delay-silent",last_left(),0);
    steps(1); check("first-sample-scaled",last_left(),250);   /* 1000*128/128*64/128 /2 */
    steps(1); check("second-sample",last_left(),500);
    steps(6); check("still-busy-at-last",(int64_t)(r32(0x04000400u)>>31),1);
    check("last-sample",last_left(),2000);
    steps(1); check("one-shot-clears-busy",(int64_t)(r32(0x04000400u)>>31),0);
    check("silent-after-end",last_left(),0);
    /* Loop: PNT=2 words, LEN=2 words: after 8 samples resume at sample 4. */
    w32(0x04000408u,0x0002FE00u); w32(0x0400040Cu,2u);
    w32(0x04000400u,0x80000000u|(1u<<29)|(1u<<27)|(64u<<16)|127u);
    steps(10); check("loop-last",last_left(),2000);
    steps(1); check("loop-wraps-to-pnt",last_left(),1250);   /* sample 4 = 5000 -> 1250 */
    check("loop-stays-busy",(int64_t)(r32(0x04000400u)>>31),1);
    w32(0x04000400u,0);
    /* Too short (PNT+LEN < 16 bytes): silent and never advances. */
    w32(0x04000408u,0x0000FE00u); w32(0x0400040Cu,3u);
    w32(0x04000400u,0x80000000u|(1u<<29)|(2u<<27)|(64u<<16)|127u);
    steps(20); check("short-sample-silent",last_left(),0);
    check("short-sample-busy",(int64_t)(r32(0x04000400u)>>31),1);
    w32(0x04000400u,0);
    /* ADPCM: header value 0 index 0, data 0x07: +11 (index 8), then nibble 0 at step 16: +2. */
    ((uint8_t*)ram)[0x110000u]=0; ((uint8_t*)ram)[0x110001u]=0; ((uint8_t*)ram)[0x110002u]=0; ((uint8_t*)ram)[0x110003u]=0;
    ((uint8_t*)ram)[0x110004u]=0x07u;
    w32(0x04000414u,0x02110000u); w32(0x04000418u,0x0001FE00u); w32(0x0400041Cu,4u);
    w32(0x04000410u,0x80000000u|(2u<<29)|(2u<<27)|(127u<<16)|127u);
    steps(11); check("adpcm-first",snd_ch[1].cur,11);
    steps(1); check("adpcm-second",snd_ch[1].cur,13);
    w32(0x04000410u,0);
    /* PSG duty 3 on channel 8: high for the last 4 of every 8 steps. */
    w32(0x04000488u,0x0000FE00u);
    w32(0x04000480u,0x80000000u|(3u<<29)|(3u<<24)|(64u<<16)|127u);
    int64_t pattern=0;
    for(unsigned i=0;i<9;i++) { steps(1); pattern=pattern*2+(snd_ch[8].cur>0); }
    check("psg-duty3",pattern,0x1E);  /* pos 0..8: low,low,low,low,high x4,low */
    w32(0x04000480u,0);
    /* Capture 0: mixer left -> RAM as PCM16, 1 word (2 samples), repeating. */
    w32(0x04000404u,0x02100000u); w32(0x04000408u,0x0002FE00u); w32(0x0400040Cu,2u);
    w32(0x04000400u,0x80000000u|(1u<<29)|(1u<<27)|(0u<<16)|127u); /* pan 0: full left */
    w32(0x04000418u,0x0000FE00u);                   /* channel 1 timer = capture 0 rate */
    w32(0x04000510u,0x02120000u); w32(0x04000514u,1u);
    w32(0x04000508u,0x80u);
    steps(4);
    int16_t cap=(int16_t)(((uint8_t*)ram)[0x120000u]|(((uint8_t*)ram)[0x120001u]<<8));
    int16_t cap1=(int16_t)(((uint8_t*)ram)[0x120002u]|(((uint8_t*)ram)[0x120003u]<<8));
    check("capture-writes-mixer",cap1!=0 || cap!=0,1);
    check("capture-value",cap1+cap>0,1);
    check("capture-busy",(int64_t)(r32(0x04000508u)&0x80u),0x80);
    /* Output selector: left = channel 1 only (SOUNDCNT bit 8), ch1 silent -> 0. */
    w32(0x04000500u,0x817Fu); steps(1);
    check("output-select-ch1",last_left(),0);
    w32(0x04000500u,0x807Fu); steps(1);
    check("output-select-mixer",last_left()!=0,1);
    /* Save/load keeps sound state. */
    uint32_t pos=(uint32_t)snd_ch[0].pos, time_lo=(uint32_t)snd_time;
    check("save",state_save("build/test-sound.state"),1);
    w32(0x04000400u,0); snd_ch[0].pos=0; snd_time=0;
    check("load",state_load("build/test-sound.state"),1);
    check("load-busy",(int64_t)(snd_regs[3]>>7),1);
    check("load-pos",(int64_t)(uint32_t)snd_ch[0].pos,pos);
    check("load-time",(int64_t)(uint32_t)snd_time,time_lo);
    remove("build/test-sound.state");
    printf("SOUND_HW %s failures=%u\n",failures?"FAIL":"PASS",failures);
    return failures?1:0;
}

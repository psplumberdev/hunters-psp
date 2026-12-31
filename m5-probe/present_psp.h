#ifndef PROBE_HOST_TEST
#include <pspsdk.h>
#include <unistd.h>
static void psp_me_stop(void);
static int image_exit_callback(int a,int b,void *context) {
    (void)a; (void)b; (void)context;
    psp_me_stop();
    sceKernelExitGame();
    return 0;
}
static int image_callback_thread(SceSize size,void *arg) {
    (void)size; (void)arg;
    int callback=sceKernelCreateCallback("MPH exit",image_exit_callback,NULL);
    if(callback>=0) sceKernelRegisterExitCallback(callback);
    sceKernelSleepThreadCB();
    return 0;
}
static void image_setup_callbacks(void) {
    int thread=sceKernelCreateThread("MPH callbacks",image_callback_thread,0x11,0x1000,0,NULL);
    if(thread<0) {
        report("CALLBACK_THREAD CREATE_FAILED %08X\n",(unsigned)thread);
    } else {
        int result=sceKernelStartThread(thread,0,NULL);
        report("CALLBACK_THREAD START_RESULT %08X\n",(unsigned)result);
    }
}
/* ---- V46 PSP front end ------------------------------------------------
   One DS screen at a time at its native 256x192 (1:1 pixels, no scaling),
   centred on the 480x272 PSP screen; R switches between the upper screen
   and the touch screen. Stylus cursor on the touch screen; input latched
   for a minimum number of DS frames so a quick press is never lost while
   the game runs below full speed. */
#define M5_PANEL_W 256u
#define M5_PANEL_H 192u
#define M5_PANEL_X 112u
#define M5_PANEL_Y 40u
#define M5_MIN_HOLD_FRAMES 8u
static unsigned cursor_x=128u, cursor_y=96u; /* DS touch-screen pixels */
static unsigned psp_view_touch=1u;            /* 1 = touch screen shown */
static unsigned view_hold_until;              /* no present before this DS frame */
static unsigned log_last_checkpoint_us;
static void psp_panel_tables(void) {}
/* POWCNT1 bit 15: 1 = engine A on the upper screen. */
static unsigned psp_top_engine(void) { return (rendered_power&0x8000u)?0u:1u; }
static void psp_draw_panel(volatile uint32_t *frame,unsigned engine,unsigned x0,int cursor) {
    const uint16_t *src=rendered_screen[engine];
    for(unsigned y=0;y<M5_PANEL_H;y++) {
        const uint16_t *row=src+y*256u;
        volatile uint32_t *dst=frame+(M5_PANEL_Y+y)*512u+x0;
        for(unsigned x=0;x<M5_PANEL_W;x++) dst[x]=render_rgb888(row[x]);
    }
    if(!cursor) return;
    /* Crosshair, inverted so it shows on any background. */
    int cx=(int)cursor_x, cy=(int)cursor_y;
    for(int d=-5;d<=5;d++) {
        if(d>-2 && d<2) continue;
        int px=cx+d, py=cy+d;
        if(px>=0 && px<(int)M5_PANEL_W) frame[(M5_PANEL_Y+cy)*512u+x0+px]^=0x00FFFFFFu;
        if(py>=0 && py<(int)M5_PANEL_H) frame[(M5_PANEL_Y+py)*512u+x0+cx]^=0x00FFFFFFu;
    }
}
/* V48 look control. Once per DS frame: while the stick is pushed the stylus
   is held and moved by the stick; near the edge of the touch screen it is
   lifted for two DS frames and put down again at the centre (lifting and
   touching again does not turn the view). */
#define M5_LOOK_DEAD 28
#define M5_LOOK_SPEED 7   /* touch pixels per DS frame at full push */
static unsigned look_down, look_x=128u, look_y=96u, look_gap, look_frame;
static void psp_look_step(unsigned lx,unsigned ly) {
    if(look_frame==display_frames) return;
    unsigned steps=display_frames-look_frame; look_frame=display_frames;
    if(steps>4u) steps=4u;
    int ax=(int)lx-128, ay=(int)ly-128;
    int dx=ax>M5_LOOK_DEAD?ax-M5_LOOK_DEAD:ax<-M5_LOOK_DEAD?ax+M5_LOOK_DEAD:0;
    int dy=ay>M5_LOOK_DEAD?ay-M5_LOOK_DEAD:ay<-M5_LOOK_DEAD?ay+M5_LOOK_DEAD:0;
    if(!dx && !dy) { look_down=0; look_gap=0; return; }
    if(look_gap) { --look_gap; look_down=0; return; }
    if(!look_down) { look_down=1; look_x=128u; look_y=96u; return; }
    int full=128-M5_LOOK_DEAD;
    int nx=(int)look_x+dx*M5_LOOK_SPEED*(int)steps/full, ny=(int)look_y+dy*M5_LOOK_SPEED*(int)steps/full;
    if(nx<16 || nx>239 || ny<16 || ny>175) { look_down=0; look_gap=2u; return; }
    look_x=(unsigned)nx; look_y=(unsigned)ny;
}
/* V48 full-screen present (default with the GE): the GE scales the composed
   DS screen to 362x272 (PSP screen height, 4:3, smoothed) and, on the 3D
   screen, shows the 3D from its own 362x272 frame wherever the composed
   pixel is plain 3D (render_mark_3d). Two small raw GE lists, each ending
   in a fence pixel the GE writes when done; a present is skipped while the
   GE still has the previous use of the same list (it is behind a 3D frame). */
static int psp_full=1;
#define M5_FULL_W 362
#define M5_FULL_H 272
#define M5_FULL_X 59
#ifdef M5_GE3D
static uint32_t __attribute__((aligned(64))) psp_plist[2][512];
static unsigned psp_plist_n, psp_plist_used[2], psp_present_skipped;
typedef struct { uint16_t u, v; int16_t x, y, z; } PspTexVert;
typedef struct { uint32_t color; int16_t x, y, z, pad; } PspColVert;
/* V64: the 3D list is no longer waited for at the VBlank, so a present can
   still sit in the GE queue behind it when the next frame's 2D buffers
   (rendered_screen, render_ge2d_over/under) are rewritten: wait for the
   presents first (render_snapshot). Usually long done by then. */
static void psp_present_idle(void) {
    if(ge3d_sync_publish) return; /* old mode: the GE is idle at the VBlank */
    for(unsigned s=0;s<2u;s++) if(psp_plist_used[s]) ge3d_fence_wait(s);
}
static int psp_ge_present(unsigned engine,int cursor) {
    volatile uint32_t *fence=(volatile uint32_t*)(0x44000000u+GE3D_FENCE);
    unsigned slot=psp_plist_n&1u;
    if(psp_plist_used[slot] && (fence[slot]&0xFFFFFFu)!=0xFFFFFFu) { ++psp_present_skipped; return 0; }
    if(!psp_plist_used[0] && !psp_plist_used[1]) sceKernelDcacheWritebackInvalidateRange(psp_plist,sizeof(psp_plist));
    ++psp_plist_n; psp_plist_used[slot]=1; fence[slot]=0;
    uint32_t *l=(uint32_t*)((uintptr_t)psp_plist[slot]|0x40000000u);
    unsigned char *vbuf=(unsigned char*)(l+256), *vp=vbuf; /* vertices in the second half */
    unsigned n=0;
#define PC(cmd,arg) (l[n++]=((uint32_t)(cmd)<<24)|((uint32_t)(arg)&0xFFFFFFu))
#define PDRAW(prim,vtype,count,ptr) do { uintptr_t a_=(uintptr_t)(ptr)&0x1FFFFFFFu; PC(0x10,(a_>>8)&0x0F0000u); PC(0x12,vtype); PC(0x01,a_&0xFFFFFFu); PC(0x04,((prim)<<16)|(count)); } while(0)
    const unsigned VT_TEX=2u|(2u<<7)|(1u<<23), VT_COL=(7u<<2)|(2u<<7)|(1u<<23);
    sceKernelDcacheWritebackRange(rendered_screen[engine],sizeof(rendered_screen[0]));
    PC(0x9C,0); PC(0x9D,512); PC(0xD2,3);
    PC(0x15,0); PC(0x16,(271u<<10)|479u); PC(0xD4,0); PC(0xD5,(271u<<10)|479u);
    PC(0x23,0); PC(0x24,0); PC(0x21,0); PC(0xE7,1); PC(0xE8,0); PC(0xE9,0);
    PC(0x1E,1); PC(0xC2,0); PC(0xC7,(1u<<8)|1u); PC(0xC9,(1u<<8)|3u); /* REPLACE, RGBA */
    int have3d=render_marked[engine] && engine==0u && ge3d_shown_valid;
    if(have3d && render_ge2d_frame) {
        /* Step 3: below-3D colour, then the 3D frame where it has pixels
           (alpha byte bit 7 marks none), then the premultiplied 2D overlay. */
        sceKernelDcacheWritebackRange(render_ge2d_over,sizeof(render_ge2d_over));
        if(render_ge2d_under_uniform) {
            uint16_t c=render_ge2d_under[0];
            unsigned r=c&31u, g=(c>>5)&31u, b=(c>>10)&31u;
            PspColVert *v=(PspColVert*)vp; vp+=2*sizeof(PspColVert);
            v[0].color=v[1].color=0xFF000000u|(((b<<3)|(b>>2))<<16)|(((g<<3)|(g>>2))<<8)|((r<<3)|(r>>2));
            v[0].x=M5_FULL_X; v[0].y=0; v[0].z=0; v[0].pad=0;
            v[1].x=M5_FULL_X+M5_FULL_W; v[1].y=M5_FULL_H; v[1].z=0; v[1].pad=0;
            PC(0x1E,0); PDRAW(6u,VT_COL,2u,v); PC(0x1E,1);
        } else {
            sceKernelDcacheWritebackRange(render_ge2d_under,sizeof(render_ge2d_under));
            uintptr_t t=(uintptr_t)render_ge2d_under&0x1FFFFFFFu;
            PC(0xC3,1); PC(0xA0,t&0xFFFFFFu); PC(0xA8,((t>>8)&0x0F0000u)|256u); PC(0xB8,(8u<<8)|8u);
            PC(0xC6,(1u<<8)|1u); PC(0x22,0); PC(0xCB,0);
            for(int x=0;x<256;x+=32) {
                PspTexVert *v=(PspTexVert*)vp; vp+=2*sizeof(PspTexVert);
                v[0].u=(uint16_t)x; v[0].v=0; v[0].x=(int16_t)(M5_FULL_X+x*M5_FULL_W/256); v[0].y=0; v[0].z=0;
                v[1].u=(uint16_t)(x+32); v[1].v=192; v[1].x=(int16_t)(M5_FULL_X+(x+32)*M5_FULL_W/256); v[1].y=M5_FULL_H; v[1].z=0;
                PDRAW(6u,VT_TEX,2u,v);
            }
        }
        uintptr_t t=0x04000000u+(ge3d_shown_buf?GE3D_FB1:GE3D_FB0);
        PC(0xC3,3); PC(0xA0,t&0xFFFFFFu); PC(0xA8,((t>>8)&0x0F0000u)|512u); PC(0xB8,(9u<<8)|9u);
        PC(0xC6,0); PC(0x22,1); PC(0xDB,4u|(0x80u<<8)|(0xFFu<<16)); PC(0xCB,0);
        for(int x=0;x<M5_FULL_W;x+=64) {
            int w=M5_FULL_W-x<64?M5_FULL_W-x:64;
            PspTexVert *v=(PspTexVert*)vp; vp+=2*sizeof(PspTexVert);
            v[0].u=(uint16_t)x; v[0].v=0; v[0].x=(int16_t)(M5_FULL_X+x); v[0].y=0; v[0].z=0;
            v[1].u=(uint16_t)(x+w); v[1].v=M5_FULL_H; v[1].x=(int16_t)(M5_FULL_X+x+w); v[1].y=M5_FULL_H; v[1].z=0;
            PDRAW(6u,VT_TEX,2u,v);
        }
        PC(0x22,0);
        t=(uintptr_t)render_ge2d_over&0x1FFFFFFFu;
        PC(0xC3,3); PC(0xA0,t&0xFFFFFFu); PC(0xA8,((t>>8)&0x0F0000u)|256u); PC(0xB8,(8u<<8)|8u);
        PC(0xC6,(1u<<8)|1u); PC(0xCB,0);
        PC(0xE0,0xFFFFFFu); PC(0xDF,10u|(3u<<4)); PC(0x21,1); /* FIX(1) + ONE_MINUS_SRC_ALPHA */
        for(int x=0;x<256;x+=32) {
            PspTexVert *v=(PspTexVert*)vp; vp+=2*sizeof(PspTexVert);
            v[0].u=(uint16_t)x; v[0].v=0; v[0].x=(int16_t)(M5_FULL_X+x*M5_FULL_W/256); v[0].y=0; v[0].z=0;
            v[1].u=(uint16_t)(x+32); v[1].v=192; v[1].x=(int16_t)(M5_FULL_X+(x+32)*M5_FULL_W/256); v[1].y=M5_FULL_H; v[1].z=0;
            PDRAW(6u,VT_TEX,2u,v);
        }
        PC(0x21,0);
    } else {
    if(have3d) {
        uintptr_t t=0x04000000u+(ge3d_shown_buf?GE3D_FB1:GE3D_FB0);
        PC(0xC3,3); PC(0xA0,t&0xFFFFFFu); PC(0xA8,((t>>8)&0x0F0000u)|512u); PC(0xB8,(9u<<8)|9u);
        PC(0xC6,0); PC(0x22,0); PC(0xCB,0);
        for(int x=0;x<M5_FULL_W;x+=64) {
            int w=M5_FULL_W-x<64?M5_FULL_W-x:64;
            PspTexVert *v=(PspTexVert*)vp; vp+=2*sizeof(PspTexVert);
            v[0].u=(uint16_t)x; v[0].v=0; v[0].x=(int16_t)(M5_FULL_X+x); v[0].y=0; v[0].z=0;
            v[1].u=(uint16_t)(x+w); v[1].v=M5_FULL_H; v[1].x=(int16_t)(M5_FULL_X+x+w); v[1].y=M5_FULL_H; v[1].z=0;
            PDRAW(6u,VT_TEX,2u,v);
        }
    }
    {
        uintptr_t t=(uintptr_t)rendered_screen[engine]&0x1FFFFFFFu;
        PC(0xC3,1); PC(0xA0,t&0xFFFFFFu); PC(0xA8,((t>>8)&0x0F0000u)|256u); PC(0xB8,(8u<<8)|8u);
        PC(0xC6,(1u<<8)|1u);
        if(have3d) { PC(0x22,1); PC(0xDB,6u|(0x7Fu<<8)|(0xFFu<<16)); } else PC(0x22,0);
        PC(0xCB,0);
        for(int x=0;x<256;x+=32) {
            PspTexVert *v=(PspTexVert*)vp; vp+=2*sizeof(PspTexVert);
            v[0].u=(uint16_t)x; v[0].v=0; v[0].x=(int16_t)(M5_FULL_X+x*M5_FULL_W/256); v[0].y=0; v[0].z=0;
            v[1].u=(uint16_t)(x+32); v[1].v=192; v[1].x=(int16_t)(M5_FULL_X+(x+32)*M5_FULL_W/256); v[1].y=M5_FULL_H; v[1].z=0;
            PDRAW(6u,VT_TEX,2u,v);
        }
    }
    } /* not a step-3 GE compose */
    PC(0x1E,0); PC(0x22,0);
    if(cursor) {
        int cx=M5_FULL_X+(int)cursor_x*M5_FULL_W/256, cy=(int)cursor_y*M5_FULL_H/192;
        static const int8_t bars[4][4]={{-8,-1,-2,2},{3,-1,9,2},{-1,-8,2,-2},{-1,3,2,9}}; /* x0,y0,x1,y1 */
        for(unsigned pass=0;pass<2;pass++) for(unsigned b=0;b<4;b++) {
            PspColVert *v=(PspColVert*)vp; vp+=2*sizeof(PspColVert);
            int g=pass?0:1; /* outline first */
            v[0].color=v[1].color=pass?0xFFFFFFFFu:0xFF000000u;
            v[0].x=(int16_t)(cx+bars[b][0]-g); v[0].y=(int16_t)(cy+bars[b][1]-g); v[0].z=0; v[0].pad=0;
            v[1].x=(int16_t)(cx+bars[b][2]+g); v[1].y=(int16_t)(cy+bars[b][3]+g); v[1].z=0; v[1].pad=0;
            PDRAW(6u,VT_COL,2u,v);
        }
    }
    /* Fence: one white pixel in a small buffer after everything above. */
    PC(0x9C,GE3D_FENCE); PC(0x9D,64); PC(0x15,0); PC(0x16,0x3FFu&1u); PC(0xD4,0); PC(0xD5,1u);
    {
        PspColVert *v=(PspColVert*)vp; vp+=2*sizeof(PspColVert);
        v[0].color=v[1].color=0xFFFFFFFFu;
        v[0].x=(int16_t)slot; v[0].y=0; v[0].z=0; v[0].pad=0; v[1].x=(int16_t)(slot+1u); v[1].y=1; v[1].z=0; v[1].pad=0;
        PDRAW(6u,VT_COL,2u,v);
    }
    PC(0xE7,0); PC(0xC6,0);
    PC(0x0F,0); PC(0x0C,0);
#undef PDRAW
#undef PC
    int q=sceGeListEnQueue(l,NULL,-1,NULL);
    if(psp_plist_n<=3u || q<0) report("PSP_PRESENT n=%u q=%08X words=%u fence=%08X,%08X\n",psp_plist_n,(unsigned)q,n,fence[0],fence[1]);
    if(q<0) { psp_plist_used[slot]=0; return q; }
    return 0;
}
#endif
static int image_present_mode;
static int image_present(void) {
    volatile uint32_t *frame=(volatile uint32_t*)0x44000000u;
    if(!image_present_mode) {
        int result=sceDisplaySetMode(0,480,272);
        if(result<0) return result;
        for(unsigned i=0;i<512u*272u;i++) frame[i]=0;
        result=sceDisplaySetFrameBuf((void*)frame,512,PSP_DISPLAY_PIXEL_FORMAT_8888,PSP_DISPLAY_SETBUF_NEXTFRAME);
        if(result<0) return result;
        image_present_mode=1;
    }
    unsigned engine=psp_top_engine()^psp_view_touch;
#ifdef M5_GE3D
    if(psp_full) return psp_ge_present(engine,(int)psp_view_touch);
#endif
    psp_draw_panel(frame,engine,M5_PANEL_X,(int)psp_view_touch);
    return 0;
}
static void psp_status_line(const char *text) {
    pspDebugScreenSetXY(0,1);
    pspDebugScreenPrintf("%-60s",text);
}
/* Make the log survive a crash or power-off: a FAT file that is never
   closed keeps its old directory size, so close and reopen in append mode. */
static void log_checkpoint(void) {
    if(!log_file) return;
    fclose(log_file);
    log_file=fopen("mph_m5.log","a");
    log_last_checkpoint_us=(unsigned)(benchmark_time_us()/1000000ull);
}
static int psp_file_exists(const char *path) {
    FILE *f=fopen(path,"rb"); if(!f) return 0; fclose(f); return 1;
}
/* Start menu: resume points made on the PC skip the known start-up. */
/* ---- V43 sound output -------------------------------------------------
   The DS mixer (sound_bus.h) fills snd_ring at ~32768 Hz of guest time; this
   thread plays it at the PSP's 44100 Hz. While the game runs below full
   speed the ring runs dry and the gaps are played as silence: the pitch
   stays right, the sound comes in bursts. A block starts only when a whole
   block is buffered, so bursts are not chopped into single samples. */
#include <pspaudio.h>
#define PSP_AUDIO_BLOCK 1024
static int psp_sound_enabled=1, psp_audio_channel=-1;
static int psp_ge3d_wanted=1; /* 3D on the PSP GE (else the CPU renderer) */
static volatile uint32_t psp_audio_blocks, psp_audio_silent;
static int16_t psp_audio_buf[2][PSP_AUDIO_BLOCK*2];
/* ---- V59 Media Engine (me_sound.h) ----------------------------------
   mediaengine.prx (next to EBOOT.PBP) boots the ME at a loop that runs the
   function its me_struct names: here me_snd_main, which never returns while
   the game runs. Fast mode only; me=0 in autotest.txt or a missing module
   keeps the mixer on the main CPU. */
struct psp_me_struct {
    int start, done;
    int (*func)(int);
    int param, result, precache_len;
    void *precache_addr;
    int postcache_len;
    void *postcache_addr;
    unsigned int signals;
    int init;
};
extern int InitME(volatile struct psp_me_struct *mei);
extern void KillME(volatile struct psp_me_struct *mei);
static volatile struct psp_me_struct *psp_mei;
static int psp_me_wanted=1, psp_me_state; /* 1 running, <0 failed */
static void psp_me_start(void) {
    if(!psp_me_wanted || !m5_fast || !psp_sound_enabled) { report("ME_SOUND OFF\n"); return; }
    char path[320];
    if(!getcwd(path,sizeof(path)-32)) strcpy(path,"ms0:/PSP/GAME/MPH");
    strcat(path,"/mediaengine.prx");
    SceUID mod=pspSdkLoadStartModule(path,PSP_MEMORY_PARTITION_KERNEL);
    if(mod<0) { report("ME_SOUND LOAD_FAILED %08X %s\n",(unsigned)mod,path); psp_me_state=-1; return; }
    void *block=memalign(64,(sizeof(struct psp_me_struct)+63u)&~63u);
    if(!block) { report("ME_SOUND NO_MEMORY\n"); psp_me_state=-2; return; }
    sceKernelDcacheWritebackInvalidateRange(block,(sizeof(struct psp_me_struct)+63u)&~63u);
    psp_mei=(volatile struct psp_me_struct *)ME_UNCACHED(block);
    if(InitME(psp_mei)!=0) { report("ME_SOUND INIT_FAILED\n"); psp_me_state=-3; return; }
    if(!me_snd_alloc()) { report("ME_SOUND NO_MEMORY\n"); psp_me_state=-2; return; }
    me_snd_seed();
    me_snd_last_sync=me_snd_last_wb=snd_time;
    sceKernelDcacheWritebackInvalidateAll();
    psp_mei->done=0; psp_mei->func=me_snd_main; psp_mei->param=0; psp_mei->result=0;
    psp_mei->precache_len=0; psp_mei->postcache_len=0; psp_mei->signals=0;
    psp_mei->start=1;
    for(int i=0;i<200 && !me_sh->alive;i++) sceKernelDelayThread(1000);
    if(!me_sh->alive) { report("ME_SOUND NO_START\n"); KillME(psp_mei); psp_me_state=-4; return; }
    me_snd_on=1; psp_me_state=1;
    report("ME_SOUND ON module=%08X\n",(unsigned)mod);
}
static void psp_me_stop(void) {
    if(psp_me_state!=1) return;
    me_sh->quit=1;
    for(int i=0;i<100 && me_sh->alive;i++) sceKernelDelayThread(1000);
    KillME(psp_mei); psp_me_state=0;
}
static int psp_audio_thread(SceSize size,void *arg) {
    (void)size; (void)arg;
    /* 32768/44100 in 16.16: source frames consumed per output frame. */
    const uint32_t step=(uint32_t)((32768ull<<16)/44100u);
    const uint32_t need=(uint32_t)(((uint64_t)step*PSP_AUDIO_BLOCK)>>16)+2u;
    uint32_t frac=0; unsigned which=0;
    for(;;) {
        int16_t *out=psp_audio_buf[which]; which^=1u;
        /* The ME's ring (uncached) or the main CPU's. */
        const int16_t *ring=me_snd_on?me_ring:snd_ring;
        volatile uint32_t *wp=me_snd_on?&me_sh->ring_write:&snd_ring_write;
        volatile uint32_t *rp=me_snd_on?&me_sh->ring_read:&snd_ring_read;
        uint32_t avail=*wp-*rp;
        if(avail<need) {
            memset(out,0,sizeof(psp_audio_buf[0])); ++psp_audio_silent;
        } else {
            uint32_t r=*rp;
            for(unsigned i=0;i<PSP_AUDIO_BLOCK;i++) {
                const int16_t *src=&ring[((r+(frac>>16))&(SND_RING-1u))*2u];
                out[i*2]=src[0]; out[i*2+1]=src[1];
                frac+=step;
            }
            *rp=r+(frac>>16); frac&=0xFFFFu;
        }
        sceAudioOutputBlocking(psp_audio_channel,PSP_AUDIO_VOLUME_MAX,out);
        ++psp_audio_blocks;
    }
    return 0;
}
static void psp_audio_start(void) {
    if(!psp_sound_enabled) { report("SOUND_OUTPUT OFF\n"); return; }
    psp_audio_channel=sceAudioChReserve(PSP_AUDIO_NEXT_CHANNEL,PSP_AUDIO_BLOCK,PSP_AUDIO_FORMAT_STEREO);
    if(psp_audio_channel<0) { report("SOUND_OUTPUT RESERVE_FAILED %08X\n",(unsigned)psp_audio_channel); return; }
    snd_ring_read=snd_ring_write;      /* drop anything mixed before play */
    int thread=sceKernelCreateThread("MPH audio",psp_audio_thread,0x12,0x4000,0,NULL);
    int result=thread<0?thread:sceKernelStartThread(thread,0,NULL);
    report("SOUND_OUTPUT ON channel=%d thread=%08X rate=44100 source=32768\n",psp_audio_channel,(unsigned)result);
}
/* Unattended test mode (for a PSP emulator on the build machine, which has
   no buttons): autotest.txt next to EBOOT.PBP, one line, e.g.
     menu ge=1 view=-1 until=1620 dump=1606,1610,1615
   picks the resume point and renderer, saves both screens to
   autotest-NNNNN.ppm at those DS frames, and exits at "until". */
static int autotest_on, autotest_view=-1;
static unsigned autotest_look; /* from this DS frame: stick held right (look test) */
static unsigned autotest_fire_from, autotest_fire_to; /* fire=F-T: hold L (DS L: fire / bomb) */
static unsigned autotest_walk_from, autotest_walk_to, autotest_walk_btn; /* walk=F-T[:t|x|s|o]: hold a face button */
static unsigned autotest_until, autotest_dump[16], autotest_ndump, autotest_done;
static unsigned autotest_every, autotest_every_last; /* dumpevery=N: the PSP screen every N frames after the first dump */
static char autotest_touch_script[256]; /* touch=from-to:x/y,... as the host's M5_HOST_INPUT T entries */
static int autotest_touch(unsigned frame,unsigned *x,unsigned *y) {
    for(const char *p=autotest_touch_script;*p;) {
        char *end; unsigned long from=strtoul(p,&end,10), to=from;
        if(*end=='-') to=strtoul(end+1,&end,10);
        unsigned tx=0, ty=0;
        if(*end==':') { tx=(unsigned)strtoul(end+1,&end,10); if(*end=='/') ty=(unsigned)strtoul(end+1,&end,10); }
        if(frame>=from && frame<=to) { *x=tx; *y=ty; return 1; }
        p=strchr(end,','); if(!p) break; ++p;
    }
    return 0;
}
static const char *autotest_start(void) {
    FILE *f=fopen("autotest.txt","r");
    if(!f) return NULL;
    char line[256]={0}; fgets(line,sizeof(line),f); fclose(f);
    autotest_on=1;
    const char *p;
    if((p=strstr(line,"ge="))) psp_ge3d_wanted=atoi(p+3);
    if((p=strstr(line,"view="))) autotest_view=atoi(p+5);
    if((p=strstr(line,"fast="))) m5_fast=atoi(p+5);
    if((p=strstr(line,"full="))) psp_full=atoi(p+5);
    if((p=strstr(line,"look="))) autotest_look=(unsigned)atoi(p+5);
    if((p=strstr(line,"dumpevery="))) autotest_every=(unsigned)atoi(p+10);
#ifdef M5_GE3D
    if((p=strstr(line,"xf="))) gx3d_ge_xf=(unsigned)atoi(p+3);
    if((p=strstr(line,"xfflip="))) ge3d_xf_flip=(unsigned)atoi(p+7);
    if((p=strstr(line,"gesync="))) ge3d_sync_publish=(unsigned)atoi(p+7);   /* V64: 1 = wait at publish (old) */
    if((p=strstr(line,"texlinear="))) ge3d_tex_linear=(unsigned)atoi(p+10); /* V64: 1 = smooth textures (old) */
    if((p=strstr(line,"swizzle="))) ge3d_swizzle=(unsigned)atoi(p+8);      /* V64: 0 = linear texture layout (old) */
#endif
    if((p=strstr(line,"fire="))) { char *e; autotest_fire_from=(unsigned)strtoul(p+5,&e,10); autotest_fire_to=*e=='-'?(unsigned)strtoul(e+1,&e,10):autotest_fire_from; }
    if((p=strstr(line,"walk="))) { char *e; autotest_walk_from=(unsigned)strtoul(p+5,&e,10); autotest_walk_to=autotest_walk_from;
        if(*e=='-') autotest_walk_to=(unsigned)strtoul(e+1,&e,10);
        autotest_walk_btn=PSP_CTRL_TRIANGLE;
        if(*e==':') autotest_walk_btn=e[1]=='x'?PSP_CTRL_CROSS:e[1]=='s'?PSP_CTRL_SQUARE:e[1]=='o'?PSP_CTRL_CIRCLE:PSP_CTRL_TRIANGLE; }
    if((p=strstr(line,"msrexact="))) m5_msr_exact=atoi(p+9);
    if((p=strstr(line," me="))) psp_me_wanted=atoi(p+4);
    if((p=strstr(line,"longslice="))) m5_long_slice=(unsigned)atoi(p+10);
    if((p=strstr(line,"hblank="))) m5_hblank_stride=(unsigned)atoi(p+7);
    else if((p=strstr(line,"slice="))) m5_fast_slice=(unsigned)atoi(p+6);
    if((p=strstr(line,"until="))) autotest_until=(unsigned)atoi(p+6);
    if((p=strstr(line,"touch="))) { size_t n=strcspn(p+6," \r\n"); if(n>=sizeof(autotest_touch_script)) n=sizeof(autotest_touch_script)-1; memcpy(autotest_touch_script,p+6,n); autotest_touch_script[n]=0; }
    if((p=strstr(line,"dump="))) {
        p+=5;
        while(*p && autotest_ndump<16u) {
            autotest_dump[autotest_ndump++]=(unsigned)strtoul(p,(char**)&p,10);
            if(*p!=',') break;
            ++p;
        }
    }
    psp_sound_enabled=0;   /* sound=1: keep it (an emulator test of the output and the ME) */
    if((p=strstr(line," sound="))) psp_sound_enabled=atoi(p+7);
    report("AUTOTEST %s",line);
    if(strncmp(line,"level",5)==0) return "data/level.state"; /* test-only gameplay start */
    return strncmp(line,"title",5)==0?"data/title.state":"data/menu.state";
}
static unsigned autotest_t0, autotest_f0;
static void autotest_frame(void) {
    present_interval=1;
#ifdef M5_GE3D
    if(autotest_every && psp_full && autotest_ndump && display_frames>autotest_dump[0] && display_frames!=autotest_every_last &&
       !((display_frames-autotest_dump[0])%autotest_every)) {
        autotest_every_last=display_frames;
        image_present(); sceGeDrawSync(0);
        char pf[48]; snprintf(pf,sizeof(pf),"autotest-psp-%05u.ppm",display_frames);
        FILE *f=fopen(pf,"wb");
        if(f) {
            fprintf(f,"P6\n480 272\n255\n");
            const volatile uint32_t *fb=(const volatile uint32_t*)0x44000000u;
            static unsigned char row[480*3];
            for(unsigned y=0;y<272u;y++) { for(unsigned x=0;x<480u;x++) { uint32_t c=fb[y*512u+x]; row[x*3]=(unsigned char)c; row[x*3+1]=(unsigned char)(c>>8); row[x*3+2]=(unsigned char)(c>>16); } fwrite(row,1,sizeof(row),f); }
            fclose(f);
        }
    }
#endif
    for(unsigned i=0;i<autotest_ndump;i++) if(!(autotest_done&(1u<<i)) && display_frames>=autotest_dump[i]) {
        autotest_done|=1u<<i;
#ifdef M5_GE3D
        gx3d_ge_readback(); /* dump frames only: the report below reads the 3D frame */
#endif
        char path[48]; snprintf(path,sizeof(path),"autotest-%05u.ppm",display_frames);
        /* The screens as composed at VBlank (render_frame_compose); with
           view=-1 both are composed. Recomposing here would pair the next
           frame's 3D with this frame's 2D. */
        render_dump(path);
#ifdef M5_GE3D
        if(psp_full) { /* the PSP screen itself, as shown */
            image_present(); sceGeDrawSync(0);
            char pf[48]; snprintf(pf,sizeof(pf),"autotest-psp-%05u.ppm",display_frames);
            FILE *f=fopen(pf,"wb");
            if(f) {
                fprintf(f,"P6\n480 272\n255\n");
                const volatile uint32_t *fb=(const volatile uint32_t*)0x44000000u;
                static unsigned char row[480*3];
                for(unsigned y=0;y<272u;y++) { for(unsigned x=0;x<480u;x++) { uint32_t c=fb[y*512u+x]; row[x*3]=(unsigned char)c; row[x*3+1]=(unsigned char)(c>>8); row[x*3+2]=(unsigned char)(c>>16); } fwrite(row,1,sizeof(row),f); }
                fclose(f);
            }
            report("AUTOTEST_PSPFB %s skipped=%u\n",pf,psp_present_skipped);
        }
        { unsigned covered=0, colored=0; for(unsigned i=0;i<256u*192u;i++) { covered+=!!(gx3d_displayed[i]&0x8000u); colored+=!!(gx3d_displayed[i]&0x7FFFu); }
          report("AUTOTEST_GE on=%u frames=%u tris=%u covered=%u colored=%u tex_converted=%u tex_hits=%u overflow=%u qid=%d state=%u tex_kb=%u alloc_fail=%u\n",gx3d_ge_on,ge3d_frames,ge3d_tris,covered,colored,ge3d_tex_converted,ge3d_tex_hits,ge3d_list_overflow,ge3d_pending_qid,ge3d_pending_state,ge3d_tex_bytes/1024u,ge3d_tex_alloc_fail); }
#endif
        { static const uint16_t pts[][2]={{5,5},{20,100},{128,180},{250,20},{128,96}};
          for(unsigned k=0;k<5;k++) { unsigned i=pts[k][1]*256u+pts[k][0];
            report("AUTOTEST_3D x=%u y=%u px=%04X a=%u\n",pts[k][0],pts[k][1],gx3d_displayed[i],gx3d_displayed_alpha[i]); } }
        { char p3[48]; snprintf(p3,sizeof(p3),"autotest3d-%05u.bin",display_frames);
          SceUID fd=sceIoOpen(p3,PSP_O_WRONLY|PSP_O_CREAT|PSP_O_TRUNC,0777);
          if(fd>=0) { sceIoWrite(fd,gx3d_displayed,sizeof(gx3d_displayed)); sceIoWrite(fd,gx3d_displayed_alpha,sizeof(gx3d_displayed_alpha)); sceIoClose(fd); } }
        report("AUTOTEST_3DSTAT id_rejected=%u alpha_rejected=%u\n",gx3d_id_rejected,gx3d_alpha_rejected);
        for(unsigned e=0;e<2;e++)
            report("AUTOTEST_LAYERS engine=%u cnt=%08X layers=%u,%u,%u,%u,%u unsupported=%X power=%04X\n",e,(unsigned)render_reg32(e,0),
                   render_layer_pixels[e][0],render_layer_pixels[e][1],render_layer_pixels[e][2],render_layer_pixels[e][3],render_obj_pixels[e],render_unsupported[e],rendered_power);
        report("AUTOTEST_DUMP %s\n",path);
        /* Time from the last dump to "until": DS frames per PSP second. */
        autotest_t0=sceKernelGetSystemTimeLow(); autotest_f0=display_frames;
    }
    if(autotest_until && display_frames>=autotest_until) {
        unsigned us=sceKernelGetSystemTimeLow()-autotest_t0, n=display_frames-autotest_f0;
        report("AUTOTEST_DONE frame=%u timed_frames=%u us=%u us_per_frame=%u cpu_mhz=%d\n",display_frames,n,us,n?us/n:0,scePowerGetCpuClockFrequency());
        log_checkpoint();
        psp_me_stop(); sceKernelExitGame();
    }
}
static const char *psp_choose_start(void) {
    static const char *title="data/title.state", *menu="data/menu.state", *level="data/level.state";
    { const char *a=autotest_start(); if(a) return a; }
    int have_title=psp_file_exists(title), have_menu=psp_file_exists(menu), have_level=psp_file_exists(level);
    report("RESUME_POINTS title=%u menu=%u level=%u\n",have_title,have_menu,have_level);
    if(!have_title && !have_menu) return NULL;
    pspDebugScreenPrintf("\nChoose start:\n");
    if(have_title) pspDebugScreenPrintf("  X        title screen (TOUCH TO START)\n");
    if(have_menu)  pspDebugScreenPrintf("  CIRCLE   main menu\n");
    if(have_level) pspDebugScreenPrintf("  R        first room (gameplay test)\n");
    pspDebugScreenPrintf("  TRIANGLE full cold boot (slow, over an hour)\n");
    pspDebugScreenPrintf("  SQUARE   sound on/off\n");
    pspDebugScreenPrintf("  DOWN+L   timing: FAST (big slices) / SAFE (small)\n");
    pspDebugScreenPrintf("  UP       display: FULL screen / NATIVE DS size\n");
#ifdef M5_GE3D
    pspDebugScreenPrintf("  DOWN+SELECT 3D renderer: PSP GE / CPU\n");
#endif
    pspDebugScreenPrintf("\nIn game: R = switch upper/touch screen,\n"
                         "  touch screen: analog = stylus, L = tap\n"
                         "  upper screen: analog = look, L = fire\n"
                         "  X/O/TRI/SQ = DS A/B/X/Y, START = DS Start,\n"
                         "  SELECT = pause/diagnostics, HOME = exit\n");
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
    unsigned previous=0xFFFFFFFFu; /* ignore buttons already held at launch */
    for(unsigned tick=0;;tick++) {
        SceCtrlData pad; sceCtrlReadBufferPositive(&pad,1);
        unsigned pressed=pad.Buttons&~previous; previous=pad.Buttons;
        if(have_title && (pressed&PSP_CTRL_CROSS)) { report("START_CHOICE TITLE\n"); return title; }
        if(have_menu && (pressed&PSP_CTRL_CIRCLE)) { report("START_CHOICE MENU\n"); return menu; }
        if(have_level && (pressed&PSP_CTRL_RTRIGGER)) { report("START_CHOICE LEVEL\n"); return level; }
        if(pressed&PSP_CTRL_TRIANGLE) { report("START_CHOICE COLD_BOOT\n"); return NULL; }
        if(pressed&PSP_CTRL_SQUARE) psp_sound_enabled^=1;
        if(pressed&PSP_CTRL_UP) psp_full^=1;
        if((pressed&PSP_CTRL_UP) || !tick) {
            pspDebugScreenSetXY(0,27);
            pspDebugScreenPrintf("Display: %s ",psp_full?"FULL (362x272, sharp 3D)":"NATIVE (256x192, 1:1)   ");
        }
        /* The slow fallbacks need DOWN held: a stray L or SELECT here gave the
           owner a SAFE+CPU run (V47 log). */
        unsigned held_down=(pad.Buttons&PSP_CTRL_DOWN)!=0;
        if((pressed&PSP_CTRL_LTRIGGER) && held_down) { m5_fast^=1; report("START_OPTION timing=%s\n",m5_fast?"FAST":"SAFE"); }
        if(((pressed&PSP_CTRL_LTRIGGER) && held_down) || !tick) {
            pspDebugScreenSetXY(0,26);
            pspDebugScreenPrintf("Timing: %s ",m5_fast?"FAST (big slices)   ":"SAFE (small slices) ");
        }
#ifdef M5_GE3D
        if((pressed&PSP_CTRL_SELECT) && held_down) { psp_ge3d_wanted^=1; report("START_OPTION 3d=%s\n",psp_ge3d_wanted?"GE":"CPU"); }
        if(((pressed&PSP_CTRL_SELECT) && held_down) || !tick) {
            pspDebugScreenSetXY(0,25);
            pspDebugScreenPrintf("3D: %s ",psp_ge3d_wanted?"PSP GE (fast)   ":"CPU (exact, slow)");
        }
#endif
        if(pressed&PSP_CTRL_SQUARE || !tick) {
            pspDebugScreenSetXY(0,24);
            pspDebugScreenPrintf("Sound: %s ",psp_sound_enabled?"ON (bursts while slower than a DS)":"OFF                               ");
        }
        if(!(tick&63u)) scePowerTick(PSP_POWER_TICK_ALL);
        sceKernelDelayThreadCB(16667);
    }
}
static void image_viewer(void) {
    unsigned previous=0, diagnostics=0, running=0;
    unsigned shown_frame=display_frames, fault_reported=0;
    unsigned latch_until[12]={0}, touch_until=0, touch_physical=0;
    unsigned long long last_input_us=benchmark_time_us(), last_cursor_draw_us=0, last_tick_us=0;
    static const unsigned psp_bits[12]={PSP_CTRL_CROSS,PSP_CTRL_CIRCLE,0,PSP_CTRL_START,PSP_CTRL_RIGHT,
        PSP_CTRL_LEFT,PSP_CTRL_UP,PSP_CTRL_DOWN,0,0,PSP_CTRL_TRIANGLE,PSP_CTRL_SQUARE};
    /* DS bit order: A B SELECT START RIGHT LEFT UP DOWN R L X Y */
    static const unsigned psp_walk_bits[12]={0,0,0,PSP_CTRL_START,PSP_CTRL_RIGHT|PSP_CTRL_CIRCLE,
        PSP_CTRL_LEFT|PSP_CTRL_SQUARE,PSP_CTRL_UP|PSP_CTRL_TRIANGLE,PSP_CTRL_DOWN|PSP_CTRL_CROSS,0,0,0,0};
    psp_panel_tables();
#ifdef M5_GE3D
    if(!psp_ge3d_wanted) psp_full=0;
    if(!psp_full) { ge3d_w=256u; ge3d_h=192u; }
    if(psp_ge3d_wanted) gx3d_ge_init();
    if(!gx3d_ge_on) psp_full=0;
    render_mark_3d=psp_full;
#ifdef M5_GE3D
    render_ge2d_on=psp_full && gx3d_ge_on; /* used only in fast mode (m5_fast) */
#endif
    report("DISPLAY %s 3d=%ux%u\n",psp_full?"FULL_362x272":"NATIVE_256x192",ge3d_w,ge3d_h);
    report("GE3D %s\n",gx3d_ge_on?"ON":"OFF");
    m5_apply_fast();
    report("FAST_MODE %s slice=%u lean_banks=%u interp=%u\n",m5_fast?"ON":"OFF",m5_slice_sys,M5_LEAN_BANKS_BUILT,m5_interp_fallback);
#endif
    render_view_only=gx3d_view_only=(int)psp_view_touch;
    if(autotest_on) render_view_only=gx3d_view_only=autotest_view;
    if(autotest_on && autotest_view>=0) psp_view_touch=(unsigned)autotest_view;
    render_snapshot();
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
    int result=image_present();
    if(result<0) { report("PSP_DISPLAY FAILED %08X\n",(unsigned)result); return; }
    report("VIEWER_RUNNING mode=%s frameskip=%u layout=SINGLE_256x192 min_hold=%u\n",M5_MODE_NAME,M5_FRAMESKIP,M5_MIN_HOLD_FRAMES);
    psp_audio_start();
    log_checkpoint();
#ifdef M5_PERF
    /* Performance mode runs straight on; SELECT pauses, START resumes. */
    if(!faults) running=execution_next_frame();
#endif
    unsigned long long perf_mark_us=benchmark_time_us();
    unsigned perf_mark_frame=display_frames;
    char status[80];
    for(;;) {
        SceCtrlData pad;
        /* Peek, not Read: Read waits for the next 60 Hz controller sample,
           and this loop runs ~17 times per DS frame (V51 hardware log: about
           130 ms of every 405 ms frame went to that wait). */
        sceCtrlPeekBufferPositive(&pad,1);
        if(autotest_on && autotest_walk_btn && display_frames>=autotest_walk_from && display_frames<=autotest_walk_to) pad.Buttons|=autotest_walk_btn;
        if(autotest_on && autotest_fire_from && display_frames>=autotest_fire_from && display_frames<=autotest_fire_to) pad.Buttons|=PSP_CTRL_LTRIGGER;
        unsigned pressed=pad.Buttons&~previous;
        previous=pad.Buttons;
        unsigned refresh=0;
        unsigned long long now_us=benchmark_time_us();
        /* Keep the PSP awake: no backlight-off or auto-sleep mid-run. */
        if(now_us-last_tick_us>1000000ull) { scePowerTick(PSP_POWER_TICK_ALL); last_tick_us=now_us; }
        if(pressed&PSP_CTRL_SELECT) { diagnostics^=1u; running=0; refresh=1; perf_mark_frame=display_frames; image_present_mode=0; }
        if((pressed&PSP_CTRL_RTRIGGER) && !diagnostics) {
            psp_view_touch^=1u; render_view_only=gx3d_view_only=(int)psp_view_touch;
            gx3d_skip_build=0;
            /* Brief pause: the newly shown screen's 3D was not being drawn;
               hold the picture until a whole 3D frame for it has been built,
               published and displayed (5 DS frames covers dual-screen 3D). */
            view_hold_until=display_frames+5u;
            psp_status_line("Switching screen...");
            report("VIEW %s frame=%u\n",psp_view_touch?"TOUCH":"UPPER",display_frames);
        }
        if((pressed&PSP_CTRL_START) && !running && !faults) {
            running=execution_next_frame(); diagnostics=0; refresh=1;
            perf_mark_us=now_us; perf_mark_frame=display_frames; /* paused time is not counted */
            report("EXECUTION RESUME frame=%u PC9=%08X PC7=%08X\n",display_frames,cpus[0].R[15],cpus[1].R[15]);
        }
        /* Stylus cursor: analog stick, speed by wall-clock time so it stays
           responsive however slowly the game itself is running. */
        if(psp_view_touch) {
            unsigned long long dt=now_us-last_input_us; last_input_us=now_us;
            if(dt>100000ull) dt=100000ull;
            int ax=(int)pad.Lx-128, ay=(int)pad.Ly-128, moved=0;
            static int frac_x, frac_y;
            if(ax>32 || ax<-32) { frac_x+=(ax>0?ax-32:ax+32)*(int)dt/300; moved=1; }
            if(ay>32 || ay<-32) { frac_y+=(ay>0?ay-32:ay+32)*(int)dt/300; moved=1; }
            int nx=(int)cursor_x+frac_x/1000, ny=(int)cursor_y+frac_y/1000;
            frac_x%=1000; frac_y%=1000;
            if(nx<0) nx=0;
            if(nx>255) nx=255;
            if(ny<0) ny=0;
            if(ny>191) ny=191;
            if(moved && ((unsigned)nx!=cursor_x || (unsigned)ny!=cursor_y)) {
                cursor_x=(unsigned)nx; cursor_y=(unsigned)ny;
                if(!diagnostics && psp_view_touch && display_frames>=view_hold_until && now_us-last_cursor_draw_us>33000ull) {
                    if(psp_full) image_present();
                    else psp_draw_panel((volatile uint32_t*)0x44000000u,psp_top_engine()^1u,M5_PANEL_X,1);
                    last_cursor_draw_us=now_us;
                }
            }
        }
        /* Buttons and stylus stay down for at least M5_MIN_HOLD_FRAMES DS
           frames after a press, and as long as they are physically held. */
        unsigned keys=0;
        if(running) {
            /* First person (upper screen): the face buttons walk, as the DS
               d-pad does: Triangle forward, Cross back, Square strafe left,
               Circle strafe right. The touch view keeps them as A/B/X/Y for
               menus. */
            const unsigned *bits=psp_view_touch?psp_bits:psp_walk_bits;
            for(unsigned b=0;b<12;b++) {
                if(bits[b] && (pad.Buttons&bits[b])) latch_until[b]=display_frames+M5_MIN_HOLD_FRAMES;
                if(display_frames<latch_until[b]) keys|=1u<<b;
            }
            if(psp_view_touch) {
                touch_physical=!!(pad.Buttons&PSP_CTRL_LTRIGGER);
                if(touch_physical) touch_until=display_frames+M5_MIN_HOLD_FRAMES;
                touch_set(display_frames<touch_until,cursor_x,cursor_y);
            } else {
                /* Upper screen (first person): L = DS L (fire), the stick
                   looks around by dragging the stylus on the hidden touch
                   screen, as a DS player aims. */
                if(pad.Buttons&PSP_CTRL_LTRIGGER) latch_until[9]=display_frames+M5_MIN_HOLD_FRAMES;
                if(display_frames<latch_until[9]) keys|=1u<<9;
                if(autotest_on) psp_look_step((autotest_look && display_frames>=autotest_look)?255u:128u,128u);
                else psp_look_step(pad.Lx,pad.Ly);
                touch_set(look_down,look_x,look_y);
            }
            if(autotest_touch_script[0]) { unsigned tx=0, ty=0; int t=autotest_touch(display_frames,&tx,&ty); if(t || !autotest_look || display_frames<autotest_look) touch_set(t,tx,ty); }
            if(pressed&PSP_CTRL_LTRIGGER) report("TOUCH_TAP frame=%u x=%u y=%u\n",display_frames,cursor_x,cursor_y);
        }
        key_set_pressed(keys);
        if(running) {
            if(rom_capture_done) execution_next_frame();
            execution_slice();
            if(display_frames!=shown_frame && rom_capture_done) {
                /* Aim for ~8 screen updates/s: present every DS frame when
                   frames are slow, skip up to M5_FRAMESKIP when fast. */
                static unsigned long long last_present_us;
                unsigned advanced=display_frames-shown_frame;
                if(last_present_us && advanced) {
                    unsigned long long per=(now_us-last_present_us)/advanced, want=120000ull;
                    unsigned n=per?(unsigned)((want+per-1u)/per):M5_FRAMESKIP;
                    present_interval=n<1u?1u:n>M5_FRAMESKIP?M5_FRAMESKIP:n;
                }
                last_present_us=now_us;
                if(autotest_on) autotest_frame();
                shown_frame=display_frames;
                refresh=display_frames>=view_hold_until;
            }
            if(display_frames-perf_mark_frame>=60u ||
               (display_frames>perf_mark_frame && benchmark_time_us()-perf_mark_us>=15000000ull)) {
                unsigned long long now=benchmark_time_us(), dt=now-perf_mark_us;
                report("PERF %s frame=%u last60_us=%llu fps_x100=%llu insn9=%llu insn7=%llu checks=%llu capture=%u cap_unsupported=%X\n",M5_MODE_NAME,display_frames,dt,
                       dt?(unsigned long long)(display_frames-perf_mark_frame)*100000000ull/dt:0ull,
                       (unsigned long long)g_insn_count[0],(unsigned long long)g_insn_count[1],code_full_checks,
                       dispcap_completed,dispcap_unsupported);
                report("VIEW_PERF view=%s skipped3d=%u capture_skipped=%u flips=%u\n",psp_view_touch?"TOUCH":"UPPER",gx3d_skipped_frames,gx3d_capture_skipped,gx3d_flips);
#ifdef M5_GE3D
                if(gx3d_ge_on) report("GE3D_PERF frames=%u tex_converted=%u tex_hits=%u tex_kb=%u list_overflow=%u readback_ms=%u xf_tris=%u xf_fallback=%u xf_uv_wide=%u xf_matrix_loads=%u ge2d_kept=%u ge2d_built=%u ge_wait_ms=%u ge_waits=%u ge_frame_ms=%u fence_to=%u\n",
                    ge3d_frames,ge3d_tex_converted,ge3d_tex_hits,ge3d_tex_bytes/1024u,ge3d_list_overflow,ge3d_readback_us/1000u,ge3d_xf_tris,ge3d_xf_fallback,ge3d_xf_uv_wide,ge3d_xf_matrix_loads,render_ge2d_kept,render_ge2d_built,ge3d_wait_us/1000u,ge3d_waits,ge3d_busy_us/1000u,ge3d_fence_timeouts);
#endif
                report("FAST_PERF fast=%u slice=%u interp_entries=%u,%u interp_insns=%llu,%llu resume_misses=%llu hand_calls=%u\n",m5_fast,m5_slice_sys,m5_interp_entries[0],m5_interp_entries[1],m5_interp_insns[0],m5_interp_insns[1],m5n_resume_misses,m5h_calls);
                if(me_snd_on) report("ME_SOUND_PERF events=%u mixed=%u starts=%u capture_starts=%u lag=%u full_waits=%u idle_spins=%u\n",
                    me_snd_events,me_st->samples,me_st->starts,me_st->capture_starts,me_sh->head-me_sh->tail,me_snd_full_waits,me_sh->spins);
                report("SOUND_PERF mixed=%u block_mixed=%u blocks=%u silent=%u starts=%u capture_starts=%u\n",snd_samples,snd_block_steps,psp_audio_blocks,psp_audio_silent,snd_starts,snd_capture_starts);
                {
                    uint32_t *u=m5_prof_us, sum=u[PROF_ARM9]+u[PROF_ARM7]+u[PROF_DISPLAY]+u[PROF_TIMERS]+u[PROF_SOUND]+u[PROF_COMPOSE]+u[PROF_PRESENT];
                    uint32_t wall=(uint32_t)dt;
                    /* dma and sched sit inside the run_window total; sched is the
                       window time not spent in a CPU, DMA or device bucket. */
                    uint32_t inwin=u[PROF_ARM9]+u[PROF_ARM7]+u[PROF_DMA]+u[PROF_DISPLAY]+u[PROF_TIMERS]+u[PROF_SOUND];
                    sum+=u[PROF_DMA];
                    report("PROF_MS frames=%u wall=%u arm9=%u(3d=%u) arm7=%u dma=%u sched=%d display=%u(capture=%u) timers=%u sound=%u compose=%u present=%u other=%d\n",
                           display_frames-perf_mark_frame,wall/1000u,u[PROF_ARM9]/1000u,u[PROF_RASTER]/1000u,u[PROF_ARM7]/1000u,
                           u[PROF_DMA]/1000u,(int)(u[PROF_WINDOW]/1000u)-(int)(inwin/1000u),
                           u[PROF_DISPLAY]/1000u,u[PROF_CAPTURE]/1000u,u[PROF_TIMERS]/1000u,u[PROF_SOUND]/1000u,
                           u[PROF_COMPOSE]/1000u,u[PROF_PRESENT]/1000u,(int)(wall/1000u)-(int)(sum/1000u)-((int)(u[PROF_WINDOW]/1000u)-(int)(inwin/1000u)));
                    memset(m5_prof_us,0,sizeof(m5_prof_us));
                }
                log_checkpoint();
                perf_mark_us=now; perf_mark_frame=display_frames;
            } else if(now_us/1000000ull-log_last_checkpoint_us>=20u) {
                report("ALIVE frame=%u PC9=%08X PC7=%08X\n",display_frames,cpus[0].R[15],cpus[1].R[15]);
                log_checkpoint();
            }
            if(faults) {
                running=0; diagnostics=1; refresh=1; key_set_pressed(0); image_present_mode=0;
                if(!fault_reported) {
                    report("EXECUTION BLOCKED frame=%u CPU=ARM%u PC=%08X TARGET=%08X STOP=%s\n",
                           display_frames,first_cpu?7:9,first_pc,fault_pc,fault_reason);
                    report("EXECUTION_INPUT reads9=%u reads7=%u changes=%u\n",key_reads[0],key_reads[1],key_changes);
                    log_checkpoint();
                    render_dump("psp-execution-stop.ppm");
                    fault_reported=1;
                }
            }
        }
        if(refresh) {
            if(diagnostics) {
                pspDebugScreenInit(); pspDebugScreenClear(); report_to_screen=0;
                pspDebugScreenPrintf("Hunters v48 - %s mode\n\n",M5_MODE_NAME);
                pspDebugScreenPrintf("STOP=%s  faults=%u\n",fault_reason,faults);
                pspDebugScreenPrintf("Frame %u PC9=%08X PC7=%08X\n",display_frames,cpus[0].R[15],cpus[1].R[15]);
                pspDebugScreenPrintf("Cursor %u,%u  touch=%u\n",cursor_x,cursor_y,touch_down);
                pspDebugScreenPrintf("\nSTART: resume\nSELECT: pause / diagnostics\nHOME: exit\n");
                log_checkpoint();
            } else {
                { PROF_BEGIN(); result=image_present(); PROF_END(PROF_PRESENT); }
                if(result<0) { report("PSP_DISPLAY FAILED %08X\n",(unsigned)result); return; }
                last_cursor_draw_us=now_us;
                snprintf(status,sizeof(status),"DS frame %u  every %u  %s  %s",display_frames,present_interval,psp_view_touch?"TOUCH":"UPPER",running?"":"PAUSED");
                if(!psp_full) psp_status_line(status);
            }
        }
        if(!running) sceKernelDelayThreadCB(16667);
    }
}
#endif

#ifndef PROBE_HOST_TEST
static int image_exit_callback(int a,int b,void *context) {
    (void)a; (void)b; (void)context;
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
static int image_present(unsigned engine) {
    volatile uint32_t *frame=(volatile uint32_t*)0x44000000u;
    int result=sceDisplaySetMode(0,480,272);
    if(result<0) return result;
    /* Preserve 4:3 proportions: 362 x 272 centered on the PSP screen. */
    for(unsigned y=0;y<272;y++) for(unsigned x=0;x<512;x++) {
        uint32_t color=0;
        if(x>=59 && x<421) {
            unsigned sx=(x-59)*256u/362u, sy=y*192u/272u;
            color=render_rgb888(rendered_screen[engine][sy*256u+sx]);
        }
        frame[y*512u+x]=color;
    }
    sceDisplayWaitVblankStart();
    return sceDisplaySetFrameBuf((void*)frame,512,PSP_DISPLAY_PIXEL_FORMAT_8888,PSP_DISPLAY_SETBUF_NEXTFRAME);
}
static void image_viewer(void) {
    unsigned engine=rom_image_engine, previous=0, diagnostics=0;
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_DIGITAL);
    int result=image_present(engine);
    if(result<0) { report("PSP_DISPLAY FAILED %08X\n",(unsigned)result); return; }
    if(log_file) { fprintf(log_file,"PSP_DISPLAY SET_FRAMEBUFFER_OK ENGINE=%u\n",engine); fflush(log_file); }
    for(;;) {
        SceCtrlData pad;
        sceCtrlReadBufferPositive(&pad,1);
        unsigned pressed=pad.Buttons&~previous;
        previous=pad.Buttons;
        if(pressed&PSP_CTRL_LTRIGGER) engine^=1u;
        if(pressed&PSP_CTRL_SELECT) diagnostics^=1u;
        if(pressed&(PSP_CTRL_LTRIGGER|PSP_CTRL_SELECT)) {
            if(diagnostics) {
                pspDebugScreenInit(); pspDebugScreenClear();
                pspDebugScreenPrintf("Hunters v21 - first ROM screen\n\n");
                pspDebugScreenPrintf("ROM image: %s  Engine: %c\n",rom_image_ready?"ready":"pending",engine?'B':'A');
                pspDebugScreenPrintf("STOP=%s  faults=%u\n",fault_reason,faults);
                pspDebugScreenPrintf("Pixels A=%u B=%u\n",render_nonuniform[0],render_nonuniform[1]);
                pspDebugScreenPrintf("Unsupported A=%u B=%u\n",render_unsupported[0],render_unsupported[1]);
                pspDebugScreenPrintf("\nL: switch DS screen\nSELECT: image / diagnostics\nHOME: exit\n");
                pspDebugScreenPrintf("\nFirst-screen snapshot; gameplay is not running.\n");
            } else {
                result=image_present(engine);
                if(result<0) { report("PSP_DISPLAY FAILED %08X\n",(unsigned)result); return; }
            }
        }
        sceKernelDelayThreadCB(16667);
    }
}
#endif

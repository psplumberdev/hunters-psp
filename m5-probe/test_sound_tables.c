#ifndef PROBE_HOST_TEST
#define PROBE_HOST_TEST
#endif
#ifndef M5_RUNTIME_SOURCE
#define M5_RUNTIME_SOURCE "main.c"
#endif
#define main startup_main
#include M5_RUNTIME_SOURCE
#undef main
/* ARM7 BIOS sound-table services (SWI 1A/1B/1C) through runtime_swi.
   Structural checks only; no reference table is embedded here.
   tools/check_sound_tables.py compares the SOUND_TABLE dump against
   external references (freebios, and a DeSmuME checkout if present). */
static unsigned failures;
static unsigned call(unsigned swi,unsigned index) {
    CurCPU=NDS_ARM7; g_cpu.R[0]=index; g_nds_unwinding=0;
    runtime_swi(swi);
    if(faults) { printf("SOUND fault on swi %X index %u FAIL\n",swi,index); ++failures; faults=0; }
    return g_cpu.R[0];
}
static void check(const char *name,int ok) {
    printf("SOUND %s %s\n",name,ok?"PASS":"FAIL");
    if(!ok) ++failures;
}
int main(void) {
    unsigned sine[64],pitch[768],volume[724];
    for(unsigned i=0;i<64;i++) sine[i]=call(0x1A,i);
    for(unsigned i=0;i<768;i++) pitch[i]=call(0x1B,i);
    for(unsigned i=0;i<724;i++) volume[i]=call(0x1C,i);
    int ok=sine[0]==0 && sine[63]<=0x7FFF;
    for(unsigned i=1;i<64;i++) ok&=sine[i]>sine[i-1];
    check("sine_monotonic_quarter_wave",ok);
    ok=pitch[0]==0;
    for(unsigned i=1;i<768;i++) ok&=pitch[i]>pitch[i-1];
    check("pitch_monotonic_one_octave",ok);
    ok=volume[0]==0 && volume[723]==127;
    static const unsigned breaks[]={0,483,603,663,724};
    for(unsigned r=0;r<4;r++) {
        for(unsigned i=breaks[r]+1;i<breaks[r+1];i++) ok&=volume[i]>=volume[i-1];
        /* Each break lowers the divider (16->4->2->1): the value drops by
           that ratio while the level keeps rising by one 0.1 dB step. */
        static const unsigned ratio[]={0,4,2,2};
        if(r) ok&=volume[breaks[r]]*ratio[r]>=volume[breaks[r]-1] &&
                  volume[breaks[r]]*ratio[r]<=volume[breaks[r]-1]+ratio[r]*2u;
    }
    check("volume_four_shift_ranges",ok);
    /* Out-of-range indices clamp instead of reading beyond the table. */
    check("clamp_sine",call(0x1A,1000)==sine[63]);
    check("clamp_pitch",call(0x1B,100000)==pitch[767]);
    check("clamp_volume",call(0x1C,0xFFFFFFFFu)==volume[723]);
    /* ARM9 must not accept ARM7-only services. */
    CurCPU=NDS_ARM9; g_cpu.R[0]=1; runtime_swi(0x1C);
    check("arm9_rejects_volume_swi",faults!=0); faults=0;
    /* BIOS GetCRC16 (SWI 0E) must validate firmware user settings: the
       firmware CRC (bit-serial C0C1..A001 form) equals the BIOS table CRC. */
    {
        uint8_t user[0x74]; firmware_user_settings(user);
        for(unsigned i=0;i<0x70;i++) bus_write_u8_slow(0x02100000u+i,user[i]);
        CurCPU=NDS_ARM7; g_nds_unwinding=0;
        g_cpu.R[0]=0xFFFFu; g_cpu.R[1]=0x02100000u; g_cpu.R[2]=0x70u;
        runtime_swi(0x0E);
        check("bios_crc16_matches_firmware_crc",g_cpu.R[0]==fw_crc16(user,0x70) && g_cpu.R[0]==(user[0x72]|(user[0x73]<<8u)));
        check("bios_crc16_known_value",fw_crc16(user,0x70)==0x1BFAu);
    }
    printf("SOUND_TABLE sine");   for(unsigned i=0;i<64;i++) printf(" %u",sine[i]);   printf("\n");
    printf("SOUND_TABLE pitch");  for(unsigned i=0;i<768;i++) printf(" %u",pitch[i]); printf("\n");
    printf("SOUND_TABLE volume"); for(unsigned i=0;i<724;i++) printf(" %u",volume[i]); printf("\n");
    printf("SOUND_TABLES %s failures=%u\n",failures?"FAIL":"PASS",failures);
    return failures!=0;
}

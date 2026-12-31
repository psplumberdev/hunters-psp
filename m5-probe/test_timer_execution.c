#ifndef PROBE_HOST_TEST
#define PROBE_HOST_TEST
#endif
#ifndef M5_RUNTIME_SOURCE
#define M5_RUNTIME_SOURCE "main.c"
#endif
#define main startup_main
#include M5_RUNTIME_SOURCE
#undef main
static unsigned failures;
static void check(const char *name,unsigned actual,unsigned expected) {
    printf("TIMER %s actual=%X expected=%X %s\n",name,actual,expected,actual==expected?"PASS":"FAIL");
    failures+=actual!=expected;
}
int main(void) {
    reset_test();
    bus_write_u16_slow(0x04000100,0xfffe);
    check("reload-not-current",bus_read_u16_slow(0x04000100),0);
    bus_write_u16_slow(0x04000102,0xc0);
    check("enable-loads-reload",bus_read_u16_slow(0x04000100),0xfffe);
    g_runtime_cycles=2; check("arm9-half-clock",bus_read_u16_slow(0x04000100),0xffff);
    check("not-early-irq",IF[0],0);
    g_runtime_cycles=4; check("overflow-reloads",bus_read_u16_slow(0x04000100),0xfffe);
    check("overflow-irq",IF[0],8);
    bus_write_u16_slow(0x04000100,0xfffc);
    check("running-reload-not-counter",bus_read_u16_slow(0x04000100),0xfffe);
    g_runtime_cycles=8; check("next-overflow-new-reload",bus_read_u16_slow(0x04000100),0xfffc);
    bus_write_u16_slow(0x04000102,0); g_runtime_cycles=100;
    check("disabled-frozen",bus_read_u16_slow(0x04000100),0xfffc);
    bus_write_u32_slow(0x04000100,0x00801234);
    check("combined-enable-reload",bus_read_u16_slow(0x04000100),0x1234);
    check("control-retained",bus_read_u16_slow(0x04000102),0x80);
    bus_write_u8_slow(0x04000102,0); check("byte-write-ignored",bus_read_u16_slow(0x04000102),0x80);
    for(unsigned p=0;p<4;p++) {
        static const unsigned rates[4]={1,64,256,1024};
        reset_test(); bus_write_u32_slow(0x04000100,(0x80u+p)<<16);
        g_runtime_cycles=2ull*rates[p]-1;
        check("prescale-before",bus_read_u16_slow(0x04000100),0);
        g_runtime_cycles=2ull*rates[p];
        check("prescale-edge",bus_read_u16_slow(0x04000100),1);
    }
    reset_test(); bus_write_u32_slow(0x04000100,0x0080ffff);
    bus_write_u32_slow(0x04000104,0x00c4fffe);
    g_runtime_cycles=10;
    check("cascade-multiple-overflows",bus_read_u16_slow(0x04000104),0xffff);
    check("cascade-irq",IF[0],16);
    CurCPU=NDS_ARM7; g_runtime_cycles=100;
    check("cpu-isolated",bus_read_u16_slow(0x04000100),0);
    bus_write_u32_slow(0x04000100,0x00800000);
    g_runtime_cycles=101; check("arm7-system-clock",bus_read_u16_slow(0x04000100),1);
    reset_test(); bus_write_u32_slow(0x04000100,0x00840000);
    g_runtime_cycles=2; check("timer0-not-cascade",bus_read_u16_slow(0x04000100),1);
    check("faults",faults,0);
    printf("TIMER_EXECUTION %s failures=%u\n",failures?"FAIL":"PASS",failures);
    return failures?1:0;
}

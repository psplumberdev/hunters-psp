#define PROBE_HOST_TEST
#define main startup_main
#include "main.c"
#undef main
#include <assert.h>

int main(void) {
    reset_test();
    bus_write_u8_slow(0x04000240u,0x81u);
    bus_write_u32_slow(0x02010000u,0x801F83E0u);
    bus_write_u32_slow(0x02010004u,0xFFFFFC00u);
    bus_write_u32_slow(0x040000B0u,0x02010000u);
    bus_write_u32_slow(0x040000B4u,0x06000000u);
    IE[0]=0x100; IME[0]=1; irq_recompute(0);
    bus_write_u32_slow(0x040000B8u,0xC4000002u);
    assert(bus_read_u32_slow(0x040000B8u)&0x80000000u);
    assert(!bus_read_u32_slow(0x06000000u));
    assert(dma_run(0,4));
    assert(bus_read_u32_slow(0x06000000u)==0x801F83E0u);
    assert(!dma_completions && !irq_pending[0]);
    assert(dma_run(0,8));
    assert(bus_read_u32_slow(0x06000004u)==0xFFFFFC00u);
    assert(!(bus_read_u32_slow(0x040000B8u)&0x80000000u));
    assert(dma_completions==1 && irq_pending[0]==0x100);
    reset_test();
    bus_write_u32_slow(0x040000ECu,0x11223344u);
    bus_write_u32_slow(0x040000D4u,0x040000ECu);
    bus_write_u32_slow(0x040000D8u,0x02010000u);
    bus_write_u32_slow(0x040000DCu,0x8F600002u);
    assert(!dma_run(0,8));
    dma_trigger(0,1);
    assert(dma_run(0,8));
    assert(bus_read_u32_slow(0x02010000u)==0x11223344u);
    assert(bus_read_u32_slow(0x02010004u)==0x11223344u);
    assert(bus_read_u32_slow(0x040000DCu)&0x80000000u);
    bus_write_u32_slow(0x040000ECu,0x55667788u);
    dma_trigger(0,1);
    assert(dma_run(0,16));
    assert(bus_read_u32_slow(0x02010000u)==0x55667788u);
    assert(bus_read_u32_slow(0x02010008u)==0);
    assert(dma_starts==2 && dma_completions==2);
    CurCPU=1;
    assert(bus_read_u32_slow(0x040000DCu)==0);
    reset_test();
    bus_write_u32_slow(0x040000B8u,0x81400001u);
    assert(dma_run(0,4) && !faults && dma_completions==1);
    bus_write_u32_slow(0x040000B8u,0xBC000001u);
    assert(faults && !strcmp(fault_reason,"UNSUPPORTED_DMA_MODE"));
    puts("DMA PASS: scheduled RAM/VRAM copies, IRQ on completion, fill, VBlank repeat/reload, CPU isolation and unsupported-mode rejection");
    return 0;
}

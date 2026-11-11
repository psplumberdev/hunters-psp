/* IPC queue transitions must publish IRQ state to the CPU scheduler. */
#ifndef PROBE_HOST_TEST
#define PROBE_HOST_TEST
#endif
#define main startup_main
#include "main.c"
#undef main
#include <assert.h>

static void cpu(unsigned c) { CurCPU=c; g_nds_active=(NdsCpu)c; }
int main(void) {
    reset_test();
    assert(fifo_status(0)==0x101 && fifo_status(1)==0x101);
    cpu(0); bus_write_u32_slow(FIFO_SEND,0x1234);
    assert(!queues[0].count && !sends[0]);
    bus_write_u16_slow(FIFO_CNT,0x8004);
    assert(IF[0]==(1u<<17));
    bus_write_u32_slow(0x04000214,~0u);
    cpu(1); bus_write_u16_slow(FIFO_CNT,0x8400);
    bus_write_u32_slow(0x04000210,RECV_IRQ);
    bus_write_u32_slow(0x04000208,1);
    cpu(0); bus_write_u32_slow(FIFO_SEND,0x1234);
    /* This assertion fails with the old send_word implementation. */
    assert(IF[1]==RECV_IRQ && irq_pending[1]==RECV_IRQ);
    assert(!(fifo_status(1)&0x100));
    cpu(1); assert(bus_read_u32_slow(FIFO_RECV)==0x1234);
    assert(!queues[0].count && receives[1]==1 && (IF[0]&(1u<<17)));
    bus_write_u32_slow(0x04000214,RECV_IRQ);
    assert(!irq_pending[1]);
    assert(bus_read_u32_slow(FIFO_RECV)==0x1234);
    assert((fifo_status(1)&0x4000) && !(fifo_status(0)&0x4000));
    bus_write_u8_slow(FIFO_CNT+1,0xC4);
    assert(!(fifo_status(1)&0x4000) && fifo_control[1]==0x8400);
    cpu(0); for(unsigned i=0;i<16;i++) bus_write_u32_slow(FIFO_SEND,i);
    bus_write_u32_slow(FIFO_SEND,999);
    assert(!faults && queues[0].count==16 && (fifo_status(0)&0x4002)==0x4002);
    cpu(1); for(unsigned i=0;i<16;i++) assert(bus_read_u32_slow(FIFO_RECV)==i);
    assert(!queues[0].count);
    /* Enabling recv IRQ with a queued word must also request delivery. */
    bus_write_u16_slow(FIFO_CNT,0x8000);
    bus_write_u32_slow(0x04000214,~0u);
    cpu(0); bus_write_u32_slow(FIFO_SEND,42);
    assert(!irq_pending[1]);
    cpu(1); bus_write_u8_slow(FIFO_CNT+1,0x84);
    assert(irq_pending[1]==RECV_IRQ);
    /* Disabled receive peeks, preserving the queued word. */
    bus_write_u16_slow(FIFO_CNT,0);
    assert(bus_read_u32_slow(FIFO_RECV)==42 && queues[0].count==1);
    cpu(0); bus_write_u8_slow(FIFO_CNT,8);
    assert(!queues[0].count && fifo_control[0]==0x8000);
    assert(!faults);
    puts("IPC_REGRESSION PASS: enable, ordering, full/error, clear, byte masks, receive/send IRQ edges and scheduler pending state");
    return 0;
}

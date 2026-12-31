// Minimal hook backend for the direct-boot diagnostic capture.
#include "NDS.h"
#include <cstdio>
#include <cstdlib>

static unsigned io_count=0;
static unsigned card_count=0;
static unsigned irq_count=0;
static bool trace_enabled=std::getenv("M5_CAPTURE_TRACE") != nullptr;

namespace melonDS {
void Oracle_OnInsnRetire(NDS*, u32) {}
void Oracle_OnMemWrite(NDS*, u32, u32, u32, u32) {}
void Oracle_OnSetIRQ(NDS* nds, u32 cpu, u32 irq)
{
    if (trace_enabled && irq_count<80 && (irq==0 || irq==18 || irq==19 || irq==21)) {
        u32 pc=cpu ? nds->ARM7.R[15] : nds->ARM9.R[15];
        fprintf(stderr,"capture: IRQ cpu%u irq=%u pc=%08X\n",cpu,irq,pc);
        ++irq_count;
    }
}

void Oracle_OnIOWrite(NDS* nds, u32 cpu, u32 addr, u32 val, u32 width)
{
    bool ipc=(addr>=0x04000180 && addr<=0x0400018F);
    bool card=(addr>=0x040001A0 && addr<=0x040001BF);
    // Keep card traffic visible even when the ARM7 IPCSYNC loop is noisy.
    if (trace_enabled && card && card_count<120) {
        u32 pc=cpu ? nds->ARM7.R[15] : nds->ARM9.R[15];
        fprintf(stderr,"capture: IO cpu%u pc=%08X addr=%08X width=%u val=%08X\n",
                cpu,pc,addr,width,val);
        ++card_count;
    } else if (trace_enabled && ipc && io_count<400) {
        u32 pc=cpu ? nds->ARM7.R[15] : nds->ARM9.R[15];
        fprintf(stderr,"capture: IO cpu%u pc=%08X addr=%08X width=%u val=%08X\n",
                cpu,pc,addr,width,val);
        ++io_count;
    }
}
}

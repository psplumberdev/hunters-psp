/* Test-only adapter to the pinned desktop implementation. No rendering jobs
   run in this bus comparison, so its fence/power dependencies are isolated. */
#include "vram.h"
#include "gpu2d.h"
#include "io.h"
#include <cassert>
std::atomic<uint32_t> nds_gpu2d_jobs_outstanding{0};
std::atomic<uint32_t> nds_gpu2d_staged_captures{0};
void nds_gpu2d_drain(uint32_t) { assert(false); }
uint16_t nds_powercontrol9() { return 0x820F; }
extern "C" {
void reference_reset() { nds_vram_reset(); }
void reference_map(unsigned bank, unsigned value) { nds_vram_map(bank,value); }
unsigned reference_control(unsigned bank) { return nds_vramcnt(bank); }
unsigned reference_read(unsigned cpu, unsigned addr, unsigned width) {
    return nds_video_read(cpu?7:9,addr,width);
}
void reference_write(unsigned cpu, unsigned addr, unsigned value, unsigned width) {
    nds_video_write(cpu?7:9,addr,value,width);
}
}

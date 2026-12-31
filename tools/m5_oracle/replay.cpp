// Host-only GPL-3.0-or-later tool when linked with melonDS; never PSP code.
#include "NDS.h"
#include "Args.h"
#include "ARM.h"
#include "fixture.h"
#include <memory>
int main(int argc,char **argv) {
    fixture_require(argc==3,"usage: m5_boundary_oracle INPUT_DIR OUTPUT_DIR");
    M5Fixture s=fixture_load(argv[1]);
    melonDS::NDSArgs args; args.JIT=std::nullopt;
    auto nds=std::make_unique<melonDS::NDS>(std::move(args));
    nds->Reset();
    auto &cpu=nds->ARM9;
    fixture_read(argv[1],"m5-ram-at-stop.bin",nds->MainRAM,0x400000);
    fixture_read(argv[1],"m5-dtcm-at-stop.bin",cpu.DTCM,0x4000);
    fixture_read(argv[1],"m5-itcm-at-stop.bin",cpu.ITCM,0x8000);
    cpu.CP15Write(0x200,s.cache[0]); cpu.CP15Write(0x201,s.cache[1]);
    cpu.CP15Write(0x300,s.cache[4]);
    // M5 stores legacy and extended permission registers independently.
    // This fixture uses the extended form; reject ambiguous legacy state.
    fixture_require(!s.permissions[0] && !s.permissions[1],"legacy MPU permissions need conversion");
    cpu.CP15Write(0x502,s.permissions[2]); cpu.CP15Write(0x503,s.permissions[3]);
    for(unsigned i=0;i<8;i++) cpu.CP15Write(0x600+(i<<4),s.region[i]);
    cpu.CP15Write(0x910,s.dtcm); cpu.CP15Write(0x911,s.itcm);
    cpu.CP15Write(0x100,s.control);
    for(unsigned i=0;i<2;i++) {
        nds->IME[i]=s.irq[i][0]; nds->IE[i]=s.irq[i][1]; nds->IF[i]=s.irq[i][2];
    }
    cpu.CPSR=s.regs[0][16];
    memcpy(cpu.R,s.regs[0],15*sizeof(uint32_t));
    cpu.JumpTo(s.regs[0][15]); cpu.Cycles=0; cpu.Halted=0;
    // This is a frozen-event instruction replay, not a dual-CPU boot test.
    for(unsigned step=0;step<=4;step++) {
        uint32_t regs[16],irq[6]; memcpy(regs,cpu.R,sizeof(regs));
        regs[15]-=(cpu.CPSR&0x20)?2:4; // normalize prefetch PC to next instruction
        for(unsigned i=0;i<2;i++) {
            irq[i*3]=nds->IME[i]; irq[i*3+1]=nds->IE[i]; irq[i*3+2]=nds->IF[i];
        }
        fixture_output(argv[2],step,regs,cpu.CPSR,irq,nds->MainRAM,cpu.DTCM,cpu.ITCM);
        if(step==4) break;
        fixture_require(regs[15]==0x02126F14+4*step,"unexpected reference PC");
        nds->ARM9Target=nds->ARM9Timestamp+1;
        cpu.Execute<melonDS::CPUExecuteMode::Interpreter>();
    }
}

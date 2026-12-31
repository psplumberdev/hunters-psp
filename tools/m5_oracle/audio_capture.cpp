// Independent melonDS sound reference for the local Hunters ROM: direct boot,
// the same scripted input as the host runtime's M5_HOST_INPUT, and melonDS's
// own SPU output written as a 16-bit stereo WAV. Host evidence only.
#include "NDS.h"
#include "NDSCart.h"
#include "Args.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace melonDS;

static bool read_all(const char* path, std::vector<u8>& out)
{
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    auto n = f.tellg();
    if (n <= 0) return false;
    out.resize((size_t)n); f.seekg(0);
    return (bool)f.read((char*)out.data(), n);
}

static void wav_header(FILE* f, uint32_t frames)
{
    uint32_t data = frames * 4u, rate = 32768u, byte_rate = rate * 4u, riff = 36u + data;
    uint8_t h[44] = {'R','I','F','F',0,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,1,0,2,0,
                     0,0,0,0,0,0,0,0,4,0,16,0,'d','a','t','a',0,0,0,0};
    memcpy(h+4,&riff,4); memcpy(h+24,&rate,4); memcpy(h+28,&byte_rate,4); memcpy(h+40,&data,4);
    fseek(f,0,SEEK_SET); fwrite(h,1,44,f); fseek(f,0,SEEK_END);
}

int main(int argc, char** argv)
{
    if (argc < 4 || argc > 5) { fprintf(stderr,"usage: %s ROM OUT.wav frames [input-script]\n",argv[0]); return 2; }
    unsigned frames=(unsigned)strtoul(argv[3],nullptr,10);
    const char* script=argc==5?argv[4]:"";
    std::vector<u8> rom; if (!read_all(argv[1],rom)) { perror(argv[1]); return 1; }
    auto cart=NDSCart::ParseROM(rom.data(),(u32)rom.size());
    if (!cart) { fprintf(stderr,"melonDS could not parse ROM\n"); return 1; }
    NDSArgs args; args.JIT=std::nullopt;
    auto nds=std::make_unique<NDS>(std::move(args)); nds->SetNDSCart(std::move(cart));
    nds->Reset(); nds->SetupDirectBoot(argv[1]); nds->Start();
    FILE* out=fopen(argv[2],"wb"); if (!out) { perror(argv[2]); return 1; }
    wav_header(out,0);
    uint32_t total=0; std::vector<s16> buf(2*4096);
    for (unsigned frame=1; frame<=frames; frame++) {
        unsigned pressed=0, touching=0, tx=0, ty=0;
        for (const char* p=script; p && *p;) {
            char* end; unsigned long from=strtoul(p,&end,10), to=from, mask=0;
            unsigned is_touch=0, x=0, y=0;
            if (*end=='-') to=strtoul(end+1,&end,10);
            if (*end==':' && end[1]=='T') { is_touch=1; x=(unsigned)strtoul(end+2,&end,10); if (*end=='/') y=(unsigned)strtoul(end+1,&end,10); }
            else if (*end==':') mask=strtoul(end+1,&end,16);
            if (frame>=from && frame<=to) { if (is_touch) { touching=1; tx=x; ty=y; } else pressed|=(unsigned)mask; }
            p=strchr(end,','); if (p) ++p;
        }
        nds->SetKeyMask(~pressed & 0xFFFu);
        if (touching) nds->TouchScreen((u16)tx,(u16)ty); else nds->ReleaseScreen();
        nds->RunFrame();
        int n;
        while ((n=nds->SPU.ReadOutput(buf.data(),4096))>0) { fwrite(buf.data(),4,(size_t)n,out); total+=(uint32_t)n; }
    }
    wav_header(out,total); fclose(out);
    printf("MELONDS_AUDIO PASS frames=%u samples=%u path=%s\n",frames,total,argv[2]);
    return 0;
}

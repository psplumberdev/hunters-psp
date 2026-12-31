// Independent melonDS interpreter image capture for the local Hunters ROM.
// This is host evidence only; it is not linked into the PSP EBOOT.
#include "NDS.h"
#include "NDSCart.h"
#include "Args.h"
#include "Savestate.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>
#include <filesystem>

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

static bool write_ppm(const char* path, const u32* pixels)
{
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    fprintf(f, "P6\n256 192\n255\n");
    for (unsigned i=0; i<256*192; i++) {
        u32 p=pixels[i];
        /* melonDS framebuffer words are RGBA bytes in host order. */
        unsigned char rgb[3]={(unsigned char)(p&255),(unsigned char)((p>>8)&255),
                              (unsigned char)((p>>16)&255)};
        if (fwrite(rgb,1,3,f)!=3) { fclose(f); return false; }
    }
    return fclose(f)==0;
}

static void put32(std::vector<u8>& out, u32 v) {
    out.push_back((u8)(v>>24)); out.push_back((u8)(v>>16));
    out.push_back((u8)(v>>8)); out.push_back((u8)v);
}
static u32 crc32_local(const u8* p,size_t n) {
    u32 c=0xFFFFFFFFu; while(n--) { c^=*p++; for(unsigned i=0;i<8;i++) c=(c>>1)^((c&1)?0xEDB88320u:0); }
    return ~c;
}
static bool write_png(const char* path, const u32* pixels)
{
    std::vector<u8> raw; raw.reserve((256*3+1)*192);
    for (unsigned y=0;y<192;y++) { raw.push_back(0);
        for (unsigned x=0;x<256;x++) { u32 p=pixels[y*256+x];
            raw.push_back((u8)p); raw.push_back((u8)(p>>8)); raw.push_back((u8)(p>>16));
        }
    }
    /* A legal zlib stream made of stored DEFLATE blocks; avoids host image
       libraries and keeps this evidence tool dependency-light. */
    std::vector<u8> z={0x78,0x01}; size_t pos=0;
    while(pos<raw.size()) { size_t n=std::min<size_t>(65535,raw.size()-pos); bool last=pos+n==raw.size();
        z.push_back(last?1:0); u16 nn=(u16)n; z.push_back((u8)nn); z.push_back((u8)(nn>>8));
        u16 inv=(u16)~nn; z.push_back((u8)inv); z.push_back((u8)(inv>>8));
        z.insert(z.end(),raw.begin()+pos,raw.begin()+pos+n); pos+=n;
    }
    u32 adler=1,a=1,b=0; for(u8 v:raw){a=(a+v)%65521;b=(b+a)%65521;} adler=(b<<16)|a;
    put32(z,adler); u32 zsize=(u32)z.size();
    FILE* f=fopen(path,"wb"); if(!f) return false;
    const u8 sig[]={137,80,78,71,13,10,26,10}; fwrite(sig,1,8,f);
    auto chunk=[&](const char* type,const u8* data,u32 n) {
        std::vector<u8> b((u8*)type,(u8*)type+4); b.insert(b.end(),data,data+n);
        put32(b,n); /* move length before type/payload */
        std::vector<u8> c; put32(c,n); c.insert(c.end(),b.begin(),b.end()-4);
        put32(c,crc32_local(c.data()+4,c.size()-4)); fwrite(c.data(),1,c.size(),f);
    };
    u8 ihdr[13]={0,0,1,0,0,0,0,192,8,2,0,0,0}; chunk("IHDR",ihdr,13);
    chunk("IDAT",z.data(),zsize); chunk("IEND",nullptr,0);
    return fclose(f)==0;
}

static bool parse_checkpoints(const char* text, std::vector<unsigned>& out)
{
    std::stringstream ss(text); std::string item;
    while (std::getline(ss, item, ',')) {
        if (item.empty()) return false;
        char* end=nullptr; unsigned long value=strtoul(item.c_str(),&end,10);
        if (!end || *end || value==0 || value>0xFFFFFFFFul) return false;
        out.push_back((unsigned)value);
    }
    std::sort(out.begin(),out.end());
    out.erase(std::unique(out.begin(),out.end()),out.end());
    return !out.empty();
}

static bool parse_irq_probe(const char* text, unsigned& irq, unsigned& frame)
{
    if (!strncmp(text,"resume@",7)) {
        char* end=nullptr; unsigned long fv=strtoul(text+7,&end,10);
        if (!end || *end || fv==0 || fv>0xFFFFFFFFul) return false;
        irq=32; frame=(unsigned)fv; return true;
    }
    const char* sep=strchr(text,'@');
    if (!sep) return false;
    std::string a(text,sep), b(sep+1); char* end=nullptr;
    unsigned long iv=strtoul(a.c_str(),&end,10); if (!end || *end || iv>31) return false;
    end=nullptr; unsigned long fv=strtoul(b.c_str(),&end,10);
    if (!end || *end || fv==0 || fv>0xFFFFFFFFul) return false;
    irq=(unsigned)iv; frame=(unsigned)fv; return true;
}

static bool write_checkpoint(const std::string& dir, unsigned frame, NDS& nds,
                             FILE* manifest)
{
    int front=nds.GPU.FrontBuffer;
    std::string stem=dir+"/frame-"+std::to_string(frame);
    std::string top=stem+"-top", bottom=stem+"-bottom";
    if (!write_ppm((top+".ppm").c_str(),nds.GPU.Framebuffer[front][0].get()) ||
        !write_png((top+".png").c_str(),nds.GPU.Framebuffer[front][0].get()) ||
        !write_ppm((bottom+".ppm").c_str(),nds.GPU.Framebuffer[front][1].get()) ||
        !write_png((bottom+".png").c_str(),nds.GPU.Framebuffer[front][1].get())) return false;
    fprintf(manifest,"%u,%d,%08X,%08X,%u,%08X,%08X,%u,%08X,%08X,%08X,%08X,%08X,%08X,%08X,%08X,%04X,%04X,%04X,%04X,%s.png,%s.png\n",frame,front,
            nds.ARM9.CPSR,nds.ARM9.R[15],nds.ARM9.Halted,nds.ARM7.CPSR,nds.ARM7.R[15],nds.ARM7.Halted,
            nds.IME[0],nds.IE[0],nds.IF[0],nds.IME[1],nds.IE[1],nds.IF[1],
            nds.NDSCartSlot.GetROMCnt(),nds.NDSCartSlot.GetSPICnt(),
            nds.ARM9IORead16(0x04000180),nds.ARM7IORead16(0x04000180),
            nds.ARM9IORead16(0x04000184),nds.ARM7IORead16(0x04000184),
            (std::string("frame-")+std::to_string(frame)+"-top").c_str(),
            (std::string("frame-")+std::to_string(frame)+"-bottom").c_str());
    return true;
}

int main(int argc,char** argv)
{
    if (argc < 3 || argc > 6) { fprintf(stderr,"usage: %s ROM OUT [frames] [checkpoint_csv] [probe_irq@frame]\n",argv[0]); return 2; }
    unsigned frames=argc>=4?(unsigned)strtoul(argv[3],nullptr,10):120;
    std::vector<unsigned> checkpoints;
    bool checkpoint_mode=argc>=5;
    if (checkpoint_mode && !parse_checkpoints(argv[4],checkpoints)) {
        fprintf(stderr,"invalid checkpoint list: %s\n",argv[4]); return 2;
    }
    unsigned probe_irq=0, probe_frame=0;
    if (argc==6 && !parse_irq_probe(argv[5],probe_irq,probe_frame)) {
        fprintf(stderr,"invalid IRQ probe: %s (expected irq@frame)\n",argv[5]); return 2;
    }
    if (checkpoint_mode && checkpoints.back()>frames) frames=checkpoints.back();
    if (checkpoint_mode) std::filesystem::create_directories(argv[2]);
    std::vector<u8> rom; if (!read_all(argv[1],rom)) { perror(argv[1]); return 1; }
    fprintf(stderr,"capture: ROM loaded %zu bytes\n",rom.size());
    auto cart=NDSCart::ParseROM(rom.data(),(u32)rom.size());
    if (!cart) { fprintf(stderr,"melonDS could not parse ROM\n"); return 1; }
    fprintf(stderr,"capture: cart parsed\n");
    NDSArgs args; args.JIT=std::nullopt;
    auto nds=std::make_unique<NDS>(std::move(args)); nds->SetNDSCart(std::move(cart));
    nds->Reset(); fprintf(stderr,"capture: reset\n");
    nds->SetupDirectBoot(argv[1]); fprintf(stderr,"capture: direct boot\n"); nds->Start();
    FILE* manifest=nullptr;
    if (checkpoint_mode) {
        std::string path=std::string(argv[2])+"/manifest.csv";
        manifest=fopen(path.c_str(),"wb");
        if (!manifest) { perror(path.c_str()); return 1; }
        fprintf(manifest,"frame,front,arm9_cpsr,arm9_pc,arm9_halted,arm7_cpsr,arm7_pc,arm7_halted,ime9,ie9,if9,ime7,ie7,if7,romcnt,spicnt,ipcsync9,ipcsync7,ipcfifo9,ipcfifo7,top_png,bottom_png\n");
    }
    size_t next=0;
    /* Optional scripted input (M5_INPUT env), same syntax as the host
       runtime's M5_HOST_INPUT: "from-to:MASKHEX" keys or "from-to:Tx/y" touch. */
    const char* script=getenv("M5_INPUT");
    /* M5_LOAD=state[:frame] resumes a melonDS savestate (frames are then
       numbered from that frame); M5_SAVE=state writes one after the run. */
    unsigned first=1;
    if (const char* ld=getenv("M5_LOAD")) {
        std::string spec(ld), path=spec; size_t c=spec.rfind(':');
        if (c!=std::string::npos) { path=spec.substr(0,c); first=(unsigned)strtoul(spec.c_str()+c+1,nullptr,10)+1; }
        std::vector<u8> st; if (!read_all(path.c_str(),st)) { perror(path.c_str()); return 1; }
        Savestate s(st.data(),(u32)st.size(),false);
        if (s.Error || !nds->DoSavestate(&s)) { fprintf(stderr,"savestate load failed\n"); return 1; }
        fprintf(stderr,"capture: loaded %s, next frame %u\n",path.c_str(),first);
    }
    for (unsigned frame=first; frame<=frames; frame++) {
        if (script && *script) {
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
        }
        nds->RunFrame();
        if (frame==probe_frame) {
            if (probe_irq==32) {
                nds->ARM9.Halt(2);
                fprintf(stderr,"capture: diagnostic ARM9 resume at frame %u\n",frame);
            } else {
                nds->SetIRQ(0,probe_irq);
                fprintf(stderr,"capture: diagnostic ARM9 IRQ %u injected at frame %u\n",probe_irq,frame);
            }
        }
        if (checkpoint_mode && next<checkpoints.size() && frame==checkpoints[next]) {
            if (!write_checkpoint(argv[2],frame,*nds,manifest)) { if(manifest) fclose(manifest); return 1; }
            fprintf(stdout,"MELONDS_CHECKPOINT PASS frame=%u\n",frame); next++;
        }
        if ((frame%60)==0) fprintf(stderr,"capture: frame %u\n",frame);
    }
    if (const char* sv=getenv("M5_SAVE")) {
        Savestate s; if (s.Error || !nds->DoSavestate(&s)) { fprintf(stderr,"savestate save failed\n"); return 1; }
        s.Finish();
        FILE* f=fopen(sv,"wb"); if (!f || fwrite(s.Buffer(),1,s.Length(),f)!=s.Length()) { perror(sv); return 1; } fclose(f);
        fprintf(stderr,"capture: saved %s at frame %u\n",sv,frames);
    }
    if (checkpoint_mode) {
        fclose(manifest);
        if (next!=checkpoints.size()) { fprintf(stderr,"checkpoint run incomplete\n"); return 1; }
        fprintf(stdout,"MELONDS_CAPTURE PASS frames=%u checkpoints=%zu path=%s\n",frames,checkpoints.size(),argv[2]);
        return 0;
    }
    int front=nds->GPU.FrontBuffer;
    if (!write_ppm(argv[2],nds->GPU.Framebuffer[front][0].get())) return 1;
    std::string png=std::string(argv[2])+".png";
    if (!write_png(png.c_str(),nds->GPU.Framebuffer[front][0].get())) return 1;
    std::string bottom=std::string(argv[2])+".bottom.ppm";
    if (!write_ppm(bottom.c_str(),nds->GPU.Framebuffer[front][1].get())) return 1;
    if (!write_png((bottom+".png").c_str(),nds->GPU.Framebuffer[front][1].get())) return 1;
    fprintf(stdout,"MELONDS_IMAGE PASS frames=%u engine=A path=%s\n",frames,argv[2]);
    return 0;
}

/* Bounded host replay format shared by two separate executables. No CPU logic. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct {
    uint32_t regs[2][17], control, dtcm, itcm;
    uint32_t cache[8], permissions[8], region[8], irq[2][3];
} M5Fixture;
static void fixture_require(int ok,const char *why) {
    if(!ok) { fprintf(stderr,"M5 replay: %s\n",why); exit(2); }
}
static void fixture_read(const char *base,const char *name,void *out,size_t size) {
    char path[1024]; snprintf(path,sizeof(path),"%s/%s",base,name);
    FILE *f=fopen(path,"rb"); fixture_require(f!=NULL,path);
    fixture_require(fread(out,1,size,f)==size && fgetc(f)==EOF,"invalid memory image");
    fixture_require(fclose(f)==0,"close image");
}
static M5Fixture fixture_load(const char *base) {
    M5Fixture s; char path[1024],magic[32];
    snprintf(path,sizeof(path),"%s/m5-boundary-state.txt",base);
    FILE *f=fopen(path,"r"); fixture_require(f!=NULL,path);
    fixture_require(fscanf(f,"%31s",magic)==1 && !strcmp(magic,"M5_BOUNDARY_V1"),"state version");
    for(unsigned cpu=0;cpu<2;cpu++) for(unsigned r=0;r<17;r++)
        fixture_require(fscanf(f,"%x",&s.regs[cpu][r])==1,"registers");
    fixture_require(fscanf(f,"%x %x %x",&s.control,&s.dtcm,&s.itcm)==3,"CP15");
    for(unsigned i=0;i<8;i++) fixture_require(fscanf(f,"%x %x %x",
        &s.cache[i],&s.permissions[i],&s.region[i])==3,"MPU");
    for(unsigned cpu=0;cpu<2;cpu++) for(unsigned i=0;i<3;i++)
        fixture_require(fscanf(f,"%x",&s.irq[cpu][i])==1,"IRQ");
    fclose(f);
    fixture_require(s.regs[0][15]==0x02126F14 && (s.regs[0][16]&0xA0)==0x80,
        "only the captured ARM9 routine with IRQs masked is supported");
    return s;
}
static void fixture_output(const char *base,unsigned step,const uint32_t *regs,uint32_t cpsr,
    const uint32_t *irq,const void *mainram,const void *dtcm_bytes,const void *itcm_bytes) {
    char path[1024]; snprintf(path,sizeof(path),"%s/step%u.txt",base,step);
    FILE *f=fopen(path,"w"); fixture_require(f!=NULL,path);
    for(unsigned r=0;r<16;r++) fprintf(f,"%08X ",regs[r]);
    fprintf(f,"%08X",cpsr);
    for(unsigned i=0;i<6;i++) fprintf(f," %08X",irq[i]);
    fprintf(f,"\n"); fixture_require(!ferror(f) && fclose(f)==0,"write registers");
    const void *data[3]={mainram,dtcm_bytes,itcm_bytes};
    const size_t sizes[3]={0x400000,0x4000,0x8000};
    const char *names[3]={"ram","dtcm","itcm"};
    for(unsigned i=0;i<3;i++) {
        snprintf(path,sizeof(path),"%s/step%u-%s.bin",base,step,names[i]);
        f=fopen(path,"wb"); fixture_require(f!=NULL,path);
        fixture_require(fwrite(data[i],1,sizes[i],f)==sizes[i],"write memory");
        fixture_require(fclose(f)==0,"close memory");
    }
}

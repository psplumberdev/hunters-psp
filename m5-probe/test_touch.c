/* Unit check for touch_bus.h: SPI touchscreen samples, pen bit, user settings. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef PROBE_HOST_TEST
/* The optional firmware trace prints the PC; this isolated bus fixture has
   no guest CPU. Supply only the diagnostic register storage it reads. */
static struct { uint32_t R[16]; } g_cpu;
#endif
enum { NDS_ARM9=0, NDS_ARM7=1 };
static unsigned CurCPU=NDS_ARM7;
static uint32_t IF[2];
static void irq_recompute(unsigned cpu) { (void)cpu; }
#include "key_bus.h"
#include "touch_bus.h"
static int failures;
#define CHECK(c) do { if(!(c)) { printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); ++failures; } } while(0)
static unsigned read_sample(unsigned channel) {
    uint32_t v;
    spi_io_write(0x040001C0u,0x8A00u,2);           /* enable, touchscreen, hold */
    spi_io_write(0x040001C2u,0x80u|(channel<<4),1); /* command */
    spi_io_write(0x040001C2u,0,1); spi_io_read(0x040001C0u,&v); unsigned hi=(v>>16)&0xFF;
    spi_io_write(0x040001C0u,0x8200u,2);           /* last byte: release hold */
    spi_io_write(0x040001C2u,0,1); spi_io_read(0x040001C0u,&v); unsigned lo=(v>>16)&0xFF;
    return ((hi<<5)|(lo>>3))&0xFFFu;
}
int main(void) {
    touch_set(1,100,50);
    CHECK(read_sample(5)==100u*16u+8u);
    CHECK(read_sample(1)==50u*16u+8u);
    CHECK(read_sample(3)!=0u);
    CHECK(!((key_read(0x04000134u)>>16)&0x40u));
    touch_set(0,0,0);
    CHECK(((key_read(0x04000134u)>>16)&0x40u));
    CHECK(read_sample(3)==0u);
    uint32_t v; CHECK(spi_io_read(0x040001C0u,&v) && !(v&0x80u));
    uint8_t u[0x74]; firmware_user_settings(u);
    CHECK(u[0x64]==1 && u[0x58]==0x00 && u[0x59]==0x02 && u[0x5C]==0x21 && u[0x62]==0xE1);
    CHECK((u[0x72]|(u[0x73]<<8))==fw_crc16(u,0x70));
    /* calibration: screen p maps to ADC p*16 (DeSmuME formula) */
    unsigned adcw=0xE00-0x200, scrw=0xE1-0x21;
    CHECK((200u-0x21u+1u)*adcw/scrw+0x200u==200u*16u);
    /* firmware flash READ of the user-settings copy at 0x3FE00 */
    {
        uint8_t got[0x74]; unsigned cmd[4]={0x03,0x03,0xFE,0x00};
        spi_io_write(0x040001C0u,0x8900u,2);   /* enable, firmware, hold */
        for(unsigned i=0;i<4;i++) spi_io_write(0x040001C2u,cmd[i],1);
        for(unsigned i=0;i<0x74;i++) {
            if(i==0x73) spi_io_write(0x040001C0u,0x8100u,2);
            spi_io_write(0x040001C2u,0,1); spi_io_read(0x040001C0u,&v); got[i]=(uint8_t)(v>>16);
        }
        CHECK(!memcmp(got,u,0x74));
        spi_io_write(0x040001C0u,0x8900u,2);
        spi_io_write(0x040001C2u,0x03,1); spi_io_write(0x040001C2u,0x00,1); spi_io_write(0x040001C2u,0x00,1); spi_io_write(0x040001C2u,0x20,1);
        spi_io_write(0x040001C2u,0,1); spi_io_read(0x040001C0u,&v); CHECK(((v>>16)&0xFF)==0xC0);
        spi_io_write(0x040001C0u,0x8100u,2);
        spi_io_write(0x040001C2u,0,1); spi_io_read(0x040001C0u,&v); CHECK(((v>>16)&0xFF)==0x7F);
    }
    CurCPU=NDS_ARM9; CHECK(!spi_io_read(0x040001C0u,&v));
    printf(failures?"test_touch FAIL\n":"test_touch PASS\n");
    return failures!=0;
}

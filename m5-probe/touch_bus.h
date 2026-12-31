/* ARM7 SPI bus: touchscreen controller (device 2) plus firmware user settings.
   SPICNT 040001C0 / SPIDATA 040001C2. Transfers complete instantly (busy=0).
   The touchscreen ADC answers a command byte (bit 7 = start, bits 4-6 =
   channel) with a 12-bit sample spread over the next two byte reads:
   high byte = sample>>5, low byte = (sample<<3)&0xFF.
   Calibration written to the user settings maps screen pixel p to ADC p*16. */
static uint16_t spi_cnt, spi_out;
static uint8_t tsc_command, tsc_phase;
static unsigned touch_x, touch_y;  /* touch_down lives in key_bus.h */
static unsigned spi_writes, tsc_samples, touch_changes;

static void touch_set(unsigned down,unsigned x,unsigned y) {
    if(x>255u) x=255u;
    if(y>191u) y=191u;
    if(down!=touch_down || (down && (x!=touch_x || y!=touch_y))) ++touch_changes;
    touch_down=down; touch_x=x; touch_y=y;
}
static unsigned tsc_sample(unsigned channel) {
    switch(channel) {
    case 0: return 716u;                               /* temperature 1 */
    case 1: return touch_down ? touch_y*16u+8u : 0u;   /* Y */
    case 2: return 0u;                                 /* battery */
    case 3: return touch_down ? 400u+touch_x : 0u;     /* Z1 pressure */
    case 4: return touch_down ? 3000u-touch_y : 0u;    /* Z2 pressure */
    case 5: return touch_down ? touch_x*16u+8u : 0xFFFu; /* X */
    case 6: return 0u;                                 /* AUX / microphone */
    default: return 865u;                              /* temperature 2 */
    }
}
static uint16_t fw_crc16(const uint8_t *data,unsigned length) {
    uint32_t crc=0xFFFFu;
    for(unsigned i=0;i<length;i++) {
        crc^=data[i];
        for(unsigned bit=0;bit<8;bit++) crc=(crc&1u) ? (crc>>1)^0xA001u : crc>>1;
    }
    return (uint16_t)crc;
}
/* Firmware user settings normally copied to 027FFC80 by the boot firmware.
   English, nickname "PSP", default calibration (ADC = screen pixel * 16). */
static void firmware_user_settings(uint8_t out[0x74]) {
    memset(out,0,0x74);
    out[0x00]=5; out[0x02]=7; out[0x03]=6; out[0x04]=23;
    const char *name="PSP";
    for(unsigned i=0;name[i];i++) out[0x06+i*2]=(uint8_t)name[i];
    out[0x1A]=3;
    static const uint8_t cal[12]={0x00,0x02,0x00,0x02,0x21,0x21, 0x00,0x0E,0x00,0x08,0xE1,0x81};
    memcpy(out+0x58,cal,sizeof(cal));
    out[0x64]=1; out[0x65]=0xFC;
    uint16_t crc=fw_crc16(out,0x70);
    out[0x72]=(uint8_t)crc; out[0x73]=(uint8_t)(crc>>8);
}

/* Firmware flash (SPI device 1), 256 KiB, read-only model. Only the header's
   user-settings pointer and the two user-settings copies (0x3FE00, 0x3FF00)
   carry data; everything else reads 0. Commands: 03 READ, 0B FAST READ,
   05 RDSR (ready), 9F RDID; chip select ends with the hold bit clear. */
static uint8_t fw_user[0x100];
static unsigned fw_user_ready, fw_cmd, fw_count, fw_reads;
static uint32_t fw_addr;
static unsigned fw_byte(uint32_t address) {
    address&=0x3FFFFu;
    if(!fw_user_ready) { memset(fw_user,0xFF,sizeof(fw_user)); firmware_user_settings(fw_user); fw_user_ready=1; }
    if(address==0x20u) return 0xC0u;               /* user settings at 0x7FC0*8 */
    if(address==0x21u) return 0x7Fu;
    if(address==0x1Du) return 0xFFu;               /* console type: DS */
    if(address>=0x3FE00u) return fw_user[address&0xFFu];
    return 0u;
}
static unsigned fw_transfer(unsigned value,unsigned last) {
    unsigned out=0;
    if(!fw_count) { fw_cmd=value; fw_addr=0; }
    else if(fw_cmd==0x03u || fw_cmd==0x0Bu) {
        unsigned header=fw_cmd==0x03u?3u:4u;
        if(fw_count<=3u) fw_addr=(fw_addr<<8)|value;
        else if(fw_count>header) { out=fw_byte(fw_addr++); ++fw_reads; }
    } else if(fw_cmd==0x9Fu) {
        static const uint8_t id[3]={0x20,0x40,0x12};
        out=fw_count<=3u ? id[fw_count-1u] : 0xFFu;
    } else if(fw_cmd==0x05u) out=0u;                /* status: ready, not write-enabled */
    ++fw_count;
#ifdef PROBE_HOST_TEST
    if(last && getenv("M5_FW_TRACE")) fprintf(stderr,"FW cmd=%02X addr_end=%05X bytes=%u pc=%08X\n",fw_cmd,fw_addr,fw_count,g_cpu.R[15]);
#endif
    if(last) fw_count=0;
    return out;
}
static unsigned spi_transfer(unsigned value) {
    unsigned device=(spi_cnt>>8)&3u;
    ++spi_writes;
#ifdef PROBE_HOST_TEST
    { static unsigned seen; if(getenv("M5_FW_TRACE") && seen<40) { ++seen; fprintf(stderr,"SPI cnt=%04X in=%02X pc=%08X\n",spi_cnt,value,g_cpu.R[15]); } }
#endif
    if(device==1u) return fw_transfer(value,!(spi_cnt&0x0800u));
    if(device!=2u) return 0u;              /* power manager: zero */
    unsigned sample=tsc_sample((tsc_command>>4)&7u), out;
    if(tsc_phase==0u) { out=(sample>>5)&0xFFu; tsc_phase=1u; }
    else { out=(sample<<3)&0xFFu; tsc_phase=0u; }
    if(value&0x80u) { tsc_command=(uint8_t)value; tsc_phase=0u; ++tsc_samples; }
#ifdef PROBE_HOST_TEST
    if(touch_down && getenv("M5_TOUCH_TRACE")) fprintf(stderr,"TSC pc=%08X cnt=%04X in=%02X out=%02X\n",g_cpu.R[15],spi_cnt,value,out);
#endif
    return out;
}
static int spi_io_read(uint32_t address,uint32_t *value) {
    if(CurCPU!=NDS_ARM7 || address!=0x040001C0u) return 0;
    *value=(uint32_t)(spi_cnt&~0x80u)|((uint32_t)spi_out<<16);
    return 1;
}
static int spi_io_write(uint32_t address,uint32_t value,unsigned width) {
    if(CurCPU!=NDS_ARM7 || address<0x040001C0u || address>0x040001C3u) return 0;
    for(unsigned i=0;i<width;i++) {
        unsigned a=address+i, byte=(value>>(i*8u))&0xFFu;
        if(a==0x040001C0u) spi_cnt=(spi_cnt&0xFF00u)|byte;
        else if(a==0x040001C1u) spi_cnt=(spi_cnt&0x00FFu)|(byte<<8);
        else if(a==0x040001C2u && (spi_cnt&0x8000u)) spi_out=(uint16_t)spi_transfer(byte);
    }
    return 1;
}

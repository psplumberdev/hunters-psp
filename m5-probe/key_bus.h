/* Buttons plus the ARM7 pen-down bit (KEYXY bit 6, low = pressed); touch
   coordinates come from the SPI touchscreen model in touch_bus.h.
   Pressed bits follow DS KEYINPUT (0..9), then X/Y (10..11). */
static uint16_t key_pressed, key_control[2];
static unsigned touch_down;
static unsigned key_reads[2], key_changes;
static void key_reset(void) {
    key_pressed=0; key_control[0]=key_control[1]=0;
    key_reads[0]=key_reads[1]=key_changes=0;
}
static unsigned key_matches(unsigned pressed,unsigned control) {
    unsigned mask=control&0x3ffu;
    return control&0x8000u ? (pressed&mask)==mask : (pressed&mask)!=0;
}
static void key_set_pressed(unsigned pressed) {
    pressed&=0xfffu;
    if(pressed!=key_pressed) ++key_changes;
    for(unsigned cpu=0;cpu<2;cpu++) {
        unsigned control=key_control[cpu];
        if((control&0x4000u) && !key_matches(key_pressed,control) && key_matches(pressed,control)) {
            IF[cpu]|=1u<<12; irq_recompute(cpu);
        }
    }
    key_pressed=pressed;
}
static uint32_t key_read(unsigned address) {
    ++key_reads[CurCPU];
    if(address==0x04000130u)
        return (0x3ffu^(key_pressed&0x3ffu))|((uint32_t)key_control[CurCPU]<<16);
    /* ARM7 X/Y, pen state and lid open. RCNT remains unimplemented. */
    return CurCPU==NDS_ARM7 ? ((0x7fu^((key_pressed>>10)&3u))&~(touch_down?0x40u:0u))<<16 : 0;
}
static int key_write(uint32_t address,uint32_t value,unsigned width) {
    if(address<0x04000130u || address>0x04000133u) return 0;
    /* Byte lanes preserve read-only KEYINPUT and the other KEYCNT byte. */
    for(unsigned i=0;i<width;i++) {
        unsigned a=address+i;
        if(a>=0x04000132u && a<=0x04000133u) {
            unsigned shift=(a-0x04000132u)*8u;
            key_control[CurCPU]=(key_control[CurCPU]&~(0xffu<<shift))|
                (((value>>(i*8u))&0xffu)<<shift);
        }
    }
    key_control[CurCPU]&=0xc3ffu;
    return 1;
}

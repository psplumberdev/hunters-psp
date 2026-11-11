/* Direct-boot gamecard transport, adapted from pinned ndsrecomp io.cpp.
 * Normal-mode chip-ID and file-backed ROM-read commands are implemented.
 * Encrypted/write commands return an explicit unsupported result.
 * See vendor/ndsrecomp/LICENSE for upstream attribution/license. */
#ifndef M5_CARD_BUS_H
#define M5_CARD_BUS_H
#include <stdint.h>
#include <string.h>
typedef struct {
    uint32_t control, length, position, starts, words, completions;
    uint8_t pending[8], command[8];
    unsigned cpu, irq;
    uint64_t deadline;
} M5Card;
static M5Card card;
static uint8_t card_response[0x4000];
static int (*card_read_rom)(uint32_t address,uint8_t *out,unsigned length);
static void card_reset(void) {
    memset(&card,0,sizeof(card)); card.deadline=UINT64_MAX;
}
static void card_complete(uint16_t aux) {
    card.control&=~0x80000000u;
    card.irq=!!(aux&0x4000u); ++card.completions;
}
static void card_poll(uint64_t now,uint16_t aux) {
    if(card.deadline==UINT64_MAX || now<card.deadline) return;
    card.deadline=UINT64_MAX;
    if(!card.length) card_complete(aux);
    else card.control|=0x00800000u;
}
/* 0: outside device, 1: handled, -1: unsupported command/access. */
static int card_write(uint32_t a,uint32_t v,unsigned width,unsigned cpu,
                      uint64_t now,uint16_t aux) {
    if(a>=0x040001A8u && a<0x040001B0u) {
        if(a-0x040001A8u+width>8) return -1;
        for(unsigned i=0;i<width;i++) card.pending[a-0x040001A8u+i]=v>>(8*i);
        return 1;
    }
    if(a<0x040001A4u || a>=0x040001A8u) return 0;
    /* The pinned controller starts transfers through a 32-bit ROMCTRL write. */
    if(a!=0x040001A4u || width!=4) return -1;
    unsigned start=!!(v&~card.control&0x80000000u);
    card.control=(v&0xFF7F7FFFu)|(card.control&0x20800000u);
    if(!start || !(aux&0x8000u) || (aux&0x2000u)) return 1;
    memcpy(card.command,card.pending,8); card.cpu=cpu; ++card.starts;
    unsigned n=(card.control>>24)&7;
    card.length=n==0?0:n==7?4:0x100u<<n; card.position=0;
    card.control&=~0x00800000u;
    if(card.control&0x40000000u) return -1;
    if(card.command[0]==0xB7u) {
        uint32_t address=((uint32_t)card.command[1]<<24)|
            ((uint32_t)card.command[2]<<16)|((uint32_t)card.command[3]<<8)|card.command[4];
        address&=0x03FFFFFFu;
        if(address<0x8000u) address=0x8000u+(address&0x1FFu);
        memset(card_response,0,card.length);
        unsigned available=0x04000000u-address;
        if(available>card.length) available=card.length;
        if(!card_read_rom || !card_read_rom(address,card_response,available)) return -2;
    } else if(card.command[0]!=0xB8u) return -1;
    unsigned cycles=card.control&0x08000000u?8:5;
    unsigned delay=8+(card.control&0x1FFFu);
    if(card.length) delay+=((card.control>>16)&63u)+4;
    card.deadline=now+(uint64_t)cycles*delay;
    return 1;
}
static uint32_t card_data(uint64_t now,uint16_t aux) {
    card_poll(now,aux);
    if(!(card.control&0x00800000u)) return 0xFFFFFFFFu;
    uint32_t value=0x3FC2u;
    if(card.command[0]==0xB7u) {
        const uint8_t *p=card_response+card.position;
        value=(uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
    }
    card.control&=~0x00800000u; card.position+=4; ++card.words;
    if(card.position<card.length) {
        unsigned delay=4;
        if(!(card.position&0x1FFu)) delay+=(card.control>>16)&63u;
        card.deadline=now+(uint64_t)(card.control&0x08000000u?8:5)*delay;
    } else card_complete(aux);
    return value;
}
#endif

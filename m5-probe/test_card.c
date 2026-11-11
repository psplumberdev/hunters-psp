#include "card_bus.h"
#include <assert.h>
#include <stdio.h>
static uint32_t read_address;
static int read_fixture(uint32_t a,uint8_t *out,unsigned n) {
    read_address=a;
    for(unsigned i=0;i<n;i++) out[i]=(a+i)&255;
    return 1;
}
int main(void) {
    card_reset();
    card_write(0x040001A8u,0xB8,4,0,0,0xC000);
    assert(card_write(0x040001A4u,0x87000000u,4,0,100,0xC000)==1);
    assert(card.deadline==160 && !(card.control&0x00800000u));
    assert(card_data(159,0xC000)==0xFFFFFFFFu && !card.words);
    assert(card_data(160,0xC000)==0x3FC2u);
    assert(card.words==1 && card.completions==1 && card.irq);
    assert(!(card.control&0x80800000u));
    assert(card_data(161,0xC000)==0xFFFFFFFFu && card.words==1);
    card_reset(); card.pending[0]=0xB8;
    card_write(0x040001A4u,0x89020001u,4,0,0,0x8000);
    assert(card.length==512 && card.deadline==120);
    for(unsigned i=0;i<128;i++) {
        uint64_t at=card.deadline;
        assert(card_data(at-1,0x8000)==0xFFFFFFFFu);
        assert(card_data(at,0x8000)==0x3FC2u);
    }
    assert(card.words==128 && card.completions==1 && !card.irq);
    card_reset(); card.pending[0]=0xB8;
    card_write(0x040001A4u,0x80000000u,4,0,0,0xC000);
    card_poll(39,0xC000); assert(!card.completions);
    card_poll(40,0xC000); assert(card.completions==1 && card.irq);
    card_reset(); card.pending[0]=0xB8;
    card_write(0x040001A4u,0x87000000u,4,0,0,0);
    assert(!card.starts && card.deadline==UINT64_MAX);
    card_reset(); card.pending[0]=0xB8;
    card_write(0x040001A4u,0x87000000u,4,0,0,0xA000);
    assert(!card.starts && card.deadline==UINT64_MAX);
    card_reset(); card.pending[0]=0x3C;
    assert(card_write(0x040001A4u,0x81000000u,4,0,0,0x8000)==-1);
    assert(!card.words && card.deadline==UINT64_MAX);
    card_reset(); card.pending[0]=0xB7; card.pending[4]=4;
    assert(card_write(0x040001A4u,0x81000000u,4,0,0,0x8000)==-2);
    card_reset(); card.pending[0]=0xB7; card.pending[4]=4;
    card_read_rom=read_fixture;
    assert(card_write(0x040001A4u,0x81000000u,4,0,0,0x8000)==1);
    assert(read_address==0x8004u); /* low addresses redirect like the reference */
    assert(card_data(card.deadline,0x8000)==0x07060504u);
    card_reset(); card.pending[0]=0xB7;
    card.pending[1]=0xFF; card.pending[2]=0xFF; card.pending[3]=0xFF; card.pending[4]=0xFE;
    assert(card_write(0x040001A4u,0x87000000u,4,0,0,0x8000)==1);
    assert(read_address==0x03FFFFFEu);
    assert(card_data(card.deadline,0x8000)==0x0000FFFEu); /* bounded ROM tail */
    puts("CARD_TRANSPORT PASS: ready timing, repeat words, completion/IRQ, disabled/SPI guards, ROM addressing/read/failure and unsupported commands");
}

#define PROBE_HOST_TEST
#define main startup_main
#include "main.c"
#undef main
#include <assert.h>

static void setup_capture(uint32_t cap) {
    reset_test();
    bus_write_u8_slow(0x04000240u,0x80); /* A LCDC source */
    bus_write_u8_slow(0x04000243u,0x80); /* D LCDC destination */
    bus_write_u16_slow(0x05000000u,31); /* red backdrop */
    bus_write_u32_slow(0x04000064u,cap|0x80030000u);
}
static unsigned captured(unsigned offset) {
    return vram_read(0x06860000u+offset,2);
}
int main(void) {
    static const unsigned widths[]={128,256,256,256}, heights[]={128,64,128,192};
    for(unsigned size=0;size<4;size++) {
        setup_capture(size<<20);
        bus_write_u16_slow(0x0400006Cu,0x8010u); /* capture precedes master brightness */
        rom_capture_done=1; /* presentation freeze must not freeze capture */
        CurCPU=1;
        display_tick(192u*2130u);
        assert(CurCPU==1); CurCPU=0;
        assert(dispcap_completed==1 && dispcap_lines==heights[size]);
        assert(dispcap_pixels==widths[size]*heights[size]);
        assert(!(display_read(0x04000064u)&0x80000000u));
        assert(captured(0)==0x801f && captured(dispcap_pixels*2-2)==0x801f);
        assert(captured(dispcap_pixels*2)==0);
        display_tick((263u+192u)*2130u);
        assert(dispcap_completed==1); /* one-shot */
    }
    setup_capture(3u<<20);
    bus_write_u32_slow(0x04000064u,0);
    display_tick(10u*2130u);
    bus_write_u32_slow(0x04000064u,0x80330010u);
    display_tick(192u*2130u);
    assert(!dispcap_completed && !dispcap_pixels && (display_read(0x04000064u)>>31));
    display_tick((263u+192u)*2130u);
    assert(dispcap_completed==1 && dispcap_pixels==256u*192u);

    setup_capture(0);
    display_tick(2130u);
    bus_write_u16_slow(0x05000000u,0x03e0u);
    display_tick(4260u);
    assert(captured(0)==0x801fu && captured(256)==0x83e0u); /* live scanlines */
    CurCPU=1;
    bus_write_u32_slow(0x04000064u,0); /* ARM7 cannot cancel capture */
    CurCPU=0; assert(display_read(0x04000064u)&0x80000000u);

    setup_capture((3u<<18)|(3u<<20)); /* destination offset/wrap */
    display_tick(192u*2130u);
    assert(captured(0x18000)==0x801f && captured(0x1fffe)==0x801f);
    assert(captured(0)==0x801f && captured(0xfffe)==0x801f && captured(0x10000)==0);
    /* Captured physical storage must be visible after remapping to BG VRAM. */
    bus_write_u8_slow(0x04000243u,0x81u);
    assert(vram_read(0x06000000u,2)==0x801f);

    setup_capture(1u<<29); /* B-only, read offset honoured outside LCDC display mode */
    bus_write_u16_slow(0x06808000u,0xfc00u);
    bus_write_u32_slow(0x04000064u,0xa4030000u);
    display_tick(2130u);
    assert(captured(0)==0xfc00u);
    setup_capture((1u<<29)|(1u<<26));
    bus_write_u32_slow(0x04000000u,2u<<16);
    bus_write_u16_slow(0x06800000u,0x83e0u);
    bus_write_u16_slow(0x06808000u,0xfc00u);
    display_tick(2130u);
    assert(captured(0)==0x83e0u); /* LCDC display ignores B read offset */

    setup_capture(1u<<29);
    bus_write_u32_slow(0x04000000u,3u<<18); /* B source and destination both D */
    bus_write_u16_slow(0x06860000u,0xfc00u);
    bus_write_u16_slow(0x06860002u,0x83e0u);
    display_tick(2130u);
    assert(captured(0)==0xfc00u && captured(2)==0x83e0u);

    setup_capture(1u<<24); /* 3D-only: transparent pixels keep color but no alpha */
    gx3d_displayed[0]=0x83e0; gx3d_displayed_alpha[0]=7;
    gx3d_displayed[1]=0x801f; gx3d_displayed_alpha[1]=0;
    display_tick(2130u);
    assert(captured(0)==0x83e0 && captured(2)==0x001f);
    for(unsigned mode=2;mode<4;mode++) {
        setup_capture((mode<<29)|8u|(8u<<8));
        bus_write_u16_slow(0x06800000u,0xfc00u);
        bus_write_u16_slow(0x06800002u,0x7c00u); /* B alpha zero */
        display_tick(2130u);
        assert(captured(0)==0xc010u && captured(2)==0x8010u); /* rounding */
    }
    setup_capture((2u<<29)|31u|(31u<<8));
    bus_write_u16_slow(0x06800000u,0x801fu);
    display_tick(2130u); assert(captured(0)==0x801fu); /* coefficient/color clamp */
    setup_capture(2u<<29);
    display_tick(2130u); assert(captured(0)==0); /* zero coefficients clear alpha */

    setup_capture(1u<<29);
    bus_write_u8_slow(0x04000240u,0x81u);
    display_tick(2130u); assert(captured(0)==0); /* B must be LCDC */
    setup_capture(0);
    bus_write_u8_slow(0x04000243u,0x81u);
    display_tick(192u*2130u); assert(!dispcap_pixels && dispcap_completed==1);
    setup_capture(0);
    bus_write_u32_slow(0x04000000u,0x80u);
    display_tick(192u*2130u); assert(!dispcap_pixels && dispcap_completed==1);
    setup_capture((1u<<29)|(1u<<25));
    display_tick(2130u); assert(captured(0)==0 && (dispcap_unsupported&128u));
    reset_test(); assert(!dispcap_writes && !dispcap_completed && !dispcap_unsupported);
    puts("DISPLAY_CAPTURE PASS: sizes, latch, completion, skipped presentation, pre-brightness composite, 3D alpha, B offsets, blend, wrap, mapping, FIFO diagnostic");
    return 0;
}

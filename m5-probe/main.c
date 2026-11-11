/* M5 startup boundary diagnostic. Partial runtime, approximate timing. */
#ifndef PROBE_HOST_TEST
#include <pspkernel.h>
#include <pspsysmem.h>
#include <pspthreadman.h>
#include <pspdebug.h>
#include <pspdisplay.h>
#include <pspctrl.h>
PSP_MODULE_INFO("MPH_M5_CALL", 0, 2, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER);
PSP_MAIN_THREAD_STACK_SIZE_KB(128);
PSP_HEAP_SIZE_KB(1024);
#endif
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#ifdef PROBE_HOST_TEST
#include <sys/time.h>
#endif
#define NDS_RUNTIME_ABI_SHIMS 1
#include "runtime_arm.h"
#include "cart_backup.h"
#include "card_bus.h"
#define M5_BANK(cpu,start,end,thumb,fn) extern void fn(void);
#include "startup_banks.inc"
#include "overlay0_banks.inc"
#undef M5_BANK

ArmCpuState g_cpu;
NdsCpu g_nds_active;
NdsBusFastWin g_busf_main, g_busf_itcm, g_busf_dtcm;
NdsBusFastWin g_busf_wram_lo[2], g_busf_wram_hi[2];
uint32_t g_busf_itcm_limit, g_busf_dtcm_base, g_busf_dtcm_limit;
uint32_t g_last_data_addr[2], g_memt_itcm_limit, g_memt_dtcm_base, g_memt_dtcm_size;
uint8_t g_cp15_dcache_page[1u<<17], g_cp15_icache_page[1u<<17];
uint32_t g_cp15_class_ready, g_cp15_timing_generation, g_arm9_code_pub_gen;
uint32_t g_arm9_code_class_shift, g_arm9_itcm_code_limit;
uint64_t g_insn_count[2];
unsigned long long g_runtime_cycles, g_nds_fast_limit;
unsigned char g_nds_unwinding;
uint32_t g_insn_hook_armed, g_runtime_deep_trace, g_runtime_live_transfer_trace;
uint32_t g_last_code_pc[2];
static uint32_t last_bad_addr;

/* Clock units follow the DS-mode relationship used by melonDS RunFrame.
   Individual instruction/memory costs below are diagnostic approximations. */
static unsigned long long ARM9Timestamp, ARM9Target, ARM7Timestamp, ARM7Target;
static unsigned long long SysTimestamp, FrameTarget = 1024;
static unsigned CurCPU, ARM9ClockShift = 1;
static unsigned instruction_limit=4096;
static unsigned long long bios_delay[2];
static ArmCpuState cpus[2];
static unsigned done[2], slices[2], yields[2], writes[2], sends[2], receives[2];
/* DS main RAM: 4 MiB at 0x02000000. */
static uint32_t ram[0x400000/4], dtcm[0x4000/4];
static uint8_t itcm[0x8000];
#define ARM7_WRAM_IMAGE_BASE 0x037F8000u
#define ARM7_WRAM_IMAGE_SIZE 0x00018000u
static uint8_t arm7_wram[ARM7_WRAM_IMAGE_SIZE];
static int arm7_wram_contains(uint32_t a, unsigned n) {
    return a >= ARM7_WRAM_IMAGE_BASE && a - ARM7_WRAM_IMAGE_BASE <= ARM7_WRAM_IMAGE_SIZE - n;
}
static uint8_t *arm7_wram_ptr(uint32_t a) { return arm7_wram + (a - ARM7_WRAM_IMAGE_BASE); }
static uint32_t palette_ram[0x800/4], oam_ram[0x800/4], IF[2], IE[2], IME[2];
static uint16_t video_power;
static uint16_t ipcsync[2];
static unsigned event_count;
static unsigned long long event_delivered;
static unsigned startup_irq_fired;
/* The forced interrupt is a unit-test fixture, never a startup event. */
static unsigned force_irq_fixture;
static unsigned faults, rejected_entries, dispatches[2], ime_writes[2];
static unsigned arm7_call_8b50_entries, arm7_call_8b50_returns;
static unsigned arm9_call_663c4_entries, arm9_call_663c4_returns;
static unsigned archive_call_entries, archive_call_returns;
static unsigned overlay_dispatches;
static unsigned graphics_display_writes, graphics_palette_writes, graphics_vram_writes, graphics_oam_writes;
static uint32_t first_display_addr, first_vram_addr, first_vram_value;
static unsigned rom_image_ready, rom_image_engine;
static void render_frame_boundary(void);
static void dma_trigger(unsigned cpu,unsigned mode);
static uint32_t irq_pending[2], irq_accepts[2], first_pc, first_cpu;
static uint32_t irq_trace_entry, irq_trace_handler, irq_trace_return;
static uint32_t irq_trace_vector, irq_trace_handler_pc;
/* HLE BIOS return token, not an address backed by BIOS instructions. */
#define IRQ_BIOS_RETURN 0xFFFFFE00u
static unsigned irq_wrapper_active[2];
static uint32_t irq_frame_sp[2];
static void irq_bios_return(void);
static uint32_t fault_pc;
static uint32_t executed_pc[2];
static uint32_t recent_pc[2][16], recent_count[2];
static uint32_t read_pc[2], read_addr[2], read_value[2];
static const char *fault_reason = "NONE";
static FILE *log_file, *cartridge_file;

/* Wall-clock benchmark timing deliberately brackets only the bounded startup
   diagnostic: it excludes log/file-open and user interaction.  Guest-cycle
   timestamps are emulated time, so they must never be used as throughput. */
static unsigned long long benchmark_time_us(void) {
#ifdef PROBE_HOST_TEST
    struct timeval now;
    gettimeofday(&now, NULL);
    return (unsigned long long)now.tv_sec * 1000000ull + (unsigned long long)now.tv_usec;
#else
    return (unsigned long long)sceKernelGetSystemTimeWide();
#endif
}
static int cartridge_read(uint32_t address,uint8_t *out,unsigned length) {
    return cartridge_file && !fseek(cartridge_file,(long)address,SEEK_SET) &&
        fread(out,1,length,cartridge_file)==length;
}
static unsigned return_depth;
static uint32_t return_stack[64];
static unsigned return_depth_cpu[2];
static uint32_t return_stack_cpu[2][64];
/* Partial CP15 state, following the pinned runner; unsupported mappings stop. */
static uint32_t cp15_control;
static uint32_t cp15_itcm_region, cp15_dtcm_region;
static int dtcm_contains(uint32_t a,unsigned width) {
    uint32_t base=cp15_dtcm_region&0xFFFFF000u;
    return CurCPU==NDS_ARM9 && (cp15_control&(1u<<16)) &&
        a>=base && a-base<=sizeof(dtcm)-width;
}
static uint32_t cp15_cache_cfg[8], cp15_access_perm[8], cp15_mpu_region[8];
static int itcm_contains(uint32_t a) {
    unsigned shift=(cp15_itcm_region>>1)&31u;
    uint64_t span=512ull<<shift;
    return CurCPU==NDS_ARM9 && (cp15_control&(1u<<18)) &&
        a<0x02000000u && a<span;
}
static void itcm_write(uint32_t a,uint32_t v,unsigned width) {
    a&=~(width-1u);
    for(unsigned i=0;i<width;i++) itcm[(a+i)&0x7FFFu]=(uint8_t)(v>>(i*8u));
    ++writes[CurCPU];
}
#if !defined(PROBE_HOST_TEST)
/* These words are the ROM-backed ARM9 literal pool at 0x02004B14. They are
   copied from the verified AMHE rev-0 image in the shared folder. */
#endif
static int arm9_literal(uint32_t a, uint32_t *out) {
    static const uint32_t setup[] = {
        0x027E0000u, 0x00001000u, 0x05000000u, 0x07000000u,
        0x02004B4Cu,
    };
    static const uint32_t words[] = {
        0x000F9005u, 0x04000033u, 0x0200002Du, 0x027E0021u,
        0x08000035u, 0x027E0000u, 0x0100002Fu, 0xFFFF001Du,
        0x027FF017u, 0x05100011u, 0x15111011u, 0x0005707Du,
    };
    if (a >= 0x020048FCu && a < 0x02004910u && !(a & 3u)) {
        *out = setup[(a - 0x020048FCu) >> 2]; return 1;
    }
    if (a >= 0x02004B14u && a < 0x02004B44u && !(a & 3u)) {
        *out = words[(a - 0x02004B14u) >> 2]; return 1;
    }
    if (a == 0x02004A54u) { *out = 0x02004B4Cu; return 1; }
    return 0;
}
static int arm7_literal(uint32_t a, uint32_t *out) {
    static const uint32_t words[] = {
        0x023801B0u, 0x0380FF00u, 0x0380FFC0u, 0x0380FF80u,
        0x00000400u, 0x023FE940u, 0x027FFA80u, 0x023FE904u,
        0x02380198u, 0x0380FFFCu, 0x037FB8DCu, 0x037F845Cu,
        0xFFFF0000u,
    };
    if (a < 0x023800CCu || a >= 0x02380100u || (a & 3u)) return 0;
    *out = words[(a - 0x023800CCu) >> 2];
    return 1;
}
#define ENTRY9 0x02004800u
#define ENTRY7 0x02380000u
#define RETURN9 0x0200F000u
#define RETURN7 0x0380F000u
#define RAM_BASE 0x02000000u
#define FIFO_SEND 0x04000188u
#define FIFO_RECV 0x04100000u
#define FIFO_CNT  0x04000184u
#define RECV_IRQ (1u << 18)

/* Two directional queues. Control/error/last-received state is per CPU. */
typedef struct { uint32_t words[16], last; unsigned head, count, error; } Queue;
static Queue queues[2]; /* indexed by sending CPU */
static uint16_t fifo_control[2];

static void report(const char *fmt, ...) {
    char line[240]; va_list ap;
    va_start(ap,fmt); vsnprintf(line,sizeof(line),fmt,ap); va_end(ap);
#ifdef PROBE_HOST_TEST
    fputs(line,stdout);
#else
    pspDebugScreenPrintf("%s",line);
#endif
    if(log_file) { fputs(line,log_file); fflush(log_file); }
}
static void fault(const char *why, uint32_t pc) {
    if(!faults) { fault_reason=why; fault_pc=pc; first_pc=executed_pc[CurCPU] ? executed_pc[CurCPU] : g_cpu.R[15]; first_cpu=CurCPU; }
    ++faults; g_nds_unwinding=1;
}
#include "vram_bus.h"
/* Two independent 1 KiB engine windows, mirrored through their bus regions.
   Match runner/src/vram.cpp: ARM7 has no palette/OAM access, ARM9 byte
   stores are ignored, and POWCNT1 gates each engine's palette/OAM RAM. */
static int video_ram_region(uint32_t a) { return (a>>24)==5u || (a>>24)==7u; }
static uint32_t video_ram_read(uint32_t a) {
    if(CurCPU!=NDS_ARM9 || !(video_power & ((a&0x400u)?0x200u:2u))) return 0;
    return ((a>>24)==5u?palette_ram:oam_ram)[(a&0x7FCu)>>2];
}
static void video_ram_write(uint32_t a,uint32_t v,unsigned width) {
    if(CurCPU!=NDS_ARM9 || width==1 || !(video_power & ((a&0x400u)?0x200u:2u))) return;
    uint32_t *p=&((a>>24)==5u?palette_ram:oam_ram)[(a&0x7FCu)>>2];
    if(width==4) *p=v;
    else { unsigned shift=(a&2u)*8u; *p=(*p&~(0xFFFFu<<shift))|((v&0xFFFFu)<<shift); }
    if((a>>24)==5u) ++graphics_palette_writes; else ++graphics_oam_writes;
    ++writes[CurCPU];
}
static int video_power_write(uint32_t a,uint32_t v,unsigned width) {
    if(a!=0x04000304u && a!=0x04000305u) return 0;
    /* POWCNT1 is an ARM9-owned control register.  ARM7 accesses are
       harmless/open on hardware; do not turn them into a startup fault. */
    if(CurCPU!=NDS_ARM9) return 1;
    if(width==1) {
        unsigned shift=(a&1u)*8u;
        video_power=(video_power&~(0xFFu<<shift))|((v&0xFFu)<<shift);
    } else video_power=v;
    video_power&=0x820Fu;
    return 1;
}
static int is_display_register(uint32_t a) {
    return (a>=0x04000000u && a<0x04000070u) ||
        (a>=0x04001000u && a<0x04001070u);
}
/* Pinned runner/src/io.cpp irq_recompute and IME write semantics. */
static void irq_recompute(unsigned cpu) {
    irq_pending[cpu] = (IME[cpu] & 1u) ? (IE[cpu] & IF[cpu]) : 0u;
    g_nds_fast_limit = 0;
}
#include "display_bus.h"
#include "dma_bus.h"
#include "render2d.h"
#include "present_psp.h"
static void render_frame_boundary(void) {
    if(rom_image_ready) return;
    render_snapshot();
    for(unsigned engine=0;engine<2;engine++)
        if(!render_unsupported[engine] && render_nonuniform[engine] && graphics_vram_writes) {
            rom_image_ready=1; rom_image_engine=engine; break;
        }
}
static int ipcsync_write(uint32_t a,uint32_t value,unsigned width) {
    if(a<0x04000180u || a>0x04000183u) return 0;
    if(a==0x04000180u && width==1) return 1; /* input nibble is read-only */
    if(a==0x04000181u) value<<=8;
    else if(a!=0x04000180u) return 1;
    ipcsync[CurCPU]=value&0x4F00u;
    if((value&0x2000u) && (ipcsync[CurCPU^1]&0x4000u)) {
        IF[CurCPU^1]|=0x10000u; irq_recompute(CurCPU^1);
    }
    return 1;
}
static int ime_write(uint32_t a, uint32_t value) {
    if (a != 0x04000208u) return 0;
    IME[CurCPU] = value & 1u;
    ++ime_writes[CurCPU]; ++writes[CurCPU];
    irq_recompute(CurCPU);
    return 1;
}
static int send_word(unsigned cpu, uint32_t value) {
    Queue *q=&queues[cpu];
    if(!(fifo_control[cpu]&0x8000u)) return 1;
    if(q->count==16) { q->error=1; return 0; }
    unsigned was_empty=!q->count;
    q->words[(q->head+q->count)&15]=value;
    ++q->count; ++sends[cpu];
    if(was_empty && (fifo_control[cpu^1]&0x400u)) {
        IF[cpu^1]|=RECV_IRQ; irq_recompute(cpu^1);
    }
    return 1;
}
static uint32_t recv_word(unsigned cpu) {
    Queue *q=&queues[cpu^1];
    if(!q->count) { queues[cpu].error=1; return queues[cpu].last; }
    queues[cpu].last=q->words[q->head];
    /* DSVita ipc_fifo_recv: disabled reads peek without consuming. */
    if(fifo_control[cpu]&0x8000u) {
        q->head=(q->head+1)&15; --q->count; ++receives[cpu];
        if(!q->count && (fifo_control[cpu^1]&4u)) {
            IF[cpu^1]|=1u<<17; irq_recompute(cpu^1);
        }
    }
    return queues[cpu].last;
}
static uint32_t fifo_status(unsigned cpu) {
    Queue *tx=&queues[cpu], *rx=&queues[cpu^1];
    return fifo_control[cpu] | (tx->error?0x4000u:0u) |
        (!tx->count?1u:0u) | (tx->count==16?2u:0u) |
        (!rx->count?0x100u:0u) | (rx->count==16?0x200u:0u);
}
/* Adapted from pinned ndsrecomp io.cpp fifocnt_write; DSVita ipc.rs
   independently models enable-edge IRQs and masked control writes. */
static int fifo_control_write(uint32_t a,uint32_t v,unsigned width) {
    if(a<FIFO_CNT || a>=FIFO_CNT+4u) return 0;
    unsigned shift=(a-FIFO_CNT)*8u;
    uint32_t mask=(width==1?0xFFu:width==2?0xFFFFu:0xFFFFFFFFu);
    mask=(mask<<shift)&0xFFFFu; v=(v<<shift)&mask;
    unsigned cpu=CurCPU; uint16_t old=fifo_control[cpu];
    uint16_t next=(old&~mask)|(v&0x8404u);
    if(v&8u) { queues[cpu].count=0; queues[cpu].head=0; }
    if(v&0x4000u) queues[cpu].error=0;
    fifo_control[cpu]=next;
    if((next&4u) && !(old&4u) && !queues[cpu].count) IF[cpu]|=1u<<17;
    if((next&0x400u) && !(old&0x400u) && queues[cpu^1].count) IF[cpu]|=RECV_IRQ;
    irq_recompute(cpu);
    return 1;
}
static void card_update(void) {
    card_poll(CurCPU?g_runtime_cycles:g_runtime_cycles>>1,backup.control);
    if(card.irq) { IF[card.cpu]|=1u<<19; irq_recompute(card.cpu); card.irq=0; }
}
static int card_io_write(uint32_t a,uint32_t value,unsigned width) {
    int result=card_write(a,value,width,CurCPU,
        CurCPU?g_runtime_cycles:g_runtime_cycles>>1,backup.control);
    if(result<0) fault(result==-2?"CARD_ROM_READ":"UNSUPPORTED_CARD_TRANSFER",a);
    return result!=0;
}
static uint32_t read_word(uint32_t a) {
    card_update();
    if(a>=0x040000B0u && a<0x040000F0u) return dma_read(a);
    if(is_display_register(a)) return display_read(a);
    if(a==0x04000130u) return 0x03FFu; /* released buttons */
    if(a==0x04000134u) return CurCPU==NDS_ARM7?0x007F0000u:0; /* pen up, lid open */
    if(a==0x040001A4u) return card.control;
    if(a==0x04100010u) {
        uint32_t value=card_data(CurCPU?g_runtime_cycles:g_runtime_cycles>>1,backup.control);
        card_update(); return value;
    }

    if(a==0x040001A0u) return backup_read(CurCPU?g_runtime_cycles:g_runtime_cycles>>1);
    if(a < 0x00001000u) return 0; /* unmapped/null bus reads are open */
    if(a >= 0x08000000u && a < 0x0A000000u) return 0; /* card ROM window */
    if(itcm_contains(a)) { uint32_t value; memcpy(&value,itcm+(a&0x7FFCu),4); return value; }
    if(a==0x04000180u) return ipcsync[CurCPU]|((ipcsync[CurCPU^1]>>8)&15u);
    if(a>=0x04000240u && a<=0x04000248u && !(a&3u)) {
        uint32_t value=0;
        for(unsigned i=0;i<4;i++) value|=(uint32_t)vram_control_read(a+i)<<(i*8u);
        return value;
    }
    if(a==0x04000304u && CurCPU==NDS_ARM9) return video_power;
    if(a==0x04000300u) return 0; /* POSTFLG: direct-boot status register. */
    if(a==0x04000208u) return IME[CurCPU];
    if(a==0x04000210u) return IE[CurCPU];
    if(a==0x04000214u) return IF[CurCPU];
    if(a==0x04000216u) return CurCPU==NDS_ARM9 ? (IF[CurCPU]>>16) : 0;
    if(a==FIFO_CNT) return fifo_status(CurCPU);
    if(a==FIFO_RECV) return recv_word(CurCPU);
    { uint32_t literal; if (arm9_literal(a, &literal) || arm7_literal(a, &literal)) return literal; }
    if(arm7_wram_contains(a,4) && !(a&3u)) { uint32_t v; memcpy(&v,arm7_wram_ptr(a),4); return v; }
    if(dtcm_contains(a,4) && !(a&3u)) return dtcm[(a-(cp15_dtcm_region&0xFFFFF000u))>>2];
    if(video_ram_region(a)) return video_ram_read(a);
    if((a>>24)==6u) return vram_read(a,4);
    if(a>=RAM_BASE && a<0x03000000u && !(a&3)) return ram[((a-RAM_BASE)&0x3FFFFFu)/4];
    /* Unimplemented ARM7 peripheral reads are open/zero in this diagnostic
       runtime.  Keep the modeled timer/IRQ/IPC/VRAM registers above ahead of
       this fallback so missing timing services remain visible. */
    if(a>=0x04000000u && a<0x04010000u && !(a&3u)) return 0;
    last_bad_addr=a; fault("BAD_READ",a); return 0;
}
uint32_t bus_read_u32_slow(uint32_t a) {
    uint32_t value=read_word(a);
    read_pc[CurCPU]=g_cpu.R[15]; read_addr[CurCPU]=a; read_value[CurCPU]=value;
    return value;
}
uint16_t bus_read_u16_slow(uint32_t a) {
    uint32_t w=bus_read_u32_slow(a & ~3u);
    return (uint16_t)((w >> ((a&2u)*8u)) & 0xFFFFu);
}
uint8_t bus_read_u8_slow(uint32_t a) {
    uint32_t w=bus_read_u32_slow(a & ~3u);
    return (uint8_t)((w >> ((a&3u)*8u)) & 0xFFu);
}
void bus_write_u32_slow(uint32_t a,uint32_t v) {
    if(dma_write(a,v,4)) return;
    if(display_write(a,v,4)) return;
    if(card_io_write(a,v,4)) return;
    if(backup_write(a,v,4,CurCPU?g_runtime_cycles:g_runtime_cycles>>1)) return;
    if(itcm_contains(a)) { itcm_write(a,v,4); return; }
    if(ipcsync_write(a,v,4)) return;
    if(fifo_control_write(a,v,4)) return;
    if(video_power_write(a,v,4)) return;
    if(vram_control_write(a,v,4)) return;
    if(ime_write(a,v)) return;
    if(a==0x04000210u) { IE[CurCPU]=v; irq_recompute(CurCPU); return; }
    if(a==0x04000214u) { IF[CurCPU]&=~v; irq_recompute(CurCPU); return; }
    if(a==FIFO_SEND) { send_word(CurCPU,v); return; }
    if(arm7_wram_contains(a,4) && !(a&3u)) { memcpy(arm7_wram_ptr(a),&v,4); ++writes[CurCPU]; return; }
    if(dtcm_contains(a,4) && !(a&3u)) { dtcm[(a-(cp15_dtcm_region&0xFFFFF000u))>>2]=v; ++writes[CurCPU]; return; }
    if(video_ram_region(a)) { video_ram_write(a,v,4); return; }
    if((a>>24)==6u) { vram_write(a,v,4); return; }
    if(a>=RAM_BASE && a<0x03000000u && !(a&3)) {
        ram[((a-RAM_BASE)&0x3FFFFFu)/4]=v; ++writes[CurCPU]; return;
    }
    if(a>=0x04000000u && a<0x04000300u && !(a&3u)) { if(is_display_register(a)) { if(!graphics_display_writes) first_display_addr=a; ++graphics_display_writes; } ++writes[CurCPU]; return; }
    if(a>=0x04000000u && a<0x05000000u) { ++writes[CurCPU]; return; }
    fault("BAD_WRITE",a);
}
void bus_write_u16_slow(uint32_t a,uint16_t v) {
    if(dma_write(a,v,2)) return;
    if(display_write(a,v,2)) return;
    if(card_io_write(a,v,2)) return;
    if(backup_write(a,v,2,CurCPU?g_runtime_cycles:g_runtime_cycles>>1)) return;
    if(itcm_contains(a)) { itcm_write(a,v,2); return; }
    if(ipcsync_write(a,v,2)) return;
    if(fifo_control_write(a,v,2)) return;
    if(video_power_write(a,v,2)) return;
    if(vram_control_write(a,v,2)) return;
    if(ime_write(a,v)) return;
    if(a==0x04000210u) { IE[CurCPU]=(IE[CurCPU]&0xFFFF0000u)|v; irq_recompute(CurCPU); return; }
    if(a==0x04000212u) { IE[CurCPU]=(IE[CurCPU]&0x0000FFFFu)|((uint32_t)v<<16); irq_recompute(CurCPU); return; }
    if(a==0x04000214u) { IF[CurCPU]&=~(uint32_t)v; irq_recompute(CurCPU); return; }
    if(a==0x04000216u && CurCPU==NDS_ARM9) { IF[CurCPU]&=~((uint32_t)v<<16); irq_recompute(CurCPU); return; }
    if(arm7_wram_contains(a,2) && !(a&1u)) {
        uint8_t *p=arm7_wram_ptr(a); p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8);
        ++writes[CurCPU]; return;
    }
    if(dtcm_contains(a,2) && !(a&1u)) {
        uint32_t *p=&dtcm[(a-(cp15_dtcm_region&0xFFFFF000u))>>2]; unsigned sh=(a&2u)*8u;
        *p=(*p & ~(0xFFFFu<<sh)) | ((uint32_t)v<<sh); ++writes[CurCPU]; return;
    }
    if(video_ram_region(a)) { video_ram_write(a,v,2); return; }
    if((a>>24)==6u) { vram_write(a,v,2); return; }
    if(a>=0x04000000u && a<0x04000300u && !(a&1u)) { if(is_display_register(a)) { if(!graphics_display_writes) first_display_addr=a; ++graphics_display_writes; } ++writes[CurCPU]; return; }
    if(a>=RAM_BASE && a<0x03000000u && !(a&1u)) {
        uint32_t *p=&ram[((a-RAM_BASE)&0x3FFFFFu)/4]; unsigned sh=(a&2u)*8u;
        *p=(*p & ~(0xFFFFu<<sh)) | ((uint32_t)v<<sh); ++writes[CurCPU]; return;
    }
    if(a>=0x04000000u && a<0x05000000u) { ++writes[CurCPU]; return; }
    fault("BAD_WRITE",a);
}
void bus_write_u8_slow(uint32_t a,uint8_t v) {
    if(dma_write(a,v,1)) return;
    if(display_write(a,v,1)) return;
    if(card_io_write(a,v,1)) return;
    if(backup_write(a,v,1,CurCPU?g_runtime_cycles:g_runtime_cycles>>1)) return;
    if(itcm_contains(a)) { itcm_write(a,v,1); return; }
    if(ipcsync_write(a,v,1)) return;
    if(fifo_control_write(a,v,1)) return;
    if(video_power_write(a,v,1)) return;
    if(vram_control_write(a,v,1)) return;
    if(ime_write(a,v)) return;
    if(a>=0x04000210u && a<=0x04000213u) {
        uint32_t *p=&IE[CurCPU]; unsigned sh=(a&3u)*8u; *p=(*p&~(0xFFu<<sh))|((uint32_t)v<<sh); irq_recompute(CurCPU); return;
    }
    if(a>=0x04000214u && a<=0x04000217u) {
        if(a<0x04000216u || CurCPU==NDS_ARM9) IF[CurCPU]&=~((uint32_t)v<<((a&3u)*8u)); irq_recompute(CurCPU); return;
    }
    if(arm7_wram_contains(a,1)) { *arm7_wram_ptr(a)=v; ++writes[CurCPU]; return; }
    if(dtcm_contains(a,1)) {
        uint32_t *p=&dtcm[(a-(cp15_dtcm_region&0xFFFFF000u))>>2]; unsigned sh=(a&3u)*8u;
        *p=(*p & ~(0xFFu<<sh)) | ((uint32_t)v<<sh); ++writes[CurCPU]; return;
    }
    if(video_ram_region(a)) { video_ram_write(a,v,1); return; }
    if((a>>24)==6u) { vram_write(a,v,1); return; }
    if(a>=0x04000000u && a<0x04000300u) { if(is_display_register(a)) { if(!graphics_display_writes) first_display_addr=a; ++graphics_display_writes; } ++writes[CurCPU]; return; }
    if(a>=0x04000300u && a<0x04000600u) { ++writes[CurCPU]; return; }
    if(a>=RAM_BASE && a<0x03000000u) {
        ((uint8_t *)ram)[(a-RAM_BASE)&0x3FFFFFu]=v; ++writes[CurCPU]; return;
    }
    if(a>=0x04000000u && a<0x05000000u) { ++writes[CurCPU]; return; }
    fault("BAD_WRITE",a);
}
uint32_t runtime_mem_cycles_slow(uint32_t a,uint32_t w,uint32_t s) {(void)a;(void)w;(void)s;return 1;}
uint32_t runtime_code_cycles(uint32_t pc) {(void)pc;return 1;}
uint32_t arm9_refill_cycles(uint32_t pc) {(void)pc;return 1;}
uint32_t arm7_refill_cycles(uint32_t pc) {(void)pc;return 3;}
uint32_t arm7_cycle_combine(uint32_t flat,uint32_t data,uint32_t load,uint32_t internal) {
    (void)data;(void)load;(void)internal;return flat;
}
void runtime_tick_slow(uint32_t c) { g_runtime_cycles+=c; }
void runtime_irq(uint32_t return_address);
void runtime_exception_return(uint32_t pc);
bool runtime_should_yield_slow(void) {
    card_update();
    unsigned long long target=CurCPU?ARM7Target:ARM9Target;
    if(faults) return true;
    if(irq_pending[CurCPU] && !(g_cpu.cpsr & CPSR_I_BIT)) { runtime_irq(g_cpu.R[15]); return true; }
    if(g_insn_count[CurCPU]>=instruction_limit) { fault("INSN_LIMIT",g_cpu.R[15]); return true; }
    if(g_runtime_cycles>=target) { g_nds_unwinding=1; return true; }
    return false;
}
bool runtime_slice_yield(void) { return runtime_should_yield_slow(); }
void runtime_insn_slow(void) {
    if(CurCPU==NDS_ARM9 && g_cpu.R[15]==0x0208B650u) ++archive_call_entries;
    if(CurCPU==NDS_ARM9 && g_cpu.R[15]==0x0208B654u) ++archive_call_returns;
    if(CurCPU==NDS_ARM9 && g_cpu.R[15]==0x020663C4u) ++arm9_call_663c4_entries;
    if(CurCPU==NDS_ARM9 && g_cpu.R[15]==0x020083B8u) ++arm9_call_663c4_returns;
    if(CurCPU==NDS_ARM7 && g_cpu.R[15]==0x027E8B50u) ++arm7_call_8b50_entries;
    if(CurCPU==NDS_ARM7 && g_cpu.R[15]==0x027E8850u) ++arm7_call_8b50_returns;
    executed_pc[CurCPU]=g_cpu.R[15];
    recent_pc[CurCPU][recent_count[CurCPU]++ & 15u]=g_cpu.R[15];
}
void arm_set_nzc_logic(uint32_t r,uint32_t c) {
    g_cpu.cpsr=(g_cpu.cpsr&~(CPSR_N_BIT|CPSR_Z_BIT|CPSR_C_BIT)) |
        (r&0x80000000u) | (r?0:CPSR_Z_BIT) | (c?CPSR_C_BIT:0);
}
int runtime_call_should_return(uint32_t pc) {
    uint32_t key=(pc&~1u)|((g_cpu.cpsr&CPSR_T_BIT)?1u:0u);
    /* Match ndsrecomp's return-hint stack: an exception or nonlocal return
       can bypass younger hints. These are not the guest's RAM stack. */
    for(unsigned i=return_depth;i;i--)
        if(return_stack[i-1]==key) { return_depth=i-1; return 1; }
    return 0;
}
void runtime_dispatch_bad_entry(uint32_t pc) { ++rejected_entries; fault("BAD_ENTRY",pc); }
#ifdef PROBE_HOST_TEST
static const uint32_t overlay_trace_starts[]={
#define M5_BANK(cpu,start,end,thumb,fn) start,
#include "overlay0_banks.inc"
#undef M5_BANK
};
static uint8_t overlay_trace_used[sizeof(overlay_trace_starts)/sizeof(overlay_trace_starts[0])];
#endif
static int dispatch_overlay0(uint32_t pc, unsigned thumb) {
    static const uint8_t expected[]={
#include "overlay0_bytes.inc"
    };
    static const uint32_t offsets[]={
#include "overlay0_offsets.inc"
    };
    static const struct { uint32_t start,end; unsigned thumb; void (*run)(void); } banks[]={
#define M5_BANK(cpu,start,end,thumb,fn) {start,end,thumb,fn},
#include "overlay0_banks.inc"
#undef M5_BANK
    };
    if(CurCPU!=NDS_ARM9) return 0;
    unsigned lo=0,hi=sizeof(banks)/sizeof(banks[0]);
    while(lo<hi) {
        unsigned mid=lo+(hi-lo)/2;
        if(banks[mid].start<=pc) lo=mid+1; else hi=mid;
    }
    if(!lo || pc>=banks[lo-1].end || thumb!=banks[lo-1].thumb) return 0;
    /* Check the entire generated body on every entry/resume. Overlays share
       addresses: never execute stale code after replacement or modification. */
    uint32_t start=banks[lo-1].start, length=banks[lo-1].end-start;
    if(memcmp((uint8_t*)ram+start-0x02000000u,
              expected+offsets[lo-1],length)) {
        fault("OVERLAY_CODE_MISMATCH",pc); return 1;
    }
    ++overlay_dispatches;
#ifdef PROBE_HOST_TEST
    overlay_trace_used[lo-1]=1;
#endif
    g_cpu.R[15]=pc; banks[lo-1].run(); return 1;
}
static int dispatch_startup_bank(uint32_t pc) {
    static const struct { unsigned cpu; uint32_t start, end; unsigned thumb; void (*run)(void); } banks[]={
#define M5_BANK(cpu,start,end,thumb,fn) {cpu,start,end,thumb,fn},
#include "startup_banks.inc"
#undef M5_BANK
    };
    unsigned thumb=!!(g_cpu.cpsr&CPSR_T_BIT);
    pc&=~1u;
    if(!thumb && (pc&3u)) return 0;
    unsigned lo=0, hi=sizeof(banks)/sizeof(banks[0]);
    while(lo<hi) {
        unsigned mid=lo+(hi-lo)/2;
        if(banks[mid].cpu<CurCPU || (banks[mid].cpu==CurCPU && banks[mid].start<=pc)) lo=mid+1;
        else hi=mid;
    }
    if(lo && banks[lo-1].cpu==CurCPU && pc<banks[lo-1].end && banks[lo-1].thumb==thumb) {
        g_cpu.R[15]=pc; banks[lo-1].run(); return 1;
    }
    return dispatch_overlay0(pc,thumb);
}
void runtime_dispatch_with_exchange(uint32_t pc) {
    if(irq_wrapper_active[CurCPU] && pc == IRQ_BIOS_RETURN) {
        irq_bios_return();
        return;
    }
    if(dispatch_startup_bank(pc)) return;
    fault("UNSUPPORTED_EXCHANGE",pc);
}
void runtime_link_branch(NdsLinkSlot *s) {
    if(!dispatch_startup_bank(s->target_pc)) fault("UNSUPPORTED_BRANCH",s->target_pc);
}
void runtime_link_fallthrough(NdsLinkSlot *s) {
    if(!dispatch_startup_bank(s->target_pc)) fault("UNSUPPORTED_FALLTHROUGH",s->target_pc);
}
void runtime_link_call(NdsLinkSlot *s) {
    if(!dispatch_startup_bank(s->target_pc)) fault("UNSUPPORTED_CALL",s->target_pc);
}
void runtime_call_push_return(uint32_t pc) {
    unsigned capacity=sizeof(return_stack)/sizeof(return_stack[0]);
    if(return_depth>=capacity) {
        /* Same bounded-cache policy as pinned runtime_arm.cpp. Dropped
           hints fall back to normal guest-PC dispatch. */
        unsigned keep=capacity/2;
        memmove(return_stack,return_stack+return_depth-keep,keep*sizeof(return_stack[0]));
        return_depth=keep;
    }
    return_stack[return_depth++] = (pc & ~1u) | ((g_cpu.cpsr & CPSR_T_BIT) ? 1u : 0u);
}
void runtime_call_cancel_return(uint32_t pc) {
    if(return_depth && (return_stack[return_depth-1] & ~1u) == (pc & ~1u)) --return_depth;
}
uint32_t runtime_mul_cycles(uint32_t v,uint32_t s,uint32_t e) {(void)v;(void)s;return e+1;}
uint32_t runtime_clz(uint32_t v) { return v ? (uint32_t)__builtin_clz(v) : 32u; }
static void set_flags(uint32_t r, unsigned c, unsigned v) {
    g_cpu.cpsr=(g_cpu.cpsr & ~(CPSR_N_BIT|CPSR_Z_BIT|CPSR_C_BIT|CPSR_V_BIT)) |
        (r & CPSR_N_BIT) | (r?0:CPSR_Z_BIT) | (c?CPSR_C_BIT:0) | (v?CPSR_V_BIT:0);
}
void arm_set_nzcv_sub(uint32_t a,uint32_t b,uint32_t r) {
    set_flags(r,a>=b,((a^b)&(a^r))>>31);
}
void arm_set_nzcv_add(uint32_t a,uint32_t b,uint32_t r) {
    set_flags(r,((uint64_t)a+b)>>32,(~(a^b)&(a^r))>>31);
}
void arm_set_nzcv_adc(uint32_t a,uint32_t b,uint32_t c,uint32_t r) {
    uint64_t wide=(uint64_t)a+(uint64_t)b+(uint64_t)(c&1u);
    set_flags(r,wide>>32,(~(a^b)&(a^r))>>31);
}
void arm_set_nzcv_sbc(uint32_t a,uint32_t b,uint32_t c,uint32_t r) {
    set_flags(r,(uint64_t)a>=((uint64_t)b+1-(c&1u)),((a^b)&(a^r))>>31);
}
void runtime_coproc_cdp(uint32_t a,uint32_t b,uint32_t c,uint32_t d,uint32_t e) {(void)a;(void)b;(void)c;(void)d;(void)e;fault("UNSUPPORTED_COPROC",g_cpu.R[15]);}
void runtime_coproc_write(uint32_t cp,uint32_t op1,uint32_t crn,uint32_t crm,uint32_t op2,uint32_t v) {
    (void)op1;
    if (cp != 15u) { fault("UNSUPPORTED_COPROC_WRITE",g_cpu.R[15]); return; }
    if (crn == 1u && crm == 0u && op2 == 0u) { cp15_control = v; return; }
    if (crn == 2u && crm == 0u) { cp15_cache_cfg[op2 & 7u] = v; return; }
    if (crn == 3u) { cp15_cache_cfg[4u + (op2 & 3u)] = v; return; }
    if (crn == 5u) { cp15_access_perm[op2 & 7u] = v; return; }
    if (crn == 6u) { cp15_mpu_region[crm & 7u] = v; return; }
    if (crn == 7u) return; /* cache/TLB maintenance has no visible state here */
    if (crn == 9u && crm == 1u && op2 == 1u) { cp15_itcm_region=v; return; }
    if (crn == 9u && crm == 1u && op2 == 0u &&
        (v==0x0300000Au || v==0x027E000Au)) { cp15_dtcm_region=v; return; }
    fault("UNSUPPORTED_COPROC_WRITE",g_cpu.R[15]);
}
uint32_t runtime_coproc_read(uint32_t cp,uint32_t op1,uint32_t crn,uint32_t crm,uint32_t op2) {
    if(g_nds_active!=NDS_ARM9 || cp!=15u || op1!=0u) {
        fault("UNSUPPORTED_COPROC_READ",g_cpu.R[15]); return 0;
    }
    /* Pinned cp15.cpp exposes the base plus its nonzero-size indicator. */
    if(crn==9u && crm==1u && op2==0u) return (cp15_dtcm_region&0xFFFFF000u)|1u;
    if (g_nds_active == NDS_ARM9 && cp == 15u && op1 == 0u &&
        crn == 1u && crm == 0u && op2 == 0u) return cp15_control;
    if (crn == 2u) return cp15_cache_cfg[op2 & 7u];
    if (crn == 3u) return cp15_cache_cfg[4u + (op2 & 3u)];
    if (crn == 5u) return cp15_access_perm[op2 & 7u];
    if (crn == 6u) return cp15_mpu_region[crm & 7u];
    if (crn == 9u && crm == 1u && op2 == 1u) return cp15_itcm_region;
    fault("UNSUPPORTED_COPROC_READ",g_cpu.R[15]);
    return 0;
}
void runtime_msr_cpsr(uint32_t v,uint32_t m) {
    uint32_t mask=0;
    if(m&1u) mask|=0x000000FFu; if(m&2u) mask|=0x0000FF00u;
    if(m&4u) mask|=0x00FF0000u; if(m&8u) mask|=0xFF000000u;
    if((g_cpu.cpsr&0x1Fu)==0x10u) mask &= 0xFF000000u;
    uint32_t old=g_cpu.cpsr, next=(old & ~mask) | (v & mask);
    unsigned ob=(old&0x1Fu)==0x11u?ARM_BANK_FIQ:(old&0x1Fu)==0x12u?ARM_BANK_IRQ:
        (old&0x1Fu)==0x13u?ARM_BANK_SUPERVISOR:(old&0x1Fu)==0x17u?ARM_BANK_ABORT:
        (old&0x1Fu)==0x1Bu?ARM_BANK_UNDEFINED:ARM_BANK_USER;
    unsigned nb=(next&0x1Fu)==0x11u?ARM_BANK_FIQ:(next&0x1Fu)==0x12u?ARM_BANK_IRQ:
        (next&0x1Fu)==0x13u?ARM_BANK_SUPERVISOR:(next&0x1Fu)==0x17u?ARM_BANK_ABORT:
        (next&0x1Fu)==0x1Bu?ARM_BANK_UNDEFINED:ARM_BANK_USER;
    if(ob!=nb) {
        g_cpu.banked_sp[ob]=g_cpu.R[13]; g_cpu.banked_lr[ob]=g_cpu.R[14];
        if(ob==ARM_BANK_FIQ) for(unsigned i=0;i<5;i++) g_cpu.r8_12_fiq[i]=g_cpu.R[8+i];
        if(nb!=ARM_BANK_FIQ) { g_cpu.R[13]=g_cpu.banked_sp[nb]; g_cpu.R[14]=g_cpu.banked_lr[nb]; }
        if(nb==ARM_BANK_FIQ) for(unsigned i=0;i<5;i++) g_cpu.R[8+i]=g_cpu.r8_12_fiq[i];
    }
    g_cpu.cpsr=next;
}
uint32_t runtime_mrs_spsr(void) {
    unsigned mode=g_cpu.cpsr&0x1Fu; unsigned b=(mode==0x11u)?ARM_BANK_FIQ:(mode==0x12u)?ARM_BANK_IRQ:
        (mode==0x13u)?ARM_BANK_SUPERVISOR:(mode==0x17u)?ARM_BANK_ABORT:(mode==0x1Bu)?ARM_BANK_UNDEFINED:ARM_BANK_USER;
    if(b==ARM_BANK_USER) { fault("UNSUPPORTED_MRS_SPSR",g_cpu.R[15]); return g_cpu.cpsr; }
    return g_cpu.banked_spsr[b];
}
void runtime_msr_spsr(uint32_t v,uint32_t m) {
    unsigned mode=g_cpu.cpsr&0x1Fu; unsigned b=(mode==0x11u)?ARM_BANK_FIQ:(mode==0x12u)?ARM_BANK_IRQ:
        (mode==0x13u)?ARM_BANK_SUPERVISOR:(mode==0x17u)?ARM_BANK_ABORT:(mode==0x1Bu)?ARM_BANK_UNDEFINED:ARM_BANK_USER;
    if(b==ARM_BANK_USER) { fault("UNSUPPORTED_MSR_SPSR",g_cpu.R[15]); return; }
    uint32_t mask=(m&1u?0xFFu:0)|(m&2u?0xFF00u:0)|(m&4u?0xFF0000u:0)|(m&8u?0xFF000000u:0);
    g_cpu.banked_spsr[b]=(g_cpu.banked_spsr[b]&~mask)|(v&mask);
}
uint32_t runtime_read_user_reg(uint32_t r) {
    if(r>14u) { fault("UNSUPPORTED_BANKED_READ",g_cpu.R[15]); return 0; }
    if(r<8u) return g_cpu.R[r];
    if(r<=12u && (g_cpu.cpsr&0x1Fu)==0x11u) return g_cpu.r8_12_user[r-8u];
    if(r<=12u) return g_cpu.R[r];
    if(r==13u) return g_cpu.banked_sp[ARM_BANK_USER];
    return g_cpu.banked_lr[ARM_BANK_USER];
}
void runtime_write_user_reg(uint32_t r,uint32_t v) {
    if(r>14u) { fault("UNSUPPORTED_BANKED_REG",g_cpu.R[15]); return; }
    if(r<8u) { g_cpu.R[r]=v; return; }
    if(r<=12u && (g_cpu.cpsr&0x1Fu)==0x11u) { g_cpu.r8_12_user[r-8u]=v; return; }
    if(r<=12u) { g_cpu.R[r]=v; return; }
    if(r==13u) g_cpu.banked_sp[ARM_BANK_USER]=v; else if(r==14u) g_cpu.banked_lr[ARM_BANK_USER]=v;
}
void runtime_dispatch(uint32_t pc) {
    /* The generated ARM7 switch at 027F6F60 uses the first word of its
       literal branch table as a fall-through target.  The recompiler emits
       the real branch body at 027F704C, while 027F6F68 has no bank of its
       own. */
    if(g_nds_active==NDS_ARM7 && pc==0x027F6F68u) pc=0x027F704Cu;
    if(dispatch_startup_bank(pc)) return;
    fault("UNSUPPORTED_DISPATCH",pc);
}
static void runtime_cpu_set(unsigned fast) {
    uint32_t source=g_cpu.R[0], dest=g_cpu.R[1], control=g_cpu.R[2];
    uint32_t count=control & 0x001FFFFFu;
    unsigned fill=(control & (1u<<24)) != 0;
    unsigned wide=fast || (control & (1u<<26)) != 0;
    if(!count) return;
    if(wide) {
        source &= ~3u; dest &= ~3u;
        uint32_t value=bus_read_u32_slow(source);
        if(faults) return;
        for(uint32_t i=0;i<count;i++) {
            if(!fill) {
                value=bus_read_u32_slow(source);
                if(faults) return;
                source+=4u;
            }
            bus_write_u32_slow(dest,value);
            if(faults) return;
            dest+=4u;
        }
    } else {
        source &= ~1u; dest &= ~1u;
        uint16_t value=bus_read_u16_slow(source);
        if(faults) return;
        for(uint32_t i=0;i<count;i++) {
            if(!fill) {
                value=bus_read_u16_slow(source);
                if(faults) return;
                source+=2u;
            }
            bus_write_u16_slow(dest,value);
            if(faults) return;
            dest+=2u;
        }
    }
    g_cpu.R[0]=source; g_cpu.R[1]=dest;
}

static uint32_t runtime_crc16(void) {
    static const uint16_t table[16]={
        0x0000,0xCC01,0xD801,0x1400,0xF001,0x3C00,0x2800,0xE401,
        0xA001,0x6C00,0x7800,0xB401,0x5001,0x9C01,0x8801,0x4401
    };
    uint32_t crc=g_cpu.R[0]&0xFFFFu, source=g_cpu.R[1];
    uint32_t halfwords=(g_cpu.R[2]&0xFFFFFFFFu)>>1;
    for(uint32_t i=0;i<halfwords;i++) {
        uint32_t value=bus_read_u16_slow(source);
        if(faults) return crc;
        source+=2u;
        for(unsigned shift=0;shift<16;shift+=4) {
            crc=(crc>>4)^table[crc&0xFu];
            crc^=table[(value>>shift)&0xFu];
        }
    }
    g_cpu.R[1]=source;
    return crc&0xFFFFu;
}

void runtime_swi(uint32_t imm) {
    /* Narrow HLE for freebios swi_wait_by_loop (03): SUBS/BGT, then
       restore the caller CPSR. Timing is approximate like the CPU probe.
       Keep the delay in CPU time so long waits do not skip the other CPU. */
    if(imm==3u) {
        uint32_t n=g_cpu.R[0];
        unsigned long long loops=(int32_t)n>0?n:1u;
        g_cpu.R[0]=(int32_t)n>0?0:n-1u;
        bios_delay[CurCPU]=loops*4u;
        ++g_runtime_cycles;
        g_nds_unwinding=1;
        return;
    }
    if(imm==6u || imm==7u) {
        int32_t numerator=(int32_t)g_cpu.R[0];
        int32_t denominator=(int32_t)g_cpu.R[1];
        if(!denominator) { g_cpu.R[0]=0xFFFFFFFFu; g_cpu.R[1]=(uint32_t)numerator; g_cpu.R[3]=0x80000000u; }
        else {
            int32_t quotient=numerator/denominator;
            g_cpu.R[0]=(uint32_t)quotient;
            g_cpu.R[1]=(uint32_t)(numerator%denominator);
            g_cpu.R[3]=(uint32_t)(quotient<0 ? -quotient : quotient);
        }
        g_runtime_cycles+=4u; g_nds_unwinding=1;
        return;
    }
    if(imm==0x0Bu || imm==0x0Cu) {
        runtime_cpu_set(imm==0x0Cu);
        /* Generated SWI blocks return directly after the BIOS service, so
           charge the service here and yield with a progressed timestamp. */
        if(!faults) {
            unsigned long long units=(g_cpu.R[2] & 0x001FFFFFu);
            g_runtime_cycles += units ? units : 1u;
            g_nds_unwinding=1;
        }
        return;
    }
    if(imm==0x0Eu) {
        uint32_t words=g_cpu.R[2]>>1u;
        g_cpu.R[0]=runtime_crc16();
        if(!faults) {
            g_runtime_cycles += words ? words : 1u;
            g_nds_unwinding=1;
        }
        return;
    }
    fault("UNSUPPORTED_SWI",imm);
}
void runtime_exception_return(uint32_t pc) {
    uint32_t saved=runtime_mrs_spsr();
    if(faults) return;
    runtime_msr_cpsr(saved,0xFu); g_cpu.R[15]=pc & ~1u;
}
/* HLE equivalent of freebios bios_common.S interrupt_handler:
   stmdb sp!,{r0-r3,r12,lr}; call user handler; ldmia; subs pc,lr,#4.
   Frame stays in guest IRQ-stack memory across scheduler yields. */
static void irq_bios_return(void) {
    uint32_t sp=g_cpu.R[13];
    if((g_cpu.cpsr&0x1Fu)!=0x12u || sp!=irq_frame_sp[CurCPU]) {
        fault("IRQ_FRAME_MISMATCH",sp); return;
    }
    uint32_t values[6];
    for(unsigned i=0;i<6;i++) values[i]=bus_read_u32_slow(sp+i*4u);
    if(faults) return;
    for(unsigned i=0;i<4;i++) g_cpu.R[i]=values[i];
    g_cpu.R[12]=values[4]; g_cpu.R[14]=values[5]; g_cpu.R[13]=sp+24u;
    irq_wrapper_active[CurCPU]=0;
    runtime_exception_return(values[5]-4u);
    if(!faults) irq_trace_return=1;
}
void runtime_irq(uint32_t return_address) {
    if(irq_wrapper_active[CurCPU]) { fault("NESTED_IRQ_UNSUPPORTED",return_address); return; }
    uint32_t saved=g_cpu.cpsr;
    runtime_msr_cpsr((saved & ~(CPSR_T_BIT|0x1Fu)) | CPSR_I_BIT | 0x12u,1u);
    g_cpu.banked_spsr[ARM_BANK_IRQ]=saved;
    g_cpu.R[14]=return_address+4u;
    g_cpu.R[15]=(CurCPU==NDS_ARM9 && (cp15_control&(1u<<13)))?0xFFFF0018u:0x18u;
    ++irq_accepts[CurCPU]; irq_recompute(CurCPU);
    ++irq_trace_entry; irq_trace_vector=g_cpu.R[15];
    if(!g_cpu.R[13]) { fault("IRQ_STACK_UNINITIALIZED",0); return; }
    uint32_t sp=g_cpu.R[13]-24u;
    for(unsigned i=0;i<4;i++) bus_write_u32_slow(sp+i*4u,g_cpu.R[i]);
    bus_write_u32_slow(sp+16u,g_cpu.R[12]);
    bus_write_u32_slow(sp+20u,g_cpu.R[14]);
    if(faults) return;
    g_cpu.R[13]=sp; irq_frame_sp[CurCPU]=sp; irq_wrapper_active[CurCPU]=1;
    g_cpu.R[14]=IRQ_BIOS_RETURN;
    g_nds_unwinding=0;
    /* freebios bios_common.S interrupt_handler loads the guest-installed
       pointer from DTCM[0x3ffc] or mirrored ARM7 WRAM[0xfffc]. Use this
       runtime's active DTCM mapping and canonical ARM7 WRAM address. */
    uint32_t handler=bus_read_u32_slow(CurCPU==NDS_ARM7?0x0380FFFCu:(cp15_dtcm_region&0xFFFFF000u)+0x3FFCu);
    if(faults) return;
    g_cpu.R[15]=handler&~3u; irq_trace_handler_pc=g_cpu.R[15];
    if(!handler || (handler&3u)) { fault("INVALID_IRQ_HANDLER",handler); return; }
    if(!dispatch_startup_bank(handler)) { fault("UNSUPPORTED_IRQ_HANDLER",handler); return; }
    ++irq_trace_handler;
}
int runtime_inline_leaf_admit(const NdsLinkSlot *s, void (*expected)(void)) {(void)s;(void)expected;return 0;}
void runtime_live_transfer_slow(uint32_t a,uint32_t b,uint32_t c) {(void)a;(void)b;(void)c;}
void runtime_trace_event_slow(uint32_t a,uint32_t b,uint32_t c,uint32_t d,uint32_t e) {(void)a;(void)b;(void)c;(void)d;(void)e;}
void runtime_note_code_write(void) {}
void runtime_note_live_write(uint32_t a,uint32_t b,uint32_t c,uint32_t d) {(void)a;(void)b;(void)c;(void)d;}

static void run_cpu(unsigned cpu) {
    unsigned long long *stamp=cpu?&ARM7Timestamp:&ARM9Timestamp;
    unsigned long long target=cpu?ARM7Target:ARM9Target;
    unsigned long long old=*stamp;
    memcpy(return_stack_cpu[CurCPU], return_stack, sizeof(return_stack));
    return_depth_cpu[CurCPU]=return_depth;
    CurCPU=cpu; g_nds_active=(NdsCpu)cpu;
    memcpy(return_stack, return_stack_cpu[cpu], sizeof(return_stack));
    return_depth=return_depth_cpu[cpu];
    if(done[cpu]) { if(*stamp<target) *stamp=target; return; }
    if(*stamp>=target) return;
    g_cpu=cpus[cpu]; g_runtime_cycles=*stamp;
    g_nds_unwinding=0; g_nds_fast_limit=0;
    if(dma_run(cpu,target)) { *stamp=g_runtime_cycles; return; }
    if(bios_delay[cpu]) {
        unsigned long long step=target-*stamp;
        if(step>bios_delay[cpu]) step=bios_delay[cpu];
        bios_delay[cpu]-=step;
        *stamp+=step; g_runtime_cycles=*stamp;
        return;
    }
    /* Return hints describe the current native C stack, not suspended guest calls. */
    ++slices[cpu]; ++dispatches[cpu];
    if(irq_wrapper_active[cpu] && g_cpu.R[15]==IRQ_BIOS_RETURN) irq_bios_return();
    else if(!dispatch_startup_bank(g_cpu.R[15])) fault("UNSUPPORTED_RESUME",g_cpu.R[15]);
    cpus[cpu]=g_cpu; *stamp=g_runtime_cycles;
    memcpy(return_stack_cpu[cpu], return_stack, sizeof(return_stack));
    return_depth_cpu[cpu]=return_depth;
    if(g_nds_unwinding && !faults) ++yields[cpu];
    if(!faults && *stamp<=old) fault("NO_PROGRESS",g_cpu.R[15]);
    /* A completed fixture is idle for the rest of its time slice. */
    if(done[cpu] && *stamp<target) *stamp=target;
}

/* One bounded scheduler window; this is CPU integration, not game boot. */
static void run_window(int skip_arm7) {
    unsigned guard=0;
    while(SysTimestamp<FrameTarget && !faults && !rom_image_ready && ++guard<65536) {
        unsigned long long target=SysTimestamp+8;
        if(!event_count && target>3) target=3;
        if(target>FrameTarget) target=FrameTarget;
        ARM9Target=target<<ARM9ClockShift;
        /* A generated block may yield for a BIOS/timer wait before it has
           consumed its scheduler slice.  Keep running that CPU until its
           target is reached; otherwise ARM7Target is derived from a stale
           ARM9 timestamp and the shared clock falsely reports progress=0. */
        do { run_cpu(0); }
        while(!faults && ARM9Timestamp<ARM9Target);
        if(faults) break;
        target=ARM9Timestamp>>ARM9ClockShift;
        ARM7Target=target;
        if(force_irq_fixture && !skip_arm7 && !startup_irq_fired && g_insn_count[1] >= 500 &&
           cpus[1].R[15] == 0x02380020u) {
            startup_irq_fired = 1;
            IE[1] |= 0x20u; IF[1] |= 0x20u; IME[1] = 1u;
            cpus[1].cpsr &= ~CPSR_I_BIT;
            irq_recompute(1);
            ARM7Target = ARM7Timestamp + 1024u;
        }
        if(skip_arm7) ARM7Timestamp=target;
        else {
            /* A generated function can return before its cycle slice ends.
               Resume the saved guest PC until ARM7 actually catches up. */
            do { run_cpu(1); } while(!faults && ARM7Timestamp<ARM7Target);
        }
        if(faults) break;
        if(target<=SysTimestamp || ARM7Timestamp<target) {fault("CLOCK_PROGRESS",0);break;}
        SysTimestamp=target;
        display_tick(SysTimestamp);
        if(!event_count && SysTimestamp>=3) {
            if((ARM9Timestamp>>1)<3 || ARM7Timestamp<3) {fault("EARLY_EVENT",0);break;}
            ++event_count; event_delivered=SysTimestamp;
        }
    }
    if(guard>=65536) fault("SCHEDULER_LIMIT",0);
}

static int fifo_guards(void) {
    unsigned i; int ok=1;
    memset(queues,0,sizeof(queues));
    fifo_control[0]=fifo_control[1]=0x8000u;
    for(i=0;i<16;++i) ok &= send_word(0,100+i);
    ok &= !send_word(0,999) && queues[0].count==16 && queues[0].error;
    for(i=0;i<16;++i) ok &= recv_word(1)==100+i;
    ok &= recv_word(1)==115 && queues[1].error && !queues[0].count;
    /* Wrap the circular buffer and check order in the reverse direction. */
    for(i=0;i<32;++i) { ok &= send_word(1,i); ok &= recv_word(0)==i; }
    return ok;
}
static void reset_test(void) {
    if(cartridge_file) { fclose(cartridge_file); cartridge_file=NULL; }
    backup_reset(); card_reset(); card_read_rom=cartridge_read;
    unsigned i;
    memset(fifo_control,0,sizeof(fifo_control));
    memset(cpus,0,sizeof(cpus)); memset(queues,0,sizeof(queues)); memset(ram,0,sizeof(ram)); memset(dtcm,0,sizeof(dtcm)); memset(arm7_wram,0,sizeof(arm7_wram)); memset(palette_ram,0,sizeof(palette_ram)); memset(vram,0,sizeof(vram)); memset(oam_ram,0,sizeof(oam_ram));
    memset(done,0,sizeof(done)); memset(slices,0,sizeof(slices)); memset(yields,0,sizeof(yields));
    memset(writes,0,sizeof(writes)); memset(sends,0,sizeof(sends)); memset(receives,0,sizeof(receives));
    memset(IF,0,sizeof(IF)); memset(g_insn_count,0,sizeof(g_insn_count));
    ARM9Timestamp=ARM9Target=ARM7Timestamp=ARM7Target=SysTimestamp=0;
    memset(bios_delay,0,sizeof(bios_delay));
    memset(itcm,0,sizeof(itcm)); cp15_itcm_region=0x20u;
    cp15_dtcm_region=0x027E000Au; /* existing diagnostic stack fixture */
    memset(irq_wrapper_active,0,sizeof(irq_wrapper_active));
    event_count=0; event_delivered=0; startup_irq_fired=0; faults=0; fault_reason="NONE"; fault_pc=0;
    force_irq_fixture=0; FrameTarget=1024; instruction_limit=4096;
    graphics_display_writes=graphics_palette_writes=graphics_vram_writes=graphics_oam_writes=0;
    graphics_vram_attempts=graphics_vram_control_writes=0;
    memset(vram_control,0,sizeof(vram_control));
    video_power=0x820Fu; /* pinned direct-boot POWCNT1 state */
    dma_reset();
    display_reset();
    rom_image_ready=rom_image_engine=0;
    first_display_addr=first_vram_addr=first_vram_value=0;
    return_depth=0; memset(return_depth_cpu,0,sizeof(return_depth_cpu)); memset(return_stack_cpu,0,sizeof(return_stack_cpu)); cp15_control=0x00012078u;
    g_nds_unwinding=0; g_nds_fast_limit=0;
    memset(IME,0,sizeof(IME)); memset(IE,0,sizeof(IE));
    memset(ipcsync,0,sizeof(ipcsync));
    memset(irq_pending,0,sizeof(irq_pending)); memset(irq_accepts,0,sizeof(irq_accepts));
    irq_trace_entry=irq_trace_handler=irq_trace_return=irq_trace_vector=irq_trace_handler_pc=0;
    memset(ime_writes,0,sizeof(ime_writes));
    memset(dispatches,0,sizeof(dispatches)); rejected_entries=0; overlay_dispatches=0;
    arm7_call_8b50_entries=arm7_call_8b50_returns=0;
    arm9_call_663c4_entries=arm9_call_663c4_returns=0;
    archive_call_entries=archive_call_returns=0;
    first_pc=first_cpu=0;
    memset(executed_pc,0,sizeof(executed_pc)); memset(recent_count,0,sizeof(recent_count));
    memset(read_pc,0,sizeof(read_pc)); memset(read_addr,0,sizeof(read_addr)); memset(read_value,0,sizeof(read_value));
    g_insn_hook_armed=1;
    for(i=0;i<2;++i) {
        cpus[i].cpsr=0xD3; /* ARM state; full direct-boot mode setup is pending. */
        cpus[i].R[15]=i?ENTRY7:ENTRY9;
        /* Explicit diagnostic stack fixture, before ROM stack setup. */
        cpus[i].banked_sp[ARM_BANK_IRQ]=i?0x0380FF80u:0x027E3F00u;
    }
    CurCPU=NDS_ARM9; g_nds_active=NDS_ARM9; g_cpu=cpus[0];
    g_runtime_cycles=0;
    memset(cp15_cache_cfg,0,sizeof(cp15_cache_cfg));
    memset(cp15_access_perm,0,sizeof(cp15_access_perm));
    memset(cp15_mpu_region,0,sizeof(cp15_mpu_region));
}

/* Controlled operands exercise a real generated fill routine. This is a bus
   fixture, not renderer startup. Reset all guest state before normal startup. */
static unsigned run_vram_fixture(unsigned *stored) {
    unsigned passed=0;
    *stored=0;
    for(unsigned b=0;b<9;b++) {
        reset_test();
        uint32_t control=b<7?0x04000240u+b:0x04000241u+b;
        bus_write_u8_slow(control,0x80);
        uint32_t a=0x06800000u+vram_offset[b]+vram_size[b]-16u;
        g_cpu.R[0]=0xAABBCCDDu; g_cpu.R[1]=a; g_cpu.R[2]=16;
        g_cpu.R[14]=RETURN9; g_cpu.R[15]=0x02004920u;
        ARM9Target=1000; runtime_call_push_return(RETURN9);
        runtime_dispatch(g_cpu.R[15]);
        int ok=!faults && !rejected_entries && !return_depth &&
            g_cpu.R[15]==RETURN9 && g_insn_count[0]>4 &&
            graphics_vram_attempts==4 && graphics_vram_writes==4 &&
            first_vram_addr==a && first_vram_value==0xAABBCCDDu;
        for(unsigned i=0;i<16;i+=4)
            ok &= bus_read_u32_slow(a+i)==0xAABBCCDDu;
        *stored+=graphics_vram_writes;
        if(ok && !faults) ++passed;
    }
    reset_test();
    return passed;
}

/* ROM-derived startup payloads: checked length and FNV-1a before execution.
   FNV detects deployment corruption; extraction tool pins the ROM SHA-256. */
static int load_startup_images(void) {
    static const char *names[3]={"data/arm9.bin","data/arm7.bin","data/header.bin"};
    static const unsigned sizes[3]={0x7E6C4u,0x28464u,0x170u};
    static const unsigned offsets[3]={0x4000u,0x380000u,0x3FFE00u};
    static const uint32_t sums[3]={0x83e58b73u,0x6b12754fu,0x5c94d6c0u};
    for(unsigned cpu=0;cpu<3;cpu++) {
        FILE *f=fopen(names[cpu],"rb");
#ifdef PROBE_HOST_TEST
        if(!f) {
            char path[80]; snprintf(path,sizeof(path),"m5-probe/%s",names[cpu]);
            f=fopen(path,"rb");
        }
#endif
        if(!f) { fault("ROM_IMAGE_MISSING",cpu); return 0; }
        unsigned char *dst=(unsigned char *)ram+offsets[cpu];
        size_t n=fread(dst,1,sizes[cpu],f); int extra=fgetc(f); fclose(f);
        uint32_t sum=2166136261u;
        for(size_t i=0;i<n;i++) sum=(sum^dst[i])*16777619u;
        if(n!=sizes[cpu] || extra!=EOF || sum!=sums[cpu]) {
            fault("ROM_IMAGE_INVALID",cpu); return 0;
        }
    }
    cartridge_file=fopen("data/game.nds","rb");
#ifdef PROBE_HOST_TEST
    if(!cartridge_file) cartridge_file=fopen("m5-probe/data/game.nds","rb");
#endif
    if(!cartridge_file) { fault("CARTRIDGE_MISSING",0); return 0; }
    /* Full-image FNV catches deployment corruption without a 64 MiB RAM copy.
       The extractor/package additionally pin the original SHA-256. */
    uint8_t block[4096]; uint32_t checksum=2166136261u, bytes=0;
    for(unsigned page=0;page<16384;page++) {
        size_t n=fread(block,1,sizeof(block),cartridge_file);
        for(size_t i=0;i<n;i++) checksum=(checksum^block[i])*16777619u;
        bytes+=(uint32_t)n;
        if(n!=sizeof(block)) break;
    }
    if(bytes!=0x04000000u || checksum!=0x7AF9FDF3u || fgetc(cartridge_file)!=EOF) {
        fault("CARTRIDGE_INVALID",bytes); return 0;
    }
    rewind(cartridge_file);
    /* Cartridge portion of pinned runner/src/direct_boot.cpp. The supported
       ROM hash fixes its size at 64 MiB; io.cpp derives chip ID from that size.
       This is boot state, not an injected game callback or service reply. */
    uint32_t cartid=0x00003FC2u;
    uint16_t header_crc=bus_read_u16_slow(0x027FFF5Eu);
    uint16_t secure_crc=bus_read_u16_slow(0x027FFE6Cu);
    bus_write_u32_slow(0x027FF800u,cartid);
    bus_write_u32_slow(0x027FF804u,cartid);
    bus_write_u16_slow(0x027FF808u,header_crc);
    bus_write_u16_slow(0x027FF80Au,secure_crc);
    bus_write_u16_slow(0x027FF850u,0x5835u);
    bus_write_u32_slow(0x027FFC00u,cartid);
    bus_write_u32_slow(0x027FFC04u,cartid);
    bus_write_u16_slow(0x027FFC08u,header_crc);
    bus_write_u16_slow(0x027FFC0Au,secure_crc);
    bus_write_u16_slow(0x027FFC10u,0x5835u);
    bus_write_u16_slow(0x027FFC30u,0xFFFFu);
    bus_write_u16_slow(0x027FFC40u,1u);
    /* The ROM load addresses and cartridge boot mirrors are populated.
       The generated autoload
       helper copies the two sections and clears their BSS. The WRAM alias
       code-generation base is not a loader destination for the whole image. */
    return 1;
}

int main(int argc,char **argv) {
    unsigned startup_windows=1024, startup_limit=256000000;
#ifdef PROBE_HOST_TEST
    setvbuf(stdout,NULL,_IOLBF,0);
    if(argc>1 && !strcmp(argv[1],"--short")) { startup_windows=32; startup_limit=8000000; }
#else
    (void)argc; (void)argv;
#endif
#ifndef PROBE_HOST_TEST
    pspDebugScreenInit();
    pspDebugScreenSetBackColor(0x00000000u);
    pspDebugScreenSetTextColor(0x00FFFFFFu);
    pspDebugScreenClear();
    pspDebugScreenPrintf("MPH v21 entered main. Opening log...\n");
    log_file=fopen("mph_m5.log","w");
    report("LAUNCH_STAGE MAIN_ENTERED LOG=%s\n",log_file?"OPEN":"WRITE_FAILED");
    report("LAUNCH_STAGE CALLBACK_SETUP_BEGIN\n");
    image_setup_callbacks();
    report("LAUNCH_STAGE CALLBACK_SETUP_END\n");
    /* MEMSIZE=1 is checked while packaging, but report the live user-mode
       allocator state too.  This is the on-device proof that the CFW gave
       this PSP-3000 process its expanded partition, rather than merely
       trusting the PARAM.SFO request. */
    report("PSP_MEMORY MEMSIZE_REQUEST=1 TOTAL_FREE=%u MAX_FREE=%u\n",
           (unsigned)sceKernelTotalFreeMemSize(),
           (unsigned)sceKernelMaxFreeMemSize());
#endif
    report("MPH M5 Launch retest v21 / FIRST IMAGE\n");
    report("Partial runtime; stop at first missing dependency.\n");
    unsigned long long benchmark_start_us=benchmark_time_us();
    unsigned fixture_writes, fixture_banks=run_vram_fixture(&fixture_writes);
    report("VRAM_FIXTURE %s BANKS=%u/9 WRITES=%u\n",
           fixture_banks==9?"PASS":"FAIL",fixture_banks,fixture_writes);
    report("VRAM_FIXTURE_SOURCE=CONTROLLED_ARM9_FILL\n");
    if(fixture_banks!=9) fault("VRAM_FIXTURE_FAILED",fixture_banks);
    if(!faults) {
        report("Checking cartridge and startup images...\n");
        if(load_startup_images()) report("Cartridge verified. Running startup...\n");
    }
    run_window(0);
    if(!faults && irq_trace_return && irq_accepts[1]) {
        uint32_t before=cpus[1].R[1];
        unsigned long long insns=g_insn_count[1];
        ARM7Target=ARM7Timestamp+32u;
        run_cpu(1);
        report("POST_IRQ_ARM7 R1=%08X->%08X INSN=%u IRQ_STAGE_FAULTS=%u\n",
               before,cpus[1].R[1],(unsigned)(g_insn_count[1]-insns),faults);
        report("IRQ_RESUME %s\n",!faults && cpus[1].R[1]>before &&
               before>=0x03800000u && cpus[1].R[1]<0x03810000u ? "PASS" : "FAIL");
    }
    if(!faults) {
        instruction_limit=startup_limit;
        for(unsigned window=0; !faults && !rom_image_ready && window<startup_windows; window++) {
            FrameTarget=SysTimestamp+131072u;
            run_window(0);
            if(!faults && (window&31u)==31u)
                report("STARTUP window=%u ARM9=%u CARD=%u GUARDED=%u\n",
                       window+1,(unsigned)g_insn_count[0],card.completions,overlay_dispatches);
        }
        for(unsigned extra=0; !faults && extra<256 && cpus[1].R[15]==0x0238012Cu; extra++) {
            ARM7Target=ARM7Timestamp+4096u;
            run_cpu(1);
        }
        for(unsigned extra=0; !faults && extra<512 && cpus[1].R[15]>=0x02380100u && cpus[1].R[15]<0x02380194u; extra++) {
            ARM7Target=ARM7Timestamp+4096u;
            run_cpu(1);
        }
        /* Continue the ROM-derived BIOS path after the autoload helper.  This
           reaches the first display/VRAM-facing activity if the startup code
           performs it; bounded slices keep a missing peripheral diagnosable. */
        for(unsigned extra=0; !faults && extra<128 && cpus[1].R[15]>=0x02380094u && cpus[1].R[15]<0x023800C8u; extra++) {
            ARM7Target=ARM7Timestamp+4096u;
            run_cpu(1);
        }
        report("STARTUP_CONTINUATION %s\n",faults?"BLOCKED":"WINDOW_COMPLETE");
    }
    {
        unsigned long long elapsed_us=benchmark_time_us()-benchmark_start_us;
        unsigned long long guest_instructions=g_insn_count[0]+g_insn_count[1];
        unsigned long long guest_kips=elapsed_us ? guest_instructions*1000ull/elapsed_us : 0;
        report("BENCHMARK startup_us=%llu guest_instructions=%llu guest_kips=%llu windows=%u limit=%u\n",
               elapsed_us,guest_instructions,guest_kips,startup_windows,startup_limit);
    }
#ifdef PROBE_HOST_TEST
    /* Optional local evidence for identifying the ROM-loaded overlay. */
    if(argc>1 && !strcmp(argv[1],"--dump-overlay")) {
        FILE *dump=fopen("build/m5-ram-at-stop.bin","wb");
        if(dump) { fwrite(ram,1,sizeof(ram),dump); fclose(dump); }
        FILE *coverage=fopen("build/m5-executed-overlay-banks.txt","w");
        if(coverage) {
            for(unsigned i=0;i<sizeof(overlay_trace_used);i++)
                if(overlay_trace_used[i]) fprintf(coverage,"%08X\n",overlay_trace_starts[i]);
            fclose(coverage);
        }
    }
#endif
    report("ARM9 PC=%08X INSN=%u DISPATCH=%u\n",cpus[0].R[15],(unsigned)g_insn_count[0],dispatches[0]);
    report("ARM7 PC=%08X INSN=%u DISPATCH=%u\n",cpus[1].R[15],(unsigned)g_insn_count[1],dispatches[1]);
    report("ARM7_CALL_027E8B50 entries=%u returns=%u\n",arm7_call_8b50_entries,arm7_call_8b50_returns);
    report("ARM9_CALL_020663C4 entries=%u returns=%u\n",arm9_call_663c4_entries,arm9_call_663c4_returns);
    report("ARCHIVE_CALLBACK entries=%u returns=%u\n",archive_call_entries,archive_call_returns);
    report("GUARDED_CODE dispatches=%u OVERLAYS=0,4 BYTE_GUARD=1\n",overlay_dispatches);
    report("CARD starts=%u words=%u completed=%u CMD=%02X ADDR=%02X%02X%02X%02X\n",card.starts,card.words,card.completions,card.command[0],card.command[1],card.command[2],card.command[3],card.command[4]);
    report("SAVE_SPI transfers=%u dirty=%u status=%02X VOLATILE=1\n",backup.transfers,backup.dirty,backup.status);
    report("IPC SEND9=%u RECV7=%u SEND7=%u RECV9=%u\n",sends[0],receives[1],sends[1],receives[0]);
    report("CPSR9=%08X CPSR7=%08X R0_9=%08X R1_9=%08X R12_9=%08X R0_7=%08X R1_7=%08X R2_7=%08X R3_7=%08X R4_7=%08X R6_7=%08X R12_7=%08X\n",cpus[0].cpsr,cpus[1].cpsr,cpus[0].R[0],cpus[0].R[1],cpus[0].R[12],cpus[1].R[0],cpus[1].R[1],cpus[1].R[2],cpus[1].R[3],cpus[1].R[4],cpus[1].R[6],cpus[1].R[12]);
    report("IME9=%u WRITES9=%u IME7=%u WRITES7=%u\n",IME[0],ime_writes[0],IME[1],ime_writes[1]);
    report("IRQ_ACCEPTS9=%u IRQ_ACCEPTS7=%u IE9=%08X IF9=%08X IE7=%08X IF7=%08X\n",irq_accepts[0],irq_accepts[1],IE[0],IF[0],IE[1],IF[1]);
    report("STARTUP_IRQ_SOURCE=%s\n",startup_irq_fired?"FORCED_TIMER2_FIXTURE":"ROM_ONLY_NO_INJECTION");
    report("IRQ_TRACE entry=%u handler=%u return=%u vector=%08X handler_pc=%08X\n",irq_trace_entry,irq_trace_handler,irq_trace_return,irq_trace_vector,irq_trace_handler_pc);
    report("REJECTED_ENTRY=%u STARTUP_FAULTS=%u\n",rejected_entries,faults);
    report("STOP=%s CPU=ARM%u\n",fault_reason,first_cpu?7:9);
    report("AT_PC=%08X ADDRESS_OR_TARGET=%08X\n",first_pc,fault_pc);
    if(faults) {
        unsigned count=recent_count[first_cpu], start=count>8?count-8:0;
        report("LAST_READ PC=%08X ADDRESS=%08X VALUE=%08X\n",read_pc[first_cpu],read_addr[first_cpu],read_value[first_cpu]);
        for(unsigned i=start;i<count;i++) report("TRACE ARM%u PC=%08X\n",first_cpu?7:9,recent_pc[first_cpu][i&15u]);
    }
    report("ARM9Timestamp=%u ARM7Timestamp=%u\n",(unsigned)ARM9Timestamp,(unsigned)ARM7Timestamp);
    report("BOOT_RESULT %s\n",faults?"BLOCKED":"INCOMPLETE");
    report("IRQ_STATUS %s\n",irq_trace_return?"HANDLER_RETURNED":irq_trace_handler?"HANDLER_ACTIVE":irq_pending[0]||irq_pending[1]?"PENDING":"NO_PENDING");
    report("GRAPHICS_WRITES display=%u palette=%u vram=%u oam=%u first_display=%08X first_vram=%08X:%08X\n",
           graphics_display_writes,graphics_palette_writes,graphics_vram_writes,graphics_oam_writes,
           first_display_addr,first_vram_addr,first_vram_value);
    CurCPU=0;
    report("DISPLAY frames=%u VCOUNT=%u STAT9=%04X STAT7=%04X IRQ9=%u IRQ7=%u CNT_A=%08X CNT_B=%08X POWER=%04X\n",
           display_frames,display_vcount,display_stat[0],display_stat[1],display_vblank_irqs[0],display_vblank_irqs[1],
           display_read(0x04000000u),display_read(0x04001000u),video_power);
    report("DISPLAY_BG3 A=%04X B=%04X BRIGHT_A=%04X BRIGHT_B=%04X VRAM=%02X,%02X,%02X,%02X,%02X,%02X,%02X,%02X,%02X\n",
           render_reg16(0,14),render_reg16(1,14),render_reg16(0,0x6C),render_reg16(1,0x6C),
           vram_control[0],vram_control[1],vram_control[2],vram_control[3],vram_control[4],vram_control[5],vram_control[6],vram_control[7],vram_control[8]);
    report("DMA starts=%u completed=%u units=%u\n",dma_starts,dma_completions,dma_units);
    if(!rom_image_ready) render_snapshot();
    report("IMAGE_RESULT %s ENGINE=%u\n",rom_image_ready?"FIRST_ROM_SCREEN":"NO_ROM_SCREEN",rom_image_engine);
    report("ROM_SCANOUT A=%08X B=%08X NONUNIFORM_A=%u NONUNIFORM_B=%u UNSUPPORTED_A=%u UNSUPPORTED_B=%u\n",
           render_hash[0],render_hash[1],render_nonuniform[0],render_nonuniform[1],render_unsupported[0],render_unsupported[1]);
#ifdef PROBE_HOST_TEST
    report("ROM_SCANOUT_DUMP %s\n",render_dump("build/m5-rom-screens.ppm")?"build/m5-rom-screens.ppm":"FAILED");
#endif
    report("GRAPHICS_STATUS %s\n",graphics_vram_writes?"VRAM_ACTIVITY":graphics_display_writes?"DISPLAY_REGISTER_ACTIVITY":graphics_palette_writes||graphics_oam_writes?"PALETTE_OAM_ONLY":"NO_DISPLAY_ACTIVITY");
    report("VRAM attempts=%u mapped_writes=%u control_writes=%u\n",graphics_vram_attempts,graphics_vram_writes,graphics_vram_control_writes);
    report("GRAPHICS_CAUSE %s\n",graphics_vram_writes?"VRAM_WRITE_REACHED":graphics_vram_attempts?"VRAM_WRITES_NOT_STORED":faults?(first_cpu?"ARM7_STARTUP_BLOCKER_BEFORE_VRAM":"ARM9_STARTUP_BLOCKER_BEFORE_VRAM"):"STARTUP_NOT_YET_RENDERING");
    report("VRAM_FIXTURE %s BANKS=%u/9 WRITES=%u (controlled test)\n",
           fixture_banks==9?"PASS":"FAIL",fixture_banks,fixture_writes);
#ifndef PROBE_HOST_TEST
    report("LOG %s\n",log_file?"mph_m5.log":"WRITE_FAILED");
    if(rom_image_ready && !faults) {
        report("L: switch DS screen. SELECT: diagnostics. HOME: exit.\n");
        image_viewer();
    }
    if(log_file) fclose(log_file);
    sceKernelSleepThreadCB();
#endif
    return faults?1:0;
}

/* M5 startup boundary diagnostic. Partial runtime, approximate timing. */
#ifndef PROBE_HOST_TEST
#include <pspkernel.h>
#include <pspsysmem.h>
#include <pspthreadman.h>
#include <pspdebug.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <psppower.h>
PSP_MODULE_INFO("MPH_M5_CALL", 0, 2, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER);
PSP_MAIN_THREAD_STACK_SIZE_KB(128);
PSP_HEAP_SIZE_KB(1024);
#endif
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <limits.h>
#include <stdlib.h>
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
#include "itcm_banks.inc"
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
static unsigned long long instruction_limit=4096;
static unsigned long long bios_delay[2];
/* CPU halt (ARM9 CP15 c7,c0,4 / c7,c8,2; ARM7 SWI 06): the core stops until
   IE AND IF is non-zero (IME is ignored), as on hardware (GBATEK "Halt";
   melonDS ARM::Halt).  Halted slices consume emulated time, not host work. */
static unsigned cpu_halted[2];
static void cpu_halt(void);
static unsigned long long halt_count[2], halt_slices[2];
static ArmCpuState cpus[2];
/* g_cpu already equals cpus[g_cpu_live] (set when run_cpu stores it back);
   -1 after anything else writes cpus[] or g_cpu outside run_cpu. */
static int g_cpu_live=-1;
/* ArmCpuState is 45 words; psp-gcc turns a struct assignment into a memcpy
   call. Copy it inline, five words per step. */
static inline __attribute__((always_inline)) void m5_cpu_copy(ArmCpuState *dst,const ArmCpuState *src) {
    typedef char size_check[(sizeof(ArmCpuState)%20u)==0u?1:-1]; (void)sizeof(size_check);
    uint32_t *d=(uint32_t*)dst; const uint32_t *s=(const uint32_t*)src;
    for(unsigned i=0;i<sizeof(ArmCpuState)/4u;i+=5u) {
        uint32_t a=s[i],b=s[i+1],c=s[i+2],e=s[i+3],f=s[i+4];
        d[i]=a; d[i+1]=b; d[i+2]=c; d[i+3]=e; d[i+4]=f;
    }
}
static unsigned done[2], slices[2], yields[2], writes[2], sends[2], receives[2];
/* DS main RAM: 4 MiB at 0x02000000. */
/* Global (not static) so native bank code can address them at link time. */
#ifndef PROBE_HOST_TEST
/* Step 4: the DS DTCM (16 KB, the game's stack and hot globals) lives in
   the PSP scratchpad (16 KB at 0x00010000, one-cycle, outside the 16 KB
   data cache). The linker script places the symbol there; reset zeroes it. */
/* nocommon: main.c m5_ram_kN segment symbols are .set relative to it */
uint32_t m5_ram[0x400000/4] __attribute__((nocommon));
extern uint32_t m5_dtcm[0x4000/4];
#else
uint32_t m5_ram[0x400000/4], m5_dtcm[0x4000/4];
#endif
#define ram m5_ram
#define dtcm m5_dtcm
static uint8_t itcm[0x8000] __attribute__((aligned(4)));
typedef uint32_t __attribute__((may_alias)) m5_u32a; /* aliasing-safe word load */
static uint32_t itcm_gen=1; /* bumped by every ITCM write */
#define ARM7_WRAM_IMAGE_BASE 0x037F8000u
#define ARM7_WRAM_IMAGE_SIZE 0x00018000u
static uint8_t __attribute__((aligned(64))) arm7_wram[ARM7_WRAM_IMAGE_SIZE];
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
/* ARM9 DIV/SQRT peripherals. The bounded runtime completes operations
   immediately after each operand/control write; guest result polling still
   observes the correct retained registers and error bits. */
static uint16_t math_divcnt, math_sqrtcnt;
static uint32_t math_div_numer[2], math_div_denom[2], math_div_quot[2], math_div_rem[2];
static uint32_t math_sqrt_val[2], math_sqrt_res;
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
static unsigned rom_capture_first_frame, rom_capture_done;
static unsigned rom_capture_target_frame; /* optional later host diagnostic */
static void render_frame_boundary(void);
static int execution_next_frame(void);
static void execution_slice(void);
static void dma_trigger(unsigned cpu,unsigned mode);
/* m5_irq_pending: exported for the native banks' inline MSR (native_prelude.h
   M5N_MSR_LIMIT); m5_msr_exact=1 (host: M5_MSR_EXACT=1) restores the old
   "every inline MSR drops the fast limit" rule for comparisons. */
uint32_t m5_irq_pending[2];
#define irq_pending m5_irq_pending
int m5_msr_exact;
static uint32_t irq_accepts[2], first_pc, first_cpu;
static uint32_t irq_trace_entry, irq_trace_handler, irq_trace_return;
static uint32_t irq_trace_vector, irq_trace_handler_pc;
/* HLE BIOS return token, not an address backed by BIOS instructions. */
#define IRQ_BIOS_RETURN 0xFFFFFE00u
#ifdef PROBE_HOST_TEST
#define M5_DISPATCH_REASON(n) (dispatch_reason=(n))
#else
#define M5_DISPATCH_REASON(n) ((void)0)
#endif
static unsigned irq_wrapper_active[2];
static uint32_t irq_frame_sp[2];
static void irq_bios_return(void);
static uint32_t fault_pc;
static uint32_t executed_pc[2];

static uint64_t math_words_u64(const uint32_t words[2]) {
    return (uint64_t)words[0] | ((uint64_t)words[1] << 32);
}

static int64_t math_s64(const uint32_t words[2]) {
    uint64_t bits=math_words_u64(words); int64_t value;
    memcpy(&value,&bits,sizeof(value)); return value;
}

static void math_store_s64(uint32_t words[2],int64_t value) {
    uint64_t bits; memcpy(&bits,&value,sizeof(bits));
    words[0]=(uint32_t)bits; words[1]=(uint32_t)(bits>>32);
}

static void math_finish_div(void) {
    math_divcnt &= (uint16_t)~0xC000u;
    unsigned mode=math_divcnt&3u;
    if(mode==0) {
        int32_t num=(int32_t)math_div_numer[0], den=(int32_t)math_div_denom[0];
        if(!den) {
            math_div_quot[0]=num<0?1u:0xFFFFFFFFu;
            math_div_quot[1]=num<0?0xFFFFFFFFu:0u;
            math_store_s64(math_div_rem,(int64_t)num);
        } else if(num==(int32_t)0x80000000u && den==-1) {
            math_store_s64(math_div_quot,(int64_t)0x80000000u); math_store_s64(math_div_rem,0);
        } else {   /* 32-bit divide (the Allegrex divider), not __divdi3 */
            math_store_s64(math_div_quot,(int64_t)(num/den));
            math_store_s64(math_div_rem,(int64_t)(num%den));
        }
    } else if(mode==1 || mode==3) {
        int64_t num=math_s64(math_div_numer), den=(int32_t)math_div_denom[0];
        if(!den) {
            math_store_s64(math_div_quot,num<0?1:-1); math_store_s64(math_div_rem,num);
        } else if(num==INT64_MIN && den==-1) {
            math_store_s64(math_div_quot,num); math_store_s64(math_div_rem,0);
        } else if(num==(int64_t)(int32_t)num && num!=(int64_t)INT32_MIN) {
            int32_t n=(int32_t)num, d=(int32_t)den;   /* fits: same quotient and remainder */
            math_store_s64(math_div_quot,(int64_t)(n/d)); math_store_s64(math_div_rem,(int64_t)(n%d));
        } else {
            math_store_s64(math_div_quot,num/den); math_store_s64(math_div_rem,num%den);
        }
    } else {
        int64_t num=math_s64(math_div_numer), den=math_s64(math_div_denom);
        if(!den) {
            math_store_s64(math_div_quot,num<0?1:-1); math_store_s64(math_div_rem,num);
        } else if(num==INT64_MIN && den==-1) {
            math_store_s64(math_div_quot,num); math_store_s64(math_div_rem,0);
        } else if(num==(int64_t)(int32_t)num && den==(int64_t)(int32_t)den && num!=(int64_t)INT32_MIN) {
            int32_t n=(int32_t)num, d=(int32_t)den;
            math_store_s64(math_div_quot,(int64_t)(n/d)); math_store_s64(math_div_rem,(int64_t)(n%d));
        } else {
            math_store_s64(math_div_quot,num/den); math_store_s64(math_div_rem,num%den);
        }
    }
    if((math_div_denom[0]|math_div_denom[1])==0u) math_divcnt|=0x4000u;
}

static void math_finish_sqrt(void) {
    math_sqrtcnt &= (uint16_t)~0x8000u;
    uint64_t value=(math_sqrtcnt&1u)?math_words_u64(math_sqrt_val):math_sqrt_val[0];
    /* floor(sqrt(value)), as the bit-pair loop it replaces: a single-
       precision estimate (one Newton step above 2^32), then exact integer
       correction, so float rounding only changes the step count. Checked
       against the loop on 107M values, edges included (scratchpad sqrt_test). */
    uint64_t r;
    if(!(value>>32)) r=(uint32_t)__builtin_sqrtf((float)(uint32_t)value);
    else {
        r=(uint64_t)__builtin_sqrtf((float)value);
        if(r>0xFFFFFFFFull) r=0xFFFFFFFFull;
        if(r) r=(r+value/r)>>1;
        if(r>0xFFFFFFFFull) r=0xFFFFFFFFull;
    }
    while(r*r>value) --r;
    while(r<0xFFFFFFFFull && (r+1u)*(r+1u)<=value) ++r;
    math_sqrt_res=(uint32_t)r;
}

/* Results are worked out when read (or saved), not on every operand write:
   the game writes 4 operand words per division. Same values: each finish
   rewrites every output from the current operands. */
static uint8_t math_div_dirty, math_sqrt_dirty;
static void math_resolve(void) {
    if(math_div_dirty) { math_div_dirty=0; math_finish_div(); }
    if(math_sqrt_dirty) { math_sqrt_dirty=0; math_finish_sqrt(); }
}
static int math_addr(uint32_t address) {
    return CurCPU==NDS_ARM9 &&
        ((address>=0x04000280u && address<0x04000284u) ||
         (address>=0x04000290u && address<0x040002C0u));
}

static uint32_t math_read(uint32_t address) {
    math_resolve();
    switch(address&~3u) {
    case 0x04000280u: return math_divcnt;
    case 0x04000290u: return math_div_numer[0];
    case 0x04000294u: return math_div_numer[1];
    case 0x04000298u: return math_div_denom[0];
    case 0x0400029Cu: return math_div_denom[1];
    case 0x040002A0u: return math_div_quot[0];
    case 0x040002A4u: return math_div_quot[1];
    case 0x040002A8u: return math_div_rem[0];
    case 0x040002ACu: return math_div_rem[1];
    case 0x040002B0u: return math_sqrtcnt;
    case 0x040002B4u: return math_sqrt_res;
    case 0x040002B8u: return math_sqrt_val[0];
    case 0x040002BCu: return math_sqrt_val[1];
    default: return 0;
    }
}

static void math_write(uint32_t address,uint32_t value,unsigned width) {
    uint32_t base=address&~3u, shift=(address&3u)*8u;
    uint32_t mask=width>=4u?0xFFFFFFFFu:(1u<<(width*8u))-1u;
    uint32_t bits=mask<<shift;
#define MATH_MERGE(dst) do { (dst)=((dst)&~bits)|((value<<shift)&bits); } while(0)
    switch(base) {
    case 0x04000280u: MATH_MERGE(math_divcnt); math_divcnt&=0xC003u; math_divcnt|=0x8000u; math_div_dirty=1; break;
    case 0x04000290u: MATH_MERGE(math_div_numer[0]); math_div_dirty=1; break;
    case 0x04000294u: MATH_MERGE(math_div_numer[1]); math_div_dirty=1; break;
    case 0x04000298u: MATH_MERGE(math_div_denom[0]); math_div_dirty=1; break;
    case 0x0400029Cu: MATH_MERGE(math_div_denom[1]); math_div_dirty=1; break;
    case 0x040002B0u: MATH_MERGE(math_sqrtcnt); math_sqrtcnt|=0x8000u; math_sqrt_dirty=1; break;
    case 0x040002B8u: MATH_MERGE(math_sqrt_val[0]); math_sqrt_dirty=1; break;
    case 0x040002BCu: MATH_MERGE(math_sqrt_val[1]); math_sqrt_dirty=1; break;
    default: break;
    }
#undef MATH_MERGE
}
static uint32_t recent_pc[2][16], recent_count[2];
static uint32_t read_pc[2], read_addr[2], read_value[2];
static const char *fault_reason = "NONE";
static FILE *log_file, *cartridge_file;

/* Wall-clock benchmark timing deliberately brackets only the bounded startup
   diagnostic: it excludes log/file-open and user interaction.  Guest-cycle
   timestamps are emulated time, so they must never be used as throughput. */
/* PSP self-profile: microseconds per subsystem, reported with PERF lines.
   Nested buckets (3D inside ARM9, capture inside display) are noted there. */
enum { PROF_ARM9, PROF_ARM7, PROF_RASTER, PROF_CAPTURE, PROF_DISPLAY, PROF_TIMERS,
       PROF_SOUND, PROF_COMPOSE, PROF_PRESENT, PROF_DMA, PROF_WINDOW, PROF_COUNT };
static uint32_t m5_prof_us[PROF_COUNT];
#ifndef PROBE_HOST_TEST
#define PROF_BEGIN() uint32_t prof_t0=sceKernelGetSystemTimeLow()
#define PROF_END(k) (m5_prof_us[k]+=sceKernelGetSystemTimeLow()-prof_t0)
#else
#define PROF_BEGIN() do{}while(0)
#define PROF_END(k) do{}while(0)
#endif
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
static unsigned return_depth_cpu[2];
static uint32_t return_stack_cpu[2][64];
/* The running CPU's return stack is its own return_stack_cpu[] row: a CPU
   switch moves the pointer (it used to copy the stack out and back in, about
   2,200 times per DS frame). return_stack_legacy only carries the old
   savestate record of the same name. */
#define RETURN_STACK_CAP 64u
static uint32_t *return_stack=return_stack_cpu[0];
static uint32_t return_stack_legacy[64];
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
    itcm_gen=itcm_gen+1u?itcm_gen+1u:1u;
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
#ifdef M5_PERF
#define M5_MODE_NAME "PERFORMANCE"
/* CPU interleave slice (system cycles) and frames per shown frame. */
#define M5_SLICE_SYS 64u
#define M5_FRAMESKIP 3u
#else
#define M5_MODE_NAME "DEVELOPMENT"
#define M5_SLICE_SYS 8u
#define M5_FRAMESKIP 1u
#endif
/* DS frames per presented PSP frame (1..M5_FRAMESKIP); the PSP viewer adapts
   it to the measured speed.  Presentation only: guest timing is unaffected. */
static unsigned present_interval=M5_FRAMESKIP;
/* Fast mode (owner-approved shortcuts; exact mode stays the reference).
   m5_slice_sys: how long one CPU runs before the other gets a turn. */
static int m5_dispatch_probe;
#ifdef M5_INTERP
static int m5_interp_fallback=1;
#else
static int m5_interp_fallback;
#endif
static unsigned long long m5_interp_insns[2];
static unsigned m5x_dispatches, gcache_hits;
static unsigned m5_interp_entries[2];
static int m5_fast=1;
/* Fast mode: raise the HBlank IRQ only on lines where vcount%stride==stride-1
   (1 = every line, exact). The renderer samples the display registers once,
   at line 192, so per-line HBlank effects (MPH's scan-visor brightness wave)
   only matter on line 191, which every power-of-two stride up to 64 keeps.
   Each HBlank IRQ wakes the game's waiting thread (two context switches). */
static unsigned m5_hblank_stride=32;
static unsigned m5_slice_sys=M5_SLICE_SYS, m5_fast_slice=512u; /* 1024 broke the gunship landing on host (BAD_READ 01FFFD84); 512 and 256 pass */
/* Fast mode: a longer slice while no game-card transfer or DMA is in flight
   (each CPU switch evicts the other CPU's code from the PSP's 16 KB
   instruction cache; bench: slice 2048 = -10% time). 0 = off. */
static unsigned m5_long_slice=2048u; /* landing (ship.state) and room walk pass on host, 2026-12-29 */
#ifndef M5_LEAN_BANKS_BUILT
#define M5_LEAN_BANKS_BUILT 0
#endif
static void m5_apply_fast(void) {
    m5_slice_sys=m5_fast?m5_fast_slice:M5_SLICE_SYS;
}
/* Build modes. Development (default): every code block is byte-checked on
   every dispatch and all memory goes through the checked bus. Performance
   (-DM5_PERF): main RAM and DTCM use the inline fast windows, and code
   checks are cached until a write touches the block's 4 KiB pages. */
#if defined(M5_PERF) && !defined(NDS_BUSF_PAGE_GEN_ONLY) && !defined(PROBE_HOST_TEST)
#error "M5_PERF needs -DNDS_BUSF_PAGE_GEN_ONLY on every unit"
#endif
/* Per-4KiB main-RAM write generations; every write path bumps them. */
uint32_t m5_ram_page_gen[0x400000u>>12];
#define ram_page_gen m5_ram_page_gen
static unsigned long long code_full_checks; /* full byte compares of code blocks */
static inline void ram_note_write(uint32_t a) {
    uint32_t p=((a-RAM_BASE)&0x3FFFFFu)>>12, g=ram_page_gen[p]+1u;
    ram_page_gen[p]=g?g:1u;
}
static uint32_t ram_range_gen(uint32_t start,uint32_t length) {
    uint32_t sum=0, first=((start-RAM_BASE)&0x3FFFFFu)>>12, last=((start+length-1u-RAM_BASE)&0x3FFFFFu)>>12;
    for(uint32_t p=first;;p=(p+1u)&0x3FFu) { sum+=ram_page_gen[p]; if(p==last) break; }
    return sum;
}
static void report(const char *fmt, ...);
uint32_t m5_dtcm_page_gen[4];
#define dtcm_page_gen m5_dtcm_page_gen
static void m5_sync_fast_windows(void) {
#ifdef M5_PERF
#if defined(PROBE_HOST_TEST) && !defined(NDS_BUSF_PAGE_GEN_ONLY)
    /* Host objects built with full provenance still record written bytes. */
    static uint8_t host_written_main[0x400000], host_written_dtcm[0x4000];
    g_busf_main.data=(uint8_t*)ram; g_busf_main.written=host_written_main;
    g_busf_dtcm.written=host_written_dtcm;
#else
    g_busf_main.data=(uint8_t*)ram; g_busf_main.written=NULL;
    g_busf_dtcm.written=NULL;
#endif
    g_busf_main.gen=ram_page_gen; g_busf_main.mask=0x3FFFFFu;
    g_busf_dtcm.data=(uint8_t*)dtcm;
    g_busf_dtcm.gen=dtcm_page_gen; g_busf_dtcm.mask=sizeof(dtcm)-1u;
    g_busf_dtcm_base=cp15_dtcm_region&0xFFFFF000u;
    g_busf_dtcm_limit=(cp15_control&(1u<<16))?sizeof(dtcm):0u;
    /* native_prelude.h M5N_KRAM: constant-address reads of 02000000-023FFFFF
       bypass the DTCM check, valid only while DTCM does not cover them. */
    if(g_busf_dtcm_limit && g_busf_dtcm_base+0x4000u>0x02000000u && g_busf_dtcm_base<0x02400000u) {
        static int warned; if(!warned) { warned=1; report("M5_KRAM_DTCM_OVERLAP base=%08X\n",(unsigned)g_busf_dtcm_base); }
    }
    g_busf_itcm_limit=0; /* ITCM stays on the checked bus. */
#endif
}
#define FIFO_SEND 0x04000188u
#define FIFO_RECV 0x04100000u
#define FIFO_CNT  0x04000184u
#define RECV_IRQ (1u << 18)

/* Two directional queues. Control/error/last-received state is per CPU. */
typedef struct { uint32_t words[16], last; unsigned head, count, error; } Queue;
static Queue queues[2]; /* indexed by sending CPU */
static uint16_t fifo_control[2];

static int report_to_screen=1; /* off while the game image is shown */
static void report(const char *fmt, ...) {
    char line[240]; va_list ap;
    va_start(ap,fmt); vsnprintf(line,sizeof(line),fmt,ap); va_end(ap);
#ifdef PROBE_HOST_TEST
    fputs(line,stdout);
#else
    if(report_to_screen) pspDebugScreenPrintf("%s",line);
#endif
    if(log_file) {
        fputs(line,log_file);
#ifdef PROBE_HOST_TEST
        fflush(log_file);
#else
        /* Each flush is a synchronous Memory Stick write. Flush at most every
           2 s, plus on stop/fault lines, so gameplay is not stalled by logging. */
        { static uint32_t last; uint32_t now=sceKernelGetSystemTimeLow();
          if(now-last>=2000000u || !strncmp(line,"STOP",4) || strstr(line,"FAULT")) { fflush(log_file); last=now; } }
#endif
    }
}
static void fault(const char *why, uint32_t pc) {
    if(!faults) { fault_reason=why; fault_pc=pc; first_pc=executed_pc[CurCPU] ? executed_pc[CurCPU] : g_cpu.R[15]; first_cpu=CurCPU; }
    ++faults; g_nds_unwinding=1; g_nds_fast_limit=0;
    if(log_file) fflush(log_file);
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
#define GX3D_VRAM_READ vram_texture_read_fast
#define GX3D_TEXTURE_BEGIN() vram_texture_begin()
#include "key_bus.h"
#include "touch_bus.h"
#include "timer_bus.h"
#define SND_ME_HOOKS
#include "sound_bus.h"
#include <malloc.h>
#include "me_sound.h"
#include "gx3d_cpu.h"
#include "display_bus.h"
#include "dma_bus.h"
#include "render2d.h"
#include "render_line.h"
#include "display_capture.h"
extern unsigned long long m5n_resume_misses; /* native banks: entries at a dropped label */
extern uint32_t m5h_calls;
#include "present_psp.h"
static void render_frame_compose(void);
/* VBlank start: compose the frame that lines 0..191 just showed, then publish
   the next 3D frame. Composing after the swap paired the next frame's 3D with
   this frame's 2D state; in dual-screen 3D (main 3D alternates screens while
   the sub engine shows the previous capture) both screens then showed one
   scene, on the wrong screen. Capture lines already ran before this point. */
static void render_frame_boundary(void) {
#ifdef PROBE_HOST_TEST
    {   /* M5_VIEW_ONLY=0|1 runs the PSP single-screen view (0 upper, 1 touch);
           M5_VIEW_TOGGLE=frame switches it once at that frame. */
        static int loaded, toggle=-1;
        if(!loaded) {
            const char *v=getenv("M5_VIEW_ONLY"), *t=getenv("M5_VIEW_TOGGLE");
            if(v) render_view_only=gx3d_view_only=atoi(v)?1:0;
            if(t) toggle=atoi(t);
            loaded=1;
        }
        if((int)display_frames==toggle && gx3d_view_only>=0) {
            render_view_only=gx3d_view_only^=1; gx3d_skip_build=0;
            fprintf(stderr,"VIEW_TOGGLE frame=%u view=%d\n",display_frames,gx3d_view_only);
        }
    }
#endif
    render_frame_compose();
    gx3d_vblank();
}
static void render_frame_compose(void) {
#ifdef PROBE_HOST_TEST
    /* Host-only scripted buttons, like a player holding keys over frame
       ranges: M5_HOST_INPUT="from-to:mask,..." with DS KEYINPUT bits
       (A=1 B=2 SELECT=4 START=8 ... X=400 Y=800). No guest state is
       written; only the keypad register/IRQ path sees these presses. */
    {
        static const char *script; static int loaded;
        if(!loaded) { script=getenv("M5_HOST_INPUT"); loaded=1; }
        /* Touch: "from-to:T<x>/<y>" holds the stylus at bottom-screen pixel x,y. */
        unsigned pressed=0, touching=0, tx=0, ty=0;
        for(const char *p=script;p && *p;) {
            char *end; unsigned long from=strtoul(p,&end,10), to=from, mask=0;
            unsigned is_touch=0, x=0, y=0;
            if(*end=='-') to=strtoul(end+1,&end,10);
            if(*end==':' && end[1]=='T') {
                is_touch=1; x=(unsigned)strtoul(end+2,&end,10);
                if(*end=='/') y=(unsigned)strtoul(end+1,&end,10);
            } else if(*end==':') mask=strtoul(end+1,&end,16);
            if(display_frames>=from && display_frames<=to) {
                if(is_touch) { touching=1; tx=x; ty=y; } else pressed|=(unsigned)mask;
            }
            p=strchr(end,','); if(p) ++p;
        }
        key_set_pressed(pressed);
        touch_set(touching,tx,ty);
        {   /* M5_SNAP_EVERY=N: save both screens every N frames (host only). */
            static unsigned every=0, loaded_every=0;
            if(!loaded_every) { const char *e=getenv("M5_SNAP_EVERY"); every=e?(unsigned)atoi(e):0u; loaded_every=1; }
            if(every && display_frames && !(display_frames%every)) {
                char path[64]; snprintf(path,sizeof(path),"build/snap-%05u.ppm",display_frames);
                render_snapshot(); render_dump(path);
            }
        }
        {   /* Report the frame where firmware user settings (calibration) change. */
            static uint32_t last=0xFFFFFFFFu;
            uint32_t now=ram[(0x3FFC80u+0x58u)/4u];
            if(now!=last) { fprintf(stderr,"USERINFO frame=%u cal0=%08X PC9=%08X PC7=%08X\n",display_frames,now,cpus[0].R[15],cpus[1].R[15]); last=now; }
        }
    }
    {   static int every=-1; if(every<0) every=getenv("M5_GE2D_CHECK")!=0;
        if(every && (rom_capture_done || (M5_FRAMESKIP>1u && rom_capture_target_frame && display_frames<rom_capture_target_frame))) { render_snapshot(); return; } }
#endif
    if(rom_capture_done) return;
    /* Frames before a set capture target are never shown: skip composing them. */
    if(M5_FRAMESKIP>1u && rom_capture_target_frame && display_frames<rom_capture_target_frame) return;
    { PROF_BEGIN(); render_snapshot(); PROF_END(PROF_COMPOSE); }
    rom_image_ready=0;
    for(unsigned engine=0;engine<2;engine++)
        if(!render_unsupported[engine] && render_nonuniform[engine] && graphics_vram_writes) {
            rom_image_ready=1; rom_image_engine=engine; break;
        }
    /* Capture a bounded continuation, not the first pixels of a startup fade.
       Nonuniform pixels still do not establish a recognizable game screen. */
    if(rom_image_ready && !rom_capture_first_frame)
        rom_capture_first_frame=display_frames+1u;
    if(rom_capture_target_frame ? display_frames>=rom_capture_target_frame :
       (rom_capture_first_frame && display_frames>=rom_capture_first_frame+15u))
        rom_capture_done=1;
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
    /* A ready data word triggers armed gamecard-mode DMA on the owning CPU
       (ARM9 start mode 5, ARM7 mode 2); the DMA read of 04100010 consumes it. */
    if(card.control&0x00800000u) dma_trigger(card.cpu,card.cpu?2u:5u);
}
static int card_io_write(uint32_t a,uint32_t value,unsigned width) {
    int result=card_write(a,value,width,CurCPU,
        CurCPU?g_runtime_cycles:g_runtime_cycles>>1,backup.control);
    g_nds_fast_limit=0; /* a card write can move the card deadline */
    if(result<0) fault(result==-2?"CARD_ROM_READ":"UNSUPPORTED_CARD_TRANSFER",a);
    return result!=0;
}
static uint32_t read_word(uint32_t a) {
    /* card_update() does nothing unless one of these is set. */
    if(card.deadline!=UINT64_MAX || card.irq || (card.control&0x00800000u)) card_update();
    /* Every device register below lives at 0x04xxxxxx: other addresses go
       straight to the memory checks (same order, same results). */
    if((a>>24)!=4u) goto memory;
    if(timer_address(a)) return timer_read(a);
    if(a>=0x040000B0u && a<0x040000F0u) return dma_read(a);
    if(gx3d_reg_addr(a)) return gx3d_read(a);
    if(sound_addr(a)) return sound_read(a);
    if(math_addr(a)) return math_read(a);
    if(is_display_register(a)) return display_read(a);
    if(a==0x04000130u || a==0x04000134u) return key_read(a);
    { uint32_t spi; if(spi_io_read(a,&spi)) return spi; }
    if(a==0x040001A4u) return card.control;
    if(a==0x04100010u) {
        uint32_t value=card_data(CurCPU?g_runtime_cycles:g_runtime_cycles>>1,backup.control);
        card_update(); return value;
    }

    if(a==0x040001A0u) return backup_read(CurCPU?g_runtime_cycles:g_runtime_cycles>>1);
memory:
    if(a < 0x00001000u) return 0; /* unmapped/null bus reads are open */
    if(a >= 0x08000000u && a < 0x0A000000u) return 0; /* card ROM window */
    if(itcm_contains(a)) return *(const m5_u32a*)(itcm+(a&0x7FFCu));
    /* Main RAM straight away: of the checks below only the literal words
       (pages 02004000 and 02380000) and DTCM can claim a main-RAM address. */
    if(a-RAM_BASE<0x01000000u && !(a&3u) && (a&~0xFFFu)!=0x02004000u && (a&~0xFFFu)!=0x02380000u && !dtcm_contains(a,4))
        return ram[((a-RAM_BASE)&0x3FFFFFu)/4];
    /* DTCM (the IRQ stack): no check below it claims a DTCM address. */
    if(!(a&3u) && (a>>24)!=4u && dtcm_contains(a,4)) return dtcm[(a-(cp15_dtcm_region&0xFFFFF000u))>>2];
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
#ifdef PROBE_HOST_TEST
/* M5_SLOW_CENSUS=1: count slow-path reads per CPU and 16 MB region (host only). */
static unsigned long long m5_slow_census[2][16]; static int m5_census_on=-1;
static uintptr_t m5_census_ra[4096]; static unsigned m5_census_ran[4096];
static uint32_t m5_census_a[4096]; static unsigned m5_census_an[4096]; /* region-2 addresses by 64-byte block */
static void m5_census_dump(void) {
    extern char __executable_start;
    for(unsigned i=0;i<4096;i++) if(m5_census_ran[i]>2000u)
        fprintf(stderr,"SLOW_CALLER off=%#lx count=%u\n",(unsigned long)(m5_census_ra[i]-(uintptr_t)&__executable_start),m5_census_ran[i]);
    for(unsigned i=0;i<4096;i++) if(m5_census_an[i]>2000u)
        fprintf(stderr,"SLOW_ADDR block=%08X count=%u\n",m5_census_a[i]<<6,m5_census_an[i]);
    for(unsigned c=0;c<2;c++) for(unsigned r=0;r<16;r++) if(m5_slow_census[c][r])
        fprintf(stderr,"SLOW_READ cpu=%u region=%02X count=%llu\n",c,r,m5_slow_census[c][r]);
}
#endif
#if defined(M5_PERF) && M5_LEAN_BANKS_BUILT
static int m5_in_interp; /* set while m5i_run interprets */
static void m5_update_fast_limit(void);
/* The SDK's GX-FIFO DMA helper (ITCM 01FF94AC / 01FF94F8) spins on
   "ldr r0,[r7]; ands r0,r0,#0x80000000; bne" until DMAxCNT bit 31 clears.
   DMA runs only when run_cpu starts a slice, so while bit 31 is set every
   pass reads the same value and changes nothing but 4 cycles (ldr 2, ands 1,
   taken branch 1). Skip the passes whose loop-head check would fall below
   the fast limit: the slow check would do nothing there either. */
static void m5_dma_poll_skip(uint32_t a) {
    uint32_t pc=g_cpu.R[15];
    if((pc!=0x01FF94F8u && pc!=0x01FF94ACu) || g_cpu.R[7]!=a || (g_cpu.cpsr&0x20u) || !itcm_contains(pc)) return;
    const uint8_t *c=itcm+(pc&0x7FFFu);
    uint32_t w0=c[0]|c[1]<<8|c[2]<<16|(uint32_t)c[3]<<24, w1=c[4]|c[5]<<8|c[6]<<16|(uint32_t)c[7]<<24,
             w2=c[8]|c[9]<<8|c[10]<<16|(uint32_t)c[11]<<24;
    if(w0!=0xE5970000u || w1!=0xE2100102u || w2!=0x1AFFFFFCu) return;
    m5_update_fast_limit();
    unsigned long long now=g_runtime_cycles, limit=g_nds_fast_limit;
    if(limit<=now+4u) return;
    g_runtime_cycles=now+((limit-1u-now)/4u)*4u;
}
#endif
uint32_t bus_read_u32_slow(uint32_t a) {
#ifdef PROBE_HOST_TEST
    if(m5_census_on<0) { m5_census_on=getenv("M5_SLOW_CENSUS")!=NULL; if(m5_census_on) atexit(m5_census_dump); }
    if(m5_census_on) { ++m5_slow_census[CurCPU][(a>>24)&15u];
        if(((a>>24)&15u)==2u||((a>>24)&15u)==3u||((a>>24)&15u)==4u) { uintptr_t ra=(uintptr_t)__builtin_return_address(0); unsigned h=(unsigned)(ra>>2)&4095u;
            while(m5_census_ra[h] && m5_census_ra[h]!=ra) h=(h+1u)&4095u; m5_census_ra[h]=ra; ++m5_census_ran[h];
            unsigned ah=(a>>6)&4095u; while(m5_census_a[ah] && m5_census_a[ah]!=(a>>6)) ah=(ah+1u)&4095u; m5_census_a[ah]=a>>6; ++m5_census_an[ah]; } }
#endif
    uint32_t value=read_word(a);
    read_pc[CurCPU]=g_cpu.R[15]; read_addr[CurCPU]=a; read_value[CurCPU]=value;
#if defined(M5_PERF) && M5_LEAN_BANKS_BUILT
    if(!CurCPU && (value&0x80000000u) && a-0x040000B8u<0x30u && (a-0x040000B8u)%12u==0u && !m5_in_interp &&
       dma_channels[0][(a-0x040000B8u)/12u].active) m5_dma_poll_skip(a);
#endif
    return value;
}
uint16_t bus_read_u16_slow(uint32_t a) {
#ifdef PROBE_HOST_TEST
    if(m5_census_on>0 && ((a>>24)&15u)==2u) { uintptr_t ra=(uintptr_t)__builtin_return_address(0)|1u; unsigned h=(unsigned)(ra>>2)&4095u;
        while(m5_census_ra[h] && m5_census_ra[h]!=ra) h=(h+1u)&4095u; m5_census_ra[h]=ra; ++m5_census_ran[h]; }
#endif
    uint32_t w=bus_read_u32_slow(a & ~3u);
    return (uint16_t)((w >> ((a&2u)*8u)) & 0xFFFFu);
}
uint8_t bus_read_u8_slow(uint32_t a) {
    uint32_t w=bus_read_u32_slow(a & ~3u);
    return (uint8_t)((w >> ((a&3u)*8u)) & 0xFFu);
}
void bus_write_u32_slow(uint32_t a,uint32_t v) {
    /* Device registers are all at 0x04xxxxxx; ITCM is the only other
       address the chain below claims. */
    if((a>>24)!=4u) { if(itcm_contains(a)) { itcm_write(a,v,4); return; } goto memory; }
    /* ARM9 3D registers (0x04000320-0x040006A3): no handler before
       gx3d_write in the chain below claims them on the ARM9. */
    if(!CurCPU && a-0x04000320u<0x384u) { if(gx3d_write(a,v,4)) return; }
    if(timer_write(a,v,4)) return;
    if(sound_write(a,v,4)) return;
    if(key_write(a,v,4)) return;
    if(spi_io_write(a,v,4)) return;
    if(dma_write(a,v,4)) return;
    if(gx3d_write(a,v,4)) return;
    if(math_addr(a)) { math_write(a,v,4); return; }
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
memory:
    if(arm7_wram_contains(a,4) && !(a&3u)) { memcpy(arm7_wram_ptr(a),&v,4); ++writes[CurCPU]; return; }
    if(dtcm_contains(a,4) && !(a&3u)) { dtcm[(a-(cp15_dtcm_region&0xFFFFF000u))>>2]=v; ++writes[CurCPU]; return; }
    if(video_ram_region(a)) { video_ram_write(a,v,4); return; }
    if((a>>24)==6u) { vram_write(a,v,4); return; }
    if(a>=RAM_BASE && a<0x03000000u && !(a&3)) {
        ram[((a-RAM_BASE)&0x3FFFFFu)/4]=v; ram_note_write(a); ++writes[CurCPU]; return;
    }
    if(a>=0x04000000u && a<0x04000300u && !(a&3u)) { if(is_display_register(a)) { if(!graphics_display_writes) first_display_addr=a; ++graphics_display_writes; } ++writes[CurCPU]; return; }
    if(a>=0x04000000u && a<0x05000000u) { ++writes[CurCPU]; return; }
    fault("BAD_WRITE",a);
}
void bus_write_u16_slow(uint32_t a,uint16_t v) {
    /* Device registers are all at 0x04xxxxxx; ITCM is the only other
       address the chain below claims. */
    if((a>>24)!=4u) { if(itcm_contains(a)) { itcm_write(a,v,2); return; } goto memory; }
    if(timer_write(a,v,2)) return;
    if(sound_write(a,v,2)) return;
    if(key_write(a,v,2)) return;
    if(spi_io_write(a,v,2)) return;
    if(dma_write(a,v,2)) return;
    if(gx3d_write(a,v,2)) return;
    if(math_addr(a)) { math_write(a,v,2); return; }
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
memory:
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
        *p=(*p & ~(0xFFFFu<<sh)) | ((uint32_t)v<<sh); ram_note_write(a); ++writes[CurCPU]; return;
    }
    if(a>=0x04000000u && a<0x05000000u) { ++writes[CurCPU]; return; }
    fault("BAD_WRITE",a);
}
void bus_write_u8_slow(uint32_t a,uint8_t v) {
    /* Device registers are all at 0x04xxxxxx; ITCM is the only other
       address the chain below claims. */
    if((a>>24)!=4u) { if(itcm_contains(a)) { itcm_write(a,v,1); return; } goto memory; }
    if(timer_write(a,v,1)) return;
    if(sound_write(a,v,1)) return;
    if(key_write(a,v,1)) return;
    if(spi_io_write(a,v,1)) return;
    if(dma_write(a,v,1)) return;
    if(gx3d_write(a,v,1)) return;
    if(math_addr(a)) { math_write(a,v,1); return; }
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
memory:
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
        ((uint8_t *)ram)[(a-RAM_BASE)&0x3FFFFFu]=v; ram_note_write(a); ++writes[CurCPU]; return;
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
static int slice_yield_defers_irq(void);
/* allow_irq=0 for backward-branch slice yields: their callers overwrite R15
   with the loop target after a true return, so an IRQ raised here (including
   one raised by the timer/card updates just above) is deferred to the loop
   head's instruction-boundary check on resume. */
/* Performance mode: the generated code skips runtime_should_yield_slow()
   while g_runtime_cycles < g_nds_fast_limit. Set that limit to the earliest
   cycle at which the slow check could do anything: slice end, next timer
   overflow or next card event. Pending IRQs, faults, unwinding and a ready
   card-DMA word keep the per-instruction slow check, as in development mode. */
static void m5_update_fast_limit(void) {
#ifdef M5_PERF
    /* A pending IRQ with CPSR.I set cannot be taken: keep the fast path.
       Every CPSR write that can clear I drops the limit to 0 (runtime_msr_cpsr,
       m5i_put/m5i_put_core, the lean banks' inline MSR), so the next yield
       check sees the IRQ exactly where the per-instruction check would. */
    if(faults || g_nds_unwinding || (irq_pending[CurCPU] && !(g_cpu.cpsr & CPSR_I_BIT)) || (card.control&0x00800000u)) {
        g_nds_fast_limit=0; return;
    }
    unsigned long long limit=CurCPU?ARM7Target:ARM9Target;
    if(timer_deadline[CurCPU]<limit) limit=timer_deadline[CurCPU];
    if(card.deadline!=UINT64_MAX) {
        unsigned long long c=CurCPU?card.deadline:card.deadline<<1;
        if(c<limit) limit=c;
    }
    g_nds_fast_limit=limit;
#endif
}
static bool should_yield_common(int allow_irq) {
    if(card.deadline!=UINT64_MAX || card.irq || (card.control&0x00800000u)) card_update();
#ifdef M5_PERF
    if(g_runtime_cycles>=timer_deadline[CurCPU])
#endif
    timer_tick(CurCPU,g_runtime_cycles);
    unsigned long long target=CurCPU?ARM7Target:ARM9Target;
    if(faults) return true;
    if(!allow_irq && slice_yield_defers_irq()) return true;
    if(irq_pending[CurCPU] && !(g_cpu.cpsr & CPSR_I_BIT)) { runtime_irq(g_cpu.R[15]); return true; }
    if(g_insn_count[CurCPU]>=instruction_limit) { fault("INSN_LIMIT",g_cpu.R[15]); return true; }
    if(g_runtime_cycles>=target) { g_nds_unwinding=1; return true; }
    m5_update_fast_limit();
    return false;
}
bool runtime_should_yield_slow(void) { return should_yield_common(1); }
/* Backward-branch yield: callers overwrite R15 with the loop target after a
   true return, so a pending IRQ must not be taken here (the handler's resume
   PC would be lost). Yield instead; the IRQ is taken at the loop head's
   instruction-boundary check on resume, with the loop head as return PC. */
static int slice_yield_defers_irq(void) {
    if(faults || !irq_pending[CurCPU] || (g_cpu.cpsr & CPSR_I_BIT)) return 0;
    g_nds_unwinding=1; return 1;
}
bool runtime_slice_yield(void) { return should_yield_common(0); }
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
/* N and Z from a result; C and V are left unchanged. */
void arm_set_nz(uint32_t r) {
    g_cpu.cpsr=(g_cpu.cpsr&~(CPSR_N_BIT|CPSR_Z_BIT)) | (r&0x80000000u) | (r?0:CPSR_Z_BIT);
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
/* Names disambiguate overlays sharing a start address (overlay 0 vs 1). */
static const char *const overlay_trace_names[]={
#define M5_BANK(cpu,start,end,thumb,fn) #fn,
#include "overlay0_banks.inc"
#undef M5_BANK
};
#endif
#ifdef M5_PERF
#define OVERLAY0_COUNT (sizeof(overlay0_bank_starts)/sizeof(overlay0_bank_starts[0]))
static const uint32_t overlay0_bank_starts[]={
#define M5_BANK(cpu,start,end,thumb,fn) start,
#include "overlay0_banks.inc"
#undef M5_BANK
};
static uint8_t overlay_check_state[OVERLAY0_COUNT];
static uint32_t overlay_check_gen[OVERLAY0_COUNT];
#endif
/* Interpreter fallback (interp_glue.cpp): guest code with no translated
   body runs through the reference ARM/THUMB interpreter instead of stopping.
   m5_dispatch_probe: the dispatchers only answer "is there a body?". */

static void m5_interp_note(uint32_t pc);
#ifdef M5_PERF
/* V48 guarded dispatch cache (ARM9 main RAM): pc -> the overlay0/m5x body
   the full lookup chose. Every candidate body for pc starts less than 4 KiB
   below pc and is at most 4 KiB long, so all of them lie inside the 12 KiB
   window from (pc page - 4 KiB); while no RAM page of that window has been
   written (same generation sum), the full lookup would choose the same body
   (startup and ITCM banks never claim a main-RAM pc they once declined). */
/* Narrowed: the entry keeps the union of every overlay0/m5x body covering
   pc (cov_lo..cov_hi, collected by the lookups) and checks that range. */
static struct { uint32_t key, gen, lo, len; void (*run)(void); } gcache[4096];
static uint32_t cov_lo, cov_hi; /* union of covering bodies for the pc being looked up */
static inline void cov_reset(uint32_t pc) { cov_lo=pc; cov_hi=pc+1u; }
static inline void cov_add(uint32_t a,uint32_t b) { if(a<cov_lo) cov_lo=a; if(b>cov_hi) cov_hi=b; }
static inline unsigned gcache_slot(uint32_t pc) { return ((pc>>1)^(pc>>13))&4095u; }
static void gcache_put(uint32_t pc,unsigned thumb,void (*run)(void)) {
    if(pc-0x02000000u>=0x00400000u) return;
    unsigned k=gcache_slot(pc); gcache[k].key=pc|thumb; gcache[k].lo=cov_lo; gcache[k].len=cov_hi-cov_lo;
    gcache[k].gen=ram_range_gen(cov_lo,cov_hi-cov_lo); gcache[k].run=run;
}
#else
#define gcache_put(pc,thumb,run) ((void)0)
#define cov_reset(pc) ((void)0)
#define cov_add(a,b) ((void)0)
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
    /* Overlays that share an address range (overlay 1 loads over the start
       of overlay 0) contribute overlapping entries. Consider every entry
       covering pc, nearest start first; generated bodies are at most 4096
       bytes (measured), so a start 4 KiB or more below pc cannot cover it. Run only
       the one whose entire guarded body matches resident RAM; never run
       stale code after replacement or modification. */
    unsigned covered=0;
    cov_reset(pc);
    for(unsigned k=lo;k && banks[k-1].start+0x1000u>pc;k--)
        if(pc<banks[k-1].end && thumb==banks[k-1].thumb) cov_add(banks[k-1].start,banks[k-1].end);
    for(unsigned k=lo;k && banks[k-1].start+0x1000u>pc;k--) {
        if(pc>=banks[k-1].end || thumb!=banks[k-1].thumb) continue;
        covered=1;
        uint32_t start=banks[k-1].start, length=banks[k-1].end-start;
#ifdef M5_PERF
        uint32_t gen=ram_range_gen(start,length);
        if(!overlay_check_state[k-1] || overlay_check_gen[k-1]!=gen) {
            overlay_check_state[k-1]=memcmp((uint8_t*)ram+start-0x02000000u,expected+offsets[k-1],length)?2:1;
            overlay_check_gen[k-1]=gen; ++code_full_checks;
        }
        if(overlay_check_state[k-1]!=1) continue;
#else
        ++code_full_checks;
        if(memcmp((uint8_t*)ram+start-0x02000000u,expected+offsets[k-1],length)) continue;
#endif
        if(m5_dispatch_probe) return 1;
        ++overlay_dispatches;
#ifdef PROBE_HOST_TEST
        overlay_trace_used[k-1]=1;
#endif
        gcache_put(pc,thumb,banks[k-1].run);
        g_cpu.R[15]=pc; banks[k-1].run(); return 1;
    }
    if(covered && !m5_interp_fallback && !m5_dispatch_probe) { fault("OVERLAY_CODE_MISMATCH",pc); return 1; }
    return 0;
}
/* Recovered ITCM bodies outside the startup banks (explicit admission only;
   see itcm_banks.inc). Run only while live ITCM holds their exact bytes. */
static const struct { uint32_t start,end; unsigned thumb; void (*run)(void); } itcm_extra_banks[]={
#define M5_BANK(cpu,start,end,thumb,fn) {start,end,thumb,fn},
#include "itcm_banks.inc"
#undef M5_BANK
};
#define ITCM_EXTRA_COUNT (sizeof(itcm_extra_banks)/sizeof(itcm_extra_banks[0]))
#ifdef PROBE_HOST_TEST
static uint8_t itcm_trace_used[ITCM_EXTRA_COUNT+1];
#endif
static int dispatch_itcm_extra(uint32_t pc, unsigned thumb) {
    static const uint8_t expected[]={
#include "itcm_bytes.inc"
    0};
    static const uint32_t offsets[]={
#include "itcm_offsets.inc"
    0u};
    if(CurCPU!=NDS_ARM9 || !ITCM_EXTRA_COUNT || !itcm_contains(pc)) return 0;
    unsigned lo=0,hi=ITCM_EXTRA_COUNT;
    while(lo<hi) {
        unsigned mid=lo+(hi-lo)/2;
        if(itcm_extra_banks[mid].start<=pc) lo=mid+1; else hi=mid;
    }
    if(!lo || pc>=itcm_extra_banks[lo-1].end || thumb!=itcm_extra_banks[lo-1].thumb) return 0;
    uint32_t start=itcm_extra_banks[lo-1].start, length=itcm_extra_banks[lo-1].end-start;
#ifdef M5_PERF
    static uint32_t itcm_checked_gen[ITCM_EXTRA_COUNT+1];
    if(itcm_checked_gen[lo-1]!=itcm_gen) {
        ++code_full_checks;
        if(memcmp(itcm+(start&0x7FFFu),expected+offsets[lo-1],length)) {
            if(m5_interp_fallback || m5_dispatch_probe) return 0;
            fault("ITCM_CODE_MISMATCH",pc); return 1;
        }
        itcm_checked_gen[lo-1]=itcm_gen;
    }
#else
    ++code_full_checks;
    if(memcmp(itcm+(start&0x7FFFu),expected+offsets[lo-1],length)) {
        if(m5_interp_fallback || m5_dispatch_probe) return 0;
        fault("ITCM_CODE_MISMATCH",pc); return 1;
    }
#endif
    if(m5_dispatch_probe) return 1;
#ifdef PROBE_HOST_TEST
    itcm_trace_used[lo-1]=1;
#endif
    g_cpu.R[15]=pc; itcm_extra_banks[lo-1].run(); return 1;
}
#ifdef PROBE_HOST_TEST
static unsigned dispatch_reason;
static uint8_t irq_ring_reason[64];
static uint32_t irq_ring_pc[64], irq_ring_sp[64], irq_ring_pos;
static uint8_t irq_ring_mode[64];
static unsigned long long irq_ring_insn[64];
static void irq_ring_note(uint32_t pc) {
    unsigned i=irq_ring_pos&63u;
    irq_ring_pc[i]=pc; irq_ring_sp[i]=g_cpu.R[13]; irq_ring_mode[i]=(uint8_t)(g_cpu.cpsr&0x1Fu);
    irq_ring_insn[i]=g_insn_count[0]; irq_ring_reason[i]=(uint8_t)dispatch_reason; ++irq_ring_pos;
}
#define STARTUP_TRACE_MAX 8192u
static uint8_t startup_trace_used[STARTUP_TRACE_MAX];
static uint32_t startup_trace_start[STARTUP_TRACE_MAX];
static uint8_t startup_trace_cpu[STARTUP_TRACE_MAX];
#endif
typedef struct {
    unsigned cpu;
    uint32_t start, end;
    unsigned thumb;
    void (*run)(void);
} M5StartupBank;
#ifndef M5_STARTUP_BANKS_INCLUDE
#define M5_STARTUP_BANKS_INCLUDE "startup_banks.inc"
#endif
static const M5StartupBank m5_startup_banks[]={
#define M5_BANK(cpu,start,end,thumb,fn) {cpu,start,end,thumb,fn},
#include M5_STARTUP_BANKS_INCLUDE
#undef M5_BANK
};

/* Lookup without entering the generated body.  This is deliberately limited
   to immutable startup banks; overlays and ITCM still go through their byte
   guards and can never be cached here. */
static const M5StartupBank *m5_lookup_startup_bank(uint32_t pc, unsigned thumb) {
    unsigned lo=0, hi=sizeof(m5_startup_banks)/sizeof(m5_startup_banks[0]);
    pc &= ~1u;
    if(!thumb && (pc&3u)) return NULL;
    while(lo<hi) {
        unsigned mid=lo+(hi-lo)/2;
        if(m5_startup_banks[mid].cpu<CurCPU ||
           (m5_startup_banks[mid].cpu==CurCPU && m5_startup_banks[mid].start<=pc)) lo=mid+1;
        else hi=mid;
    }
    if(lo && m5_startup_banks[lo-1].cpu==CurCPU &&
       pc<m5_startup_banks[lo-1].end && m5_startup_banks[lo-1].thumb==thumb)
        return &m5_startup_banks[lo-1];
    return NULL;
}

static int m5_interp_all=-1; /* host test: interpret every body of this CPU */
#ifdef M5_M5X
/* V48 m5x extra bank (tools/build_m5x_bank.py): translated bodies for code
   the Fast set otherwise interprets. Every body is guarded by its original
   bytes, as overlay0's, and runs only while RAM still holds them. */
#define M5X_BANK(start,end,thumb,fn) void fn(void);
#include "m5x_banks.inc"
#undef M5X_BANK
static int dispatch_m5x(uint32_t pc, unsigned thumb) {
    static const uint8_t expected[]={
#include "m5x_bytes.inc"
    };
    static const uint32_t offsets[]={
#include "m5x_offsets.inc"
    };
    static const struct { uint32_t start,end; unsigned thumb; void (*run)(void); } banks[]={
#define M5X_BANK(start,end,thumb,fn) {start,end,thumb,fn},
#include "m5x_banks.inc"
#undef M5X_BANK
    };
    enum { N=sizeof(banks)/sizeof(banks[0]) };
    static uint8_t state[N]; static uint32_t gen_seen[N];
    if(CurCPU!=NDS_ARM9) return 0;
    const int in_itcm=itcm_contains(pc);
    if(in_itcm) { if(pc-0x01FF8000u>=0x8000u) return 0; } /* bodies are for the 01FF8000 mirror only */
    else if(pc-0x02000000u>=0x00400000u) return 0;
    unsigned lo=0,hi=N;
    while(lo<hi) { unsigned mid=lo+(hi-lo)/2; if(banks[mid].start<=pc) lo=mid+1; else hi=mid; }
    for(unsigned k=lo;k && banks[k-1].start+0x1000u>pc;k--)
        if(pc<banks[k-1].end && thumb==banks[k-1].thumb) cov_add(banks[k-1].start,banks[k-1].end);
    for(unsigned k=lo;k && banks[k-1].start+0x1000u>pc;k--) {
        if(pc>=banks[k-1].end || thumb!=banks[k-1].thumb) continue;
        uint32_t start=banks[k-1].start, length=banks[k-1].end-start;
        if((start<0x02000000u)!=(in_itcm!=0)) continue;
        uint32_t gen=in_itcm?itcm_gen:ram_range_gen(start,length);
        if(!state[k-1] || gen_seen[k-1]!=gen) {
            const uint8_t *live=in_itcm?itcm+(start&0x7FFFu):(uint8_t*)ram+start-0x02000000u;
            state[k-1]=memcmp(live,expected+offsets[k-1],length)?2:1;
            gen_seen[k-1]=gen; ++code_full_checks;
        }
        if(state[k-1]!=1) continue;
        if(m5_dispatch_probe) return 1;
        ++m5x_dispatches;
        if(!in_itcm) gcache_put(pc,thumb,banks[k-1].run);
        g_cpu.R[15]=pc; banks[k-1].run(); return 1;
    }
    return 0;
}
#else
static int dispatch_m5x(uint32_t pc, unsigned thumb) { (void)pc; (void)thumb; return 0; }
#endif
#ifdef M5_PERF
static inline int gcache_try(uint32_t pc,unsigned thumb) {
    if(CurCPU!=NDS_ARM9 || pc-0x02000000u>=0x00400000u) return 0;
    unsigned g=gcache_slot(pc);
    if(gcache[g].run && gcache[g].key==(pc|thumb) && gcache[g].gen==ram_range_gen(gcache[g].lo,gcache[g].len)) {
        if(m5_dispatch_probe) return 1;
        ++gcache_hits;
        g_cpu.R[15]=pc; gcache[g].run(); return 1;
    }
    return 0;
}
#else
#define gcache_try(pc,thumb) 0
#endif
static int dispatch_startup_bank(uint32_t pc) {
    unsigned thumb=!!(g_cpu.cpsr&CPSR_T_BIT);
    if((int)CurCPU==m5_interp_all) return 0;
    pc&=~1u;
    if(!thumb && (pc&3u)) return 0;
#ifdef M5_PERF
    /* Startup banks are immutable (no byte guard in either mode), so a
       resolved (cpu,pc,thumb) -> body mapping never changes. */
    static struct { uint32_t key; uint32_t cpu; void (*run)(void); } dcache[8192];
    uint32_t key=pc|thumb, slot=((pc>>1)^(pc>>13)^CurCPU)&8191u;
    if(dcache[slot].run && dcache[slot].key==key && dcache[slot].cpu==CurCPU) {
        if(m5_dispatch_probe) return 1;
        g_cpu.R[15]=pc; dcache[slot].run(); return 1;
    }
    if(gcache_try(pc,thumb)) return 1;
#endif
    unsigned lo=0, hi=sizeof(m5_startup_banks)/sizeof(m5_startup_banks[0]);
    while(lo<hi) {
        unsigned mid=lo+(hi-lo)/2;
        if(m5_startup_banks[mid].cpu<CurCPU ||
           (m5_startup_banks[mid].cpu==CurCPU && m5_startup_banks[mid].start<=pc)) lo=mid+1;
        else hi=mid;
    }
    if(lo && m5_startup_banks[lo-1].cpu==CurCPU && pc<m5_startup_banks[lo-1].end && m5_startup_banks[lo-1].thumb==thumb) {
        if(m5_dispatch_probe) return 1;
#ifdef PROBE_HOST_TEST
        if(CurCPU==NDS_ARM9) irq_ring_note(pc);
        if(lo-1<STARTUP_TRACE_MAX) { startup_trace_used[lo-1]=1; startup_trace_start[lo-1]=m5_startup_banks[lo-1].start; startup_trace_cpu[lo-1]=(uint8_t)m5_startup_banks[lo-1].cpu; }
#endif
#ifdef M5_PERF
        dcache[slot].key=key; dcache[slot].cpu=CurCPU; dcache[slot].run=m5_startup_banks[lo-1].run;
#endif
        g_cpu.R[15]=pc; m5_startup_banks[lo-1].run(); return 1;
    }
    if(dispatch_itcm_extra(pc,thumb)) return 1;
    return dispatch_overlay0(pc,thumb) || dispatch_m5x(pc,thumb);
}
#if defined(M5_PERF) && defined(M5_ENABLE_DIRECT_LINK) && !defined(M5_DISABLE_DIRECT_LINK)
/* Negative entries: the target is not a startup bank on this CPU. Startup
   banks are immutable, so a miss is permanent; the target still goes
   through the ITCM/overlay byte guards on every use, never cached. */
static const M5StartupBank m5_link_miss[2]={{0,0,0,0,NULL},{1,0,0,0,NULL}};
#endif
/* Returns 1 when the slot's target (a startup bank) ran. Sets *known_miss
   when the target is known not to be a startup bank on this CPU. */
static int runtime_link_startup_fast(NdsLinkSlot *s,int *known_miss) {
#if defined(M5_PERF) && defined(M5_ENABLE_DIRECT_LINK) && !defined(M5_DISABLE_DIRECT_LINK)
    unsigned thumb=!!(g_cpu.cpsr&CPSR_T_BIT);
    uint32_t target=s->target_pc & ~1u;
    uint32_t key=target | thumb;
    const M5StartupBank *bank=(const M5StartupBank *)s->guard;
    /* Keep CPU separate from the address: packing it into a high address
       bit would alias valid ARM7 targets with invalid ARM9 targets. */
    if(s->key!=key || !bank || bank->cpu!=CurCPU) {
        bank=(!thumb && (target&3u))?NULL:m5_lookup_startup_bank(target,thumb);
        if(!bank) bank=&m5_link_miss[CurCPU&1u];
        s->guard=bank; s->fn=bank->run; s->key=key;
    }
    if(bank->run) {
#ifdef PROBE_HOST_TEST
        unsigned index=(unsigned)(bank-m5_startup_banks);
        if(CurCPU==NDS_ARM9) irq_ring_note(target);
        if(index<STARTUP_TRACE_MAX) {
            startup_trace_used[index]=1; startup_trace_start[index]=bank->start;
            startup_trace_cpu[index]=(uint8_t)bank->cpu;
        }
#endif
        if(m5_dispatch_probe) return 1;
        g_cpu.R[15]=target;
        bank->run();
        return 1;
    }
    /* Known miss: the caller goes straight to the guarded dispatchers. */
    *known_miss=1;
    return 0;
#else
    (void)s; (void)known_miss;
    return 0;
#endif
}
#ifdef PROBE_HOST_TEST
static unsigned m5_link_depth;
static int runtime_link_dispatch_inner(NdsLinkSlot *s);
static int runtime_link_dispatch(NdsLinkSlot *s) {
    if(++m5_link_depth==20000u && getenv("M5_DEPTH_DEBUG")) {
        fprintf(stderr,"DEPTH cpu=%u target=%08X cycles=%llu fast_limit=%llu target9=%llu target7=%llu unw=%u halted=%u,%u irqp=%u IE=%08X IF=%08X IME=%u cpsr=%08X\n",
            (unsigned)CurCPU,s->target_pc,(unsigned long long)g_runtime_cycles,(unsigned long long)g_nds_fast_limit,
            (unsigned long long)ARM9Target,(unsigned long long)ARM7Target,(unsigned)g_nds_unwinding,cpu_halted[0],cpu_halted[1],
            (unsigned)irq_pending[CurCPU],IE[CurCPU],IF[CurCPU],(unsigned)IME[CurCPU],g_cpu.cpsr);
    }
    int r=runtime_link_dispatch_inner(s); --m5_link_depth; return r;
}
static int runtime_link_dispatch_inner(NdsLinkSlot *s) {
#else
static int runtime_link_dispatch(NdsLinkSlot *s) {
#endif
    int known_miss=0;
    if(runtime_link_startup_fast(s,&known_miss)) return 1;
    if(known_miss) {
        /* What dispatch_startup_bank() does after its startup search fails. */
        unsigned thumb=!!(g_cpu.cpsr&CPSR_T_BIT);
        uint32_t pc=s->target_pc&~1u;
        if(!thumb && (pc&3u)) return 0;
        return gcache_try(pc,thumb) || dispatch_itcm_extra(pc,thumb) || dispatch_overlay0(pc,thumb) || dispatch_m5x(pc,thumb);
    }
    return dispatch_startup_bank(s->target_pc);
}
void runtime_dispatch_with_exchange(uint32_t pc) {
    if(irq_wrapper_active[CurCPU] && pc == IRQ_BIOS_RETURN) {
        irq_bios_return();
        return;
    }
    M5_DISPATCH_REASON(1); if(dispatch_startup_bank(pc)) return;
    if(m5_interp_fallback) { m5_interp_note(pc); return; }
    fault("UNSUPPORTED_EXCHANGE",pc);
}
void runtime_link_branch(NdsLinkSlot *s) {
    M5_DISPATCH_REASON(2); if(!runtime_link_dispatch(s)) { if(m5_interp_fallback) m5_interp_note(s->target_pc); else fault("UNSUPPORTED_BRANCH",s->target_pc); }
}
void runtime_link_fallthrough(NdsLinkSlot *s) {
    M5_DISPATCH_REASON(3); if(!runtime_link_dispatch(s)) { if(m5_interp_fallback) m5_interp_note(s->target_pc); else fault("UNSUPPORTED_FALLTHROUGH",s->target_pc); }
}
void runtime_link_call(NdsLinkSlot *s) {
    M5_DISPATCH_REASON(4); if(!runtime_link_dispatch(s)) { if(m5_interp_fallback) m5_interp_note(s->target_pc); else fault("UNSUPPORTED_CALL",s->target_pc); }
}
void runtime_call_push_return(uint32_t pc) {
    unsigned capacity=RETURN_STACK_CAP;
    if(return_depth>=capacity) {
        /* Same bounded-cache policy as pinned runtime_arm.cpp. Dropped
           hints fall back to normal guest-PC dispatch. */
        unsigned keep=capacity/2;
        memmove(return_stack,return_stack+return_depth-keep,keep*sizeof(return_stack[0]));
        return_depth=keep;
    }
    return_stack[return_depth++] = (pc & ~1u) | ((g_cpu.cpsr & CPSR_T_BIT) ? 1u : 0u);
}
/* Native banks (tools/native_banks.py): the caller's T bit comes from its
   local CPSR copy, and an entry at a PC with no resume label is interpreted
   up to its next branch, like any PC with no generated code. */
void m5n_push_return_t(uint32_t pc, uint32_t thumb) {
    unsigned capacity=RETURN_STACK_CAP;
    if(return_depth>=capacity) {
        unsigned keep=capacity/2;
        memmove(return_stack,return_stack+return_depth-keep,keep*sizeof(return_stack[0]));
        return_depth=keep;
    }
    return_stack[return_depth++] = (pc & ~1u) | (thumb ? 1u : 0u);
}
static void m5_interp_exec(void);
unsigned long long m5n_resume_misses;
uint32_t m5h_calls; /* native_hand.h bodies run (fast mode) */
#ifdef M5N_OOL
/* -DM5N_OOL: the ARM9 fast-mode banks call these instead of expanding the
   memory fast path inline at every access (native_prelude.h). Same logic as
   M5N_R/M5N_W: unaligned -> slow bus, DTCM, main RAM (+page generation),
   else the slow bus. Smaller code for the PSP's 16 KB instruction cache. */
/* V60: the aligned DTCM and main-RAM cases (same order as the chain) need
   no stack frame; everything else is a tail call to the full chain. */
#define M5O_R(T, name, slow) __attribute__((noinline)) static uint32_t name##_rest(uint32_t a); \
    __attribute__((noinline)) uint32_t name(uint32_t a) { \
    if (__builtin_expect(!(a & (sizeof(T) - 1u)), 1)) { \
        if (a - g_busf_dtcm_base < g_busf_dtcm_limit) return *(T *)((uint8_t *)m5_dtcm + (a & 0x3FFFu)); \
        if (__builtin_expect(a - 0x02000000u < 0x01000000u, 1)) return *(T *)((uint8_t *)m5_ram + (a & 0x3FFFFFu)); } \
    return name##_rest(a); } \
    __attribute__((noinline)) static uint32_t name##_rest(uint32_t a) { \
    if (a & (sizeof(T) - 1u)) return slow(a); \
    if (a - g_busf_dtcm_base < g_busf_dtcm_limit) return *(T *)((uint8_t *)m5_dtcm + (a & 0x3FFFu)); \
    if ((a >> 24) == 2u) return *(T *)((uint8_t *)m5_ram + (a << 10 >> 10)); \
    /* ITCM reads: read_word's first memory check (V57 census: ~430 per frame) */ \
    if (a < 0x02000000u && itcm_contains(a)) return *(T *)(itcm + (a & 0x7FFFu)); \
    return slow(a); }
#define M5O_W(T, name, slow) __attribute__((noinline)) static void name##_rest(uint32_t a, uint32_t v); \
    __attribute__((noinline)) void name(uint32_t a, uint32_t v) { \
    if (__builtin_expect(!(a & (sizeof(T) - 1u)), 1) && a - g_busf_dtcm_base < g_busf_dtcm_limit) { \
        *(T *)((uint8_t *)m5_dtcm + (a & 0x3FFFu)) = (T)v; return; } \
    if (__builtin_expect(a - 0x02000000u < 0x01000000u, 1) && __builtin_expect(!(a & (sizeof(T) - 1u)), 1)) { \
        uint32_t o = a & 0x3FFFFFu, g; *(T *)((uint8_t *)m5_ram + o) = (T)v; \
        g = m5_ram_page_gen[o >> 12] + 1u; m5_ram_page_gen[o >> 12] = g + (g == 0u); return; } \
    name##_rest(a, v); } \
    __attribute__((noinline)) static void name##_rest(uint32_t a, uint32_t v) { \
    if (a & (sizeof(T) - 1u)) { slow(a, (T)v); return; } \
    if (a - g_busf_dtcm_base < g_busf_dtcm_limit) { *(T *)((uint8_t *)m5_dtcm + (a & 0x3FFFu)) = (T)v; return; } \
    if ((a >> 24) == 2u) { uint32_t o = a << 10 >> 10, g; *(T *)((uint8_t *)m5_ram + o) = (T)v; \
        g = m5_ram_page_gen[o >> 12] + 1u; m5_ram_page_gen[o >> 12] = g + (g == 0u); return; } \
    slow(a, (T)v); }
M5O_R(uint32_t, m5o_r32, bus_read_u32_slow)
M5O_R(uint16_t, m5o_r16, bus_read_u16_slow)
M5O_R(uint8_t, m5o_r8, bus_read_u8_slow)
M5O_W(uint32_t, m5o_w32, bus_write_u32_slow)
M5O_W(uint16_t, m5o_w16, bus_write_u16_slow)
M5O_W(uint8_t, m5o_w8, bus_write_u8_slow)
/* V63: native_prelude.h M5N_KLD segment symbols, m5_ram + n*32 KB. */
#ifdef __mips__
#define M5_KSEG(n) ".globl m5_ram_k" #n "\n.set m5_ram_k" #n ", m5_ram+" #n "*0x8000\n"
#define M5_KSEG8(a,b,c,d,e,f,g,h) M5_KSEG(a) M5_KSEG(b) M5_KSEG(c) M5_KSEG(d) M5_KSEG(e) M5_KSEG(f) M5_KSEG(g) M5_KSEG(h)
__asm__(
M5_KSEG8(0,1,2,3,4,5,6,7)
M5_KSEG8(8,9,10,11,12,13,14,15)
M5_KSEG8(16,17,18,19,20,21,22,23)
M5_KSEG8(24,25,26,27,28,29,30,31)
M5_KSEG8(32,33,34,35,36,37,38,39)
M5_KSEG8(40,41,42,43,44,45,46,47)
M5_KSEG8(48,49,50,51,52,53,54,55)
M5_KSEG8(56,57,58,59,60,61,62,63)
M5_KSEG8(64,65,66,67,68,69,70,71)
M5_KSEG8(72,73,74,75,76,77,78,79)
M5_KSEG8(80,81,82,83,84,85,86,87)
M5_KSEG8(88,89,90,91,92,93,94,95)
M5_KSEG8(96,97,98,99,100,101,102,103)
M5_KSEG8(104,105,106,107,108,109,110,111)
M5_KSEG8(112,113,114,115,116,117,118,119)
M5_KSEG8(120,121,122,123,124,125,126,127)
);
#endif
/* V63: ARM LDR/LDRH/STR/STRH with their unaligned-address rules (what the
   generated code did around m5o_r32/m5o_r16/m5o_w32/m5o_w16). */
__attribute__((noinline)) uint32_t m5o_ldr32(uint32_t a) {
    if(__builtin_expect(!(a&3u),1)) {
        if(a-g_busf_dtcm_base<g_busf_dtcm_limit) return m5_dtcm[(a&0x3FFFu)>>2];
        if(__builtin_expect(a-0x02000000u<0x01000000u,1)) return m5_ram[(a&0x3FFFFFu)>>2];
        return m5o_r32_rest(a);
    }
    { uint32_t w=m5o_r32(a&~3u), r=(a&3u)*8u; return (w>>r)|(w<<(32u-r)); }
}
__attribute__((noinline)) uint32_t m5o_ldrh(uint32_t a) {
    if(__builtin_expect(!(a&1u),1)) return (uint16_t)m5o_r16(a);
    { uint32_t h=(uint16_t)m5o_r16(a&~1u); return (h>>8)|(h<<24); }
}
__attribute__((noinline)) void m5o_str32(uint32_t a, uint32_t v) { m5o_w32(a&~3u,v); }
__attribute__((noinline)) void m5o_strh(uint32_t a, uint32_t v) { m5o_w16(a&~1u,(uint16_t)v); }
#endif
/* The bank exists, so run_cpu would dispatch the same PC again: interpret
   here, from pc up to the next branch into generated code, then unwind so
   run_cpu dispatches wherever that left R15. */
void m5n_resume_miss(uint32_t pc) {
    ++m5n_resume_misses;
#ifdef PROBE_HOST_TEST
    { static int init, on; static uint32_t seen[16384];
      if(!init) { init=1; on=getenv("M5_RESUME_LOG")!=0; }
      if(on) { uint32_t k=pc|((uint32_t)CurCPU<<31); unsigned h=(k*2654435761u)>>18;
        while(seen[h] && seen[h]!=k) h=(h+1u)&16383u;
        if(!seen[h]) { seen[h]=k; fprintf(stderr,"RESUME_MISS cpu=%u pc=%08X lr=%08X cpsr=%08X\n",CurCPU,pc,g_cpu.R[14],g_cpu.cpsr); } } }
#endif
    if(m5_interp_fallback) { g_cpu.R[15]=pc&~1u; m5_interp_exec(); g_nds_unwinding=1; return; }
    runtime_dispatch_bad_entry(pc);
}
void runtime_call_cancel_return(uint32_t pc) {
    if(return_depth && (return_stack[return_depth-1] & ~1u) == (pc & ~1u)) --return_depth;
}
/* V63 fused call (native_prelude.h): the call-site sequence of the native
   banks, cycle flush -> push hint -> link call -> unwinding check -> return-PC check. */
int m5n_call(NdsLinkSlot *s, uint32_t ret, uint32_t thumb, uint32_t lc);
int m5n_callf(NdsLinkSlot *s, uint32_t ret, uint32_t lc, uint32_t cpsr, uint32_t n, uint32_t z, uint32_t c, uint32_t v) {
    g_cpu.cpsr=(cpsr&0x0FFFFFFFu)|(n<<31)|(z<<30)|(c<<29)|(v<<28);
    return m5n_call(s,ret,(cpsr&CPSR_T_BIT)?1u:0u,lc);
}
int m5n_call(NdsLinkSlot *s, uint32_t ret, uint32_t thumb, uint32_t lc) {
    g_runtime_cycles+=lc;
    m5n_push_return_t(ret, thumb);
    runtime_link_call(s);
    if(g_nds_unwinding) return 1;
    if(g_cpu.R[15]!=ret) { runtime_call_cancel_return(ret); return 1; }
    return 0;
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
    if (crn == 1u && crm == 0u && op2 == 0u) { cp15_control = v; m5_sync_fast_windows(); return; }
    if (crn == 2u && crm == 0u) { cp15_cache_cfg[op2 & 7u] = v; return; }
    if (crn == 3u) { cp15_cache_cfg[4u + (op2 & 3u)] = v; return; }
    if (crn == 5u) { cp15_access_perm[op2 & 7u] = v; return; }
    if (crn == 6u) { cp15_mpu_region[crm & 7u] = v; return; }
    if (crn == 7u) {
        /* Wait for interrupt; other c7 operations are cache/TLB maintenance
           with no visible state here. */
        if ((crm == 0u && op2 == 4u) || (crm == 8u && op2 == 2u)) cpu_halt();
        return;
    }
    if (crn == 9u && crm == 1u && op2 == 1u) { cp15_itcm_region=v; return; }
    if (crn == 9u && crm == 1u && op2 == 0u &&
        (v==0x0300000Au || v==0x027E000Au)) { cp15_dtcm_region=v; m5_sync_fast_windows(); return; }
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
    g_nds_fast_limit=0; /* may unmask a pending IRQ (m5_update_fast_limit) */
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
    M5_DISPATCH_REASON(5); if(dispatch_startup_bank(pc)) return;
    if(m5_interp_fallback) { m5_interp_note(pc); return; }
    fault("UNSUPPORTED_DISPATCH",pc);
}
/* BIOS CpuSet/CpuFastSet/GetCRC16 sources. Fast builds (lean banks) read
   them through the runtime's fast windows (DTCM, main RAM) like the generated
   code does; exact builds keep the checked bus (which also polls the card). */
static inline uint32_t bios_read32(uint32_t a) {
#if M5_LEAN_BANKS_BUILT
    return bus_read_u32(a);
#else
    return bus_read_u32_slow(a);
#endif
}
static inline uint16_t bios_read16(uint32_t a) {
#if M5_LEAN_BANKS_BUILT
    return bus_read_u16(a);
#else
    return bus_read_u16_slow(a);
#endif
}
static void runtime_cpu_set(unsigned fast) {
    uint32_t source=g_cpu.R[0], dest=g_cpu.R[1], control=g_cpu.R[2];
    uint32_t count=control & 0x001FFFFFu;
    unsigned fill=(control & (1u<<24)) != 0;
    unsigned wide=fast || (control & (1u<<26)) != 0;
    if(!count) return;
    if(wide) {
        source &= ~3u; dest &= ~3u;
        uint32_t value=bios_read32(source);
        if(faults) return;
        for(uint32_t i=0;i<count;i++) {
            if(!fill) {
                value=bios_read32(source);
                if(faults) return;
                source+=4u;
            }
            bus_write_u32_slow(dest,value);
            if(faults) return;
            dest+=4u;
        }
    } else {
        source &= ~1u; dest &= ~1u;
        uint16_t value=bios_read16(source);
        if(faults) return;
        for(uint32_t i=0;i<count;i++) {
            if(!fill) {
                value=bios_read16(source);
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
        0xA001,0x6C00,0x7800,0xB401,0x5000,0x9C01,0x8801,0x4400
    };  /* BIOS GetCRC16 table; entries 12/15 are 5000/4400 (not 5001/4401),
           so firmware user-settings CRCs validate (DeSmuME bios.cpp agrees). */
    uint32_t crc=g_cpu.R[0]&0xFFFFu, source=g_cpu.R[1];
    uint32_t halfwords=(g_cpu.R[2]&0xFFFFFFFFu)>>1;
    for(uint32_t i=0;i<halfwords;i++) {
        uint32_t value=bios_read16(source);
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

/* libm-free helpers for one-time BIOS table construction. */
static double m5_exp(double x) { double term=1.0,sum=1.0; for(int n=1;n<40;n++) { term*=x/n; sum+=term; } return sum; }
static double m5_sin(double x) { double term=x,sum=x; for(int n=1;n<20;n++) { term*=-x*x/((2*n)*(2*n+1)); sum+=term; } return sum; }
static long m5_round(double v) { return (long)(v+0.5); }
static void cpu_halt(void) {
    if(IE[CurCPU]&IF[CurCPU]) return; /* a pending request means no halt */
    cpu_halted[CurCPU]=1; ++halt_count[CurCPU];
    g_nds_unwinding=1; g_nds_fast_limit=0;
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
    if(imm==6u) { cpu_halt(); ++g_runtime_cycles; g_nds_unwinding=1; return; } /* Halt */
    if(imm==9u) { /* Div */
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
#ifdef PROBE_HOST_TEST
        uint32_t crc_init=g_cpu.R[0], crc_src=g_cpu.R[1], crc_len=g_cpu.R[2];
#endif
        g_cpu.R[0]=runtime_crc16();
#ifdef PROBE_HOST_TEST
        if(getenv("M5_FW_TRACE")) {
            fprintf(stderr,"CRC16 cpu=%u init=%04X src=%08X len=%X result=%04X data=",CurCPU,crc_init,crc_src,crc_len,g_cpu.R[0]);
            for(uint32_t i=0;i<crc_len && i<0x80u;i++) fprintf(stderr,"%02X",bus_read_u8_slow(crc_src+i));
            fprintf(stderr,"\n");
        }
#endif
        if(!faults) {
            g_runtime_cycles += words ? words : 1u;
            g_nds_unwinding=1;
        }
        return;
    }
    if(CurCPU==NDS_ARM7 && imm>=0x1Au && imm<=0x1Cu) {
        /* ARM7 sound-table services. Values are computed from their
           definitions rather than copied: round(sine(i*2pi/256)*7FFFh) (64
           entries), pitch (2^(i/768)-1)*10000h (768 entries), and volume
           as a 0.1 dB curve over 724 entries split into the four SOUNDCNT
           shift ranges. tools/check_sound_tables.py verifies sine/pitch
           against freebios and all three against an external reference
           table when available: volume differs only at index 482
           (126 vs 127, <1%); sine and pitch match exactly. */
        static uint16_t sine[64], pitch[768]; static uint8_t volume[724]; static int ready;
        if(!ready) {
            for(unsigned i=0;i<64;i++) sine[i]=(uint16_t)m5_round(m5_sin(i*6.283185307179586/256.0)*32767.0);
            for(unsigned i=0;i<768;i++) pitch[i]=(uint16_t)m5_round((m5_exp(i*0.6931471805599453/768.0)-1.0)*65536.0);
            for(unsigned i=0;i<724;i++) {
                /* 0.1 dB steps from -72.3 dB; the -24/-12/-6 dB range
                   breaks select SOUNDCNT divider 16/4/2/1 for the driver. */
                double scale=i<483?16.0:i<603?4.0:i<663?2.0:1.0;
                long v=m5_round(128.0*m5_exp(((double)i-723.0)/200.0*2.302585092994046)*scale);
                volume[i]=(uint8_t)(i==723?127:v>126?126:v);
            }
            ready=1;
        }
        uint32_t i=g_cpu.R[0];
        g_cpu.R[0]=imm==0x1Au?sine[i<64?i:63]:imm==0x1Bu?pitch[i<768?i:767]:volume[i<724?i:723];
        g_runtime_cycles+=4u; g_nds_unwinding=1;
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
#ifdef PROBE_HOST_TEST
    if(CurCPU==NDS_ARM9) irq_ring_note(0xBBBBBBBBu);
#endif
    if((g_cpu.cpsr&0x1Fu)!=0x12u || sp!=irq_frame_sp[CurCPU]) {
#ifdef PROBE_HOST_TEST
        fprintf(stderr,"IRQ_FRAME_MISMATCH cpu=%u cpsr=%08X sp=%08X expected_sp=%08X lr=%08X\n",CurCPU,g_cpu.cpsr,sp,irq_frame_sp[CurCPU],g_cpu.R[14]);
        for(unsigned i=irq_ring_pos>64u?irq_ring_pos-64u:0u;i<irq_ring_pos;i++)
            fprintf(stderr,"IRQ_RING pc=%08X sp=%08X mode=%02X insn=%llu why=%u\n",irq_ring_pc[i&63u],irq_ring_sp[i&63u],irq_ring_mode[i&63u],irq_ring_insn[i&63u],irq_ring_reason[i&63u]);
#endif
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
#ifdef PROBE_HOST_TEST
    { static unsigned long long irqbits[2][32]; static int on=-1; if(on<0){on=getenv("M5_IRQ_CENSUS")!=NULL;}
      if(on){ uint32_t p=IE[CurCPU]&IF[CurCPU]; for(unsigned b=0;b<32;b++) if(p&(1u<<b)) ++irqbits[CurCPU][b];
        if(++irqbits[CurCPU][31]%100u==0u) for(unsigned c=0;c<2;c++) for(unsigned b=0;b<31;b++) if(irqbits[c][b]) fprintf(stderr,"IRQ_CENSUS frame=%llu cpu=%u bit=%u n=%llu\n",(unsigned long long)display_frames,c,b,irqbits[c][b]); } }
#endif
    ++irq_accepts[CurCPU]; irq_recompute(CurCPU);
    ++irq_trace_entry; irq_trace_vector=g_cpu.R[15];
    if(!g_cpu.R[13]) { fault("IRQ_STACK_UNINITIALIZED",0); return; }
    uint32_t sp=g_cpu.R[13]-24u;
    for(unsigned i=0;i<4;i++) bus_write_u32_slow(sp+i*4u,g_cpu.R[i]);
    bus_write_u32_slow(sp+16u,g_cpu.R[12]);
    bus_write_u32_slow(sp+20u,g_cpu.R[14]);
    if(faults) return;
    g_cpu.R[13]=sp; irq_frame_sp[CurCPU]=sp; irq_wrapper_active[CurCPU]=1;
#ifdef PROBE_HOST_TEST
    if(CurCPU==NDS_ARM9) irq_ring_note(0xEEEE0000u|(return_address&0xFFFFu));
#endif
    g_cpu.R[14]=IRQ_BIOS_RETURN;
    g_nds_unwinding=0;
    /* freebios bios_common.S interrupt_handler loads the guest-installed
       pointer from DTCM[0x3ffc] or mirrored ARM7 WRAM[0xfffc]. Use this
       runtime's active DTCM mapping and canonical ARM7 WRAM address. */
    uint32_t handler=bus_read_u32_slow(CurCPU==NDS_ARM7?0x0380FFFCu:(cp15_dtcm_region&0xFFFFF000u)+0x3FFCu);
    if(faults) return;
    g_cpu.R[15]=handler&~3u; irq_trace_handler_pc=g_cpu.R[15];
    if(!handler || (handler&3u)) { fault("INVALID_IRQ_HANDLER",handler); return; }
    M5_DISPATCH_REASON(6); if(!dispatch_startup_bank(handler)) { if(m5_interp_fallback) { m5_interp_note(handler); return; } fault("UNSUPPORTED_IRQ_HANDLER",handler); return; }
    ++irq_trace_handler;
}
/* Step 4 (native banks, fast mode): a call to a small leaf in the static
   ARM9 code (startup banks: the same code the direct link already runs
   without a byte check) runs the leaf's body pasted in at the call site.
   Admit it when the slot's target resolves to the bank the body came from. */
int runtime_inline_leaf_admit(const NdsLinkSlot *cs, void (*expected)(void)) {
#if defined(M5_PERF) && defined(M5_ENABLE_DIRECT_LINK) && !defined(M5_DISABLE_DIRECT_LINK)
    NdsLinkSlot *s=(NdsLinkSlot*)cs;
    uint32_t thumb=s->target_pc&1u, target=s->target_pc&~1u, key=target|thumb;
    const M5StartupBank *bank=(const M5StartupBank *)s->guard;
    if(s->key!=key || !bank || bank->cpu!=CurCPU) {
        bank=(!thumb && (target&3u))?NULL:m5_lookup_startup_bank(target,thumb);
        if(!bank) bank=&m5_link_miss[CurCPU&1u];
        s->guard=bank; s->fn=bank->run; s->key=key;
    }
    return bank->run==expected && bank->run!=NULL;
#else
    (void)cs; (void)expected; return 0;
#endif
}
void runtime_live_transfer_slow(uint32_t a,uint32_t b,uint32_t c) {(void)a;(void)b;(void)c;}
void runtime_trace_event_slow(uint32_t a,uint32_t b,uint32_t c,uint32_t d,uint32_t e) {(void)a;(void)b;(void)c;(void)d;(void)e;}
void runtime_note_code_write(void) {}
void runtime_note_live_write(uint32_t a,uint32_t b,uint32_t c,uint32_t d) {(void)a;(void)b;(void)c;(void)d;}

#if M5_LEAN_BANKS_BUILT
/* Out-of-line memory helpers called by the lean bank copies (item 2). */
#define M5_LEAN_DEFINE_HELPERS
#include "lean_prelude.h"
#ifdef M5N_OOL
/* -DM5N_OOL, ARM7 banks: same as native_prelude.h's M5N_R/M5N_W with no
   DTCM (main RAM inline, else the lean helpers), out of line. */
/* ARM7 work RAM image (037F8000-0380FFFF): read_word / bus_write_*_slow
   reach the same bytes there after the device and literal checks, none of
   which claims these addresses (the ARM7 literal words are in main RAM).
   V57 census: ~4,000 slow ARM7 reads per DS frame went through that chain. */
#define M5O7_WRAM(a) ((a) - ARM7_WRAM_IMAGE_BASE < ARM7_WRAM_IMAGE_SIZE)
#define M5O7_R(T, name, slow) __attribute__((noinline)) uint32_t name(uint32_t a) { \
    if (a & (sizeof(T) - 1u)) return slow(a); \
    if ((a >> 24) == 2u) return *(T *)((uint8_t *)m5_ram + (a << 10 >> 10)); \
    if (M5O7_WRAM(a)) return *(T *)(arm7_wram + (a - ARM7_WRAM_IMAGE_BASE)); \
    return slow(a); }
#define M5O7_W(T, name, slow) __attribute__((noinline)) void name(uint32_t a, uint32_t v) { \
    if (a & (sizeof(T) - 1u)) { slow(a, (T)v); return; } \
    if ((a >> 24) == 2u) { uint32_t o = a << 10 >> 10, g; *(T *)((uint8_t *)m5_ram + o) = (T)v; \
        g = m5_ram_page_gen[o >> 12] + 1u; m5_ram_page_gen[o >> 12] = g + (g == 0u); return; } \
    if (M5O7_WRAM(a)) { *(T *)(arm7_wram + (a - ARM7_WRAM_IMAGE_BASE)) = (T)v; ++writes[1]; return; } \
    slow(a, (T)v); }
M5O7_R(uint32_t, m5o7_r32, m5l_r32)
M5O7_R(uint16_t, m5o7_r16, m5l_r16)
M5O7_R(uint8_t, m5o7_r8, m5l_r8)
M5O7_W(uint32_t, m5o7_w32, m5l_w32)
M5O7_W(uint16_t, m5o7_w16, m5l_w16)
M5O7_W(uint8_t, m5o7_w8, m5l_w8)
#endif
#endif
/* ---- Interpreter fallback (see interp_glue.cpp) ---- */
#ifdef PROBE_HOST_TEST
uint32_t m5i_ring[64][3]; unsigned m5i_ring_pos;
#endif
#ifdef PROBE_HOST_TEST
#define M5_INTERP_LOG 8192u /* host discovery runs list every entry */
#else
#define M5_INTERP_LOG 1024u
#endif
static uint32_t m5_interp_seen[2u*M5_INTERP_LOG]; static unsigned m5_interp_nseen;
#ifdef M5_INTERP
int m5i_run(void);
#else
static int m5i_run(void) { fault("INTERP_NOT_BUILT",g_cpu.R[15]); return 3; }
#endif
/* A generated body reached code it has no body for: leave every C frame
   (the yield path) and let run_cpu interpret from the target. */
static void m5_interp_note(uint32_t pc) {
    g_cpu.R[15]=pc&~1u;
    g_nds_unwinding=1;
}
static int m5_has_bank(uint32_t pc) {
    m5_dispatch_probe=1;
    int r=dispatch_startup_bank(pc);
    m5_dispatch_probe=0;
    return r;
}
static void m5_interp_exec(void) {
    uint32_t pc=(g_cpu.R[15]&~1u)|((g_cpu.cpsr&CPSR_T_BIT)?1u:0u);
    ++m5_interp_entries[CurCPU];
    /* Open-addressed set (2x the log size, key 0 = empty; PC 0 never enters). */
    uint32_t key=pc|((uint32_t)CurCPU<<31);
    unsigned h=((key*2654435761u)>>16)&(2u*M5_INTERP_LOG-1u);
    while(m5_interp_seen[h] && m5_interp_seen[h]!=key) h=(h+1u)&(2u*M5_INTERP_LOG-1u);
    if(!m5_interp_seen[h] && m5_interp_nseen<M5_INTERP_LOG) {
        m5_interp_seen[h]=key; ++m5_interp_nseen;
        report("INTERP_ENTRY cpu=%u pc=%08X lr=%08X frame=%u\n",CurCPU,pc,g_cpu.R[14],display_frames);
    }
#ifdef PROBE_HOST_TEST
    unsigned long long hist_i0=m5_interp_insns[CurCPU];
#endif
#if defined(M5_PERF) && M5_LEAN_BANKS_BUILT
    m5_in_interp=1; m5i_run(); m5_in_interp=0;
#else
    m5i_run();
#endif
#ifdef PROBE_HOST_TEST
    /* M5_INTERP_HIST=file: per entry PC, entries and interpreted instructions. */
    { static const char *hf; static int init; static uint32_t hpc[16384]; static unsigned long long hin[16384]; static unsigned hen[16384];
      if(!init) { init=1; hf=getenv("M5_INTERP_HIST"); }
      if(hf) { unsigned h=(pc*2654435761u)>>18; while(hpc[h] && hpc[h]!=(pc|((uint32_t)CurCPU<<31))) h=(h+1)&16383u;
        hpc[h]=pc|((uint32_t)CurCPU<<31); ++hen[h]; hin[h]+=m5_interp_insns[CurCPU]-hist_i0;
        static unsigned long long calls; if((++calls&1023u)==0 || 1) {
          static unsigned long long last_dump; if(m5_interp_entries[0]+m5_interp_entries[1]-last_dump>=500u) { last_dump=m5_interp_entries[0]+m5_interp_entries[1];
            FILE *f=fopen(hf,"w"); if(f) { for(unsigned k=0;k<16384u;k++) if(hpc[k]) fprintf(f,"%08X %u %llu\n",hpc[k],hen[k],hin[k]); fclose(f); } } } } }
#endif
}
uint32_t m5i_r32(uint32_t a) { return bus_read_u32(a); }
uint16_t m5i_r16(uint32_t a) { return bus_read_u16(a); }
uint8_t  m5i_r8(uint32_t a) { return bus_read_u8(a); }
void m5i_w32(uint32_t a,uint32_t v) { bus_write_u32(a,v); }
void m5i_w16(uint32_t a,uint16_t v) { bus_write_u16(a,v); }
void m5i_w8(uint32_t a,uint8_t v) { bus_write_u8(a,v); }
void m5i_cpw(uint32_t cp,uint32_t op1,uint32_t crn,uint32_t crm,uint32_t op2,uint32_t v) { runtime_coproc_write(cp,op1,crn,crm,op2,v); }
uint32_t m5i_cpr(uint32_t cp,uint32_t op1,uint32_t crn,uint32_t crm,uint32_t op2) { return runtime_coproc_read(cp,op1,crn,crm,op2); }
void m5i_get(uint32_t *st) {
    for(unsigned i=0;i<16;i++) st[i]=g_cpu.R[i];
    st[16]=g_cpu.cpsr;
    for(unsigned i=0;i<6;i++) { st[17+i]=g_cpu.banked_sp[i]; st[23+i]=g_cpu.banked_lr[i]; st[29+i]=g_cpu.banked_spsr[i]; }
    for(unsigned i=0;i<5;i++) { st[35+i]=g_cpu.r8_12_user[i]; st[40+i]=g_cpu.r8_12_fiq[i]; }
}
void m5i_put(const uint32_t *st) {
    for(unsigned i=0;i<16;i++) g_cpu.R[i]=st[i];
    g_cpu.cpsr=st[16]; g_nds_fast_limit=0;
    for(unsigned i=0;i<6;i++) { g_cpu.banked_sp[i]=st[17+i]; g_cpu.banked_lr[i]=st[23+i]; g_cpu.banked_spsr[i]=st[29+i]; }
    for(unsigned i=0;i<5;i++) { g_cpu.r8_12_user[i]=st[35+i]; g_cpu.r8_12_fiq[i]=st[40+i]; }
}
void m5i_put_core(const uint32_t *r,uint32_t cpsr) {
    for(unsigned i=0;i<16;i++) g_cpu.R[i]=r[i];
    g_cpu.cpsr=cpsr; g_nds_fast_limit=0;
}
uint32_t m5i_pc(void) { return g_cpu.R[15]; }
int m5i_after(uint32_t pc,unsigned thumb,unsigned kind,unsigned is_call,unsigned swi_imm,uint32_t raw) {
#ifdef PROBE_HOST_TEST
    { extern uint32_t m5i_ring[64][3]; extern unsigned m5i_ring_pos; uint32_t *e=m5i_ring[m5i_ring_pos++&63u]; e[0]=pc|(thumb<<31); e[1]=g_cpu.R[15]; e[2]=kind|(is_call<<4)|((uint32_t)g_runtime_cycles<<8); }
#endif
    ++g_insn_count[CurCPU]; ++m5_interp_insns[CurCPU];
    g_runtime_cycles+=kind==1u?3u:1u;
    if(kind==3u) { report("INTERP_UNSUPPORTED cpu=%u pc=%08X raw=%08X thumb=%u\n",CurCPU,pc,raw,thumb); fault("INTERP_UNSUPPORTED",pc); return 1; }
    if(kind==2u) { g_cpu.R[15]=pc+(thumb?2u:4u); runtime_swi(swi_imm); return 1; }
    if(kind==1u) {
        uint32_t target=g_cpu.R[15]&~1u;
        if(is_call) {
            /* Push in the caller's state, as the generated BL/BLX does. */
            uint32_t cpsr=g_cpu.cpsr;
            g_cpu.cpsr=(cpsr&~CPSR_T_BIT)|(thumb?CPSR_T_BIT:0u);
            runtime_call_push_return(pc+(thumb?2u:4u));
            g_cpu.cpsr=cpsr;
        } else runtime_call_should_return(target);
        g_cpu.R[15]=target;
        if(irq_wrapper_active[CurCPU] && target==IRQ_BIOS_RETURN) return 1;
        if(m5_has_bank(target)) return 1;
    }
    if(faults || g_nds_unwinding) return 1;
    if(g_runtime_cycles>=g_nds_fast_limit && should_yield_common(1)) return 1;
    return 0;
}

static void run_cpu(unsigned cpu) {
    unsigned long long *stamp=cpu?&ARM7Timestamp:&ARM9Timestamp;
    unsigned long long target=cpu?ARM7Target:ARM9Target;
    unsigned long long old=*stamp;
    /* Only entries below the depth are ever read (pushes write at the
       depth), so copying those is the same as copying the whole array. */
    if(CurCPU!=cpu) { /* same CPU again: nothing to switch */
        return_depth_cpu[CurCPU]=return_depth;
        CurCPU=cpu; g_nds_active=(NdsCpu)cpu;
        return_depth=return_depth_cpu[cpu];
        return_stack=return_stack_cpu[cpu];
    }
    g_nds_active=(NdsCpu)cpu;
    if(done[cpu]) { if(*stamp<target) *stamp=target; return; }
    if(*stamp>=target) return;
    /* Still halted with nothing to do (no IRQ, BIOS delay, card or DMA
       work): the path below would only count the slice, so skip loading
       this CPU's state (the ARM7 sleeps through most slices). */
    if(cpu_halted[cpu] && !(IE[cpu]&IF[cpu]) && !bios_delay[cpu] && !(card.cpu==cpu && card.deadline!=UINT64_MAX) &&
       !dma_channels[cpu][0].active && !dma_channels[cpu][1].active && !dma_channels[cpu][2].active && !dma_channels[cpu][3].active) {
        g_runtime_cycles=*stamp; g_nds_unwinding=0; g_nds_fast_limit=0;
        ++halt_slices[cpu]; *stamp=target; g_runtime_cycles=*stamp; return;
    }
    if(g_cpu_live!=(int)cpu) { m5_cpu_copy(&g_cpu,&cpus[cpu]); g_cpu_live=(int)cpu; }
    g_runtime_cycles=*stamp;
    g_nds_unwinding=0; g_nds_fast_limit=0;
    if(card.cpu==cpu && card.deadline!=UINT64_MAX) card_update();
    { PROF_BEGIN(); int dr=dma_run(cpu,target); PROF_END(PROF_DMA);
      if(dr) { *stamp=g_runtime_cycles; return; } }
    if(bios_delay[cpu]) {
        unsigned long long step=target-*stamp;
        if(step>bios_delay[cpu]) step=bios_delay[cpu];
        bios_delay[cpu]-=step;
        *stamp+=step; g_runtime_cycles=*stamp;
        return;
    }
    if(cpu_halted[cpu]) {
        if(!(IE[cpu]&IF[cpu])) { ++halt_slices[cpu]; *stamp=target; g_runtime_cycles=*stamp; return; }
        cpu_halted[cpu]=0;
    }
    PROF_BEGIN();
    /* Return hints describe the current native C stack, not suspended guest calls. */
    ++slices[cpu]; ++dispatches[cpu];
    m5_update_fast_limit();
    /* Resuming at the IRQ return magic (only interpreted code leaves it
       there): restore the interrupted state, then run on from it. */
    if(irq_wrapper_active[cpu] && g_cpu.R[15]==IRQ_BIOS_RETURN) irq_bios_return();
    if(faults) {}
    else if((M5_DISPATCH_REASON(7),!dispatch_startup_bank(g_cpu.R[15]))) {
        if(m5_interp_fallback && !faults) m5_interp_exec(); else fault("UNSUPPORTED_RESUME",g_cpu.R[15]);
    }
    m5_cpu_copy(&cpus[cpu],&g_cpu); g_cpu_live=(int)cpu; *stamp=g_runtime_cycles;
    PROF_END(cpu?PROF_ARM7:PROF_ARM9);
#ifdef PROBE_HOST_TEST
    if(getenv("M5_FW_TRACE")) {
        static uint32_t last=0xFFFFFFFFu;
        uint32_t now=ram[(0x3FFC80u+0x58u)/4u];
        if(now!=last) { fprintf(stderr,"USERWRITE cpu=%u pc=%08X lr=%08X cal0=%08X v0=%08X frame=%u\n",cpu,g_cpu.R[15],g_cpu.R[14],now,ram[0x3FFC80u/4u],display_frames); last=now; }
    }
#endif
    /* return_stack stays the running CPU's: the switch above saves it into
       return_stack_cpu[] when the other CPU runs (and state_save syncs it). */
    if(g_nds_unwinding && !faults) ++yields[cpu];
#ifdef PROBE_HOST_TEST
    if(!faults && *stamp<=old) { extern uint32_t m5i_ring[64][3]; extern unsigned m5i_ring_pos;
        fprintf(stderr,"NO_PROGRESS stamp=%llu old=%llu target=%llu unw=%u\n",*stamp,old,target,g_nds_unwinding);
        for(unsigned i=m5i_ring_pos>16u?m5i_ring_pos-16u:0u;i<m5i_ring_pos;i++) fprintf(stderr,"IRING pc=%08X next=%08X kind=%X cyc=%u\n",m5i_ring[i&63u][0],m5i_ring[i&63u][1],m5i_ring[i&63u][2]&0xFFu,m5i_ring[i&63u][2]>>8); }
#endif
    if(!faults && *stamp<=old) fault("NO_PROGRESS",g_cpu.R[15]);
    /* A completed fixture is idle for the rest of its time slice. */
    if(done[cpu] && *stamp<target) *stamp=target;
}

/* One bounded scheduler window; this is CPU integration, not game boot. */
static void run_window_body(int skip_arm7);
static void run_window(int skip_arm7) {
    PROF_BEGIN(); run_window_body(skip_arm7); PROF_END(PROF_WINDOW);
}
#ifdef PROBE_HOST_TEST
/* M5 scheduler census (host): windows, their length, long-slice use, run_cpu calls. */
static unsigned long long sched_windows, sched_cycles, sched_long, sched_runs9, sched_runs7;
#endif
static void run_window_body(int skip_arm7) {
    unsigned guard=0;
    while(SysTimestamp<FrameTarget && !faults && !rom_capture_done && ++guard<65536) {
        unsigned long long target=SysTimestamp+m5_slice_sys;
        if(m5_long_slice && m5_fast && card.deadline==UINT64_MAX && !card.irq && !(card.control&0x80800000u) &&
           !dma_channels[0][0].active && !dma_channels[0][1].active && !dma_channels[0][2].active && !dma_channels[0][3].active &&
           !dma_channels[1][0].active && !dma_channels[1][1].active && !dma_channels[1][2].active && !dma_channels[1][3].active)
            target=SysTimestamp+m5_long_slice;
        if(!event_count && target>3) target=3;
        if(target>FrameTarget) target=FrameTarget;
#ifdef PROBE_HOST_TEST
        ++sched_windows; sched_cycles+=target-SysTimestamp; if(target-SysTimestamp>m5_slice_sys) ++sched_long;
#endif
        ARM9Target=target<<ARM9ClockShift;
        /* A generated block may yield for a BIOS/timer wait before it has
           consumed its scheduler slice.  Keep running that CPU until its
           target is reached; otherwise ARM7Target is derived from a stale
           ARM9 timestamp and the shared clock falsely reports progress=0. */
        do { run_cpu(0);
#ifdef PROBE_HOST_TEST
            ++sched_runs9;
#endif
        }
        while(!faults && ARM9Timestamp<ARM9Target);
        if(faults) break;
        target=ARM9Timestamp>>ARM9ClockShift;
        ARM7Target=target;
        if(force_irq_fixture && !skip_arm7 && !startup_irq_fired && g_insn_count[1] >= 500 &&
           cpus[1].R[15] == 0x02380020u) {
            startup_irq_fired = 1;
            IE[1] |= 0x20u; IF[1] |= 0x20u; IME[1] = 1u;
            cpus[1].cpsr &= ~CPSR_I_BIT; g_cpu_live=-1;
            irq_recompute(1);
            ARM7Target = ARM7Timestamp + 1024u;
        }
        if(skip_arm7) ARM7Timestamp=target;
        else {
            /* A generated function can return before its cycle slice ends.
               Resume the saved guest PC until ARM7 actually catches up. */
            do { run_cpu(1);
#ifdef PROBE_HOST_TEST
                ++sched_runs7;
#endif
            } while(!faults && ARM7Timestamp<ARM7Target);
        }
        if(faults) break;
        if(target<=SysTimestamp || ARM7Timestamp<target) {fault("CLOCK_PROGRESS",0);break;}
        SysTimestamp=target;
        /* Timer state only changes at an overflow; the registers bring
           themselves up to date on every read and write (timer_read/write),
           so ticking before the next overflow is unnecessary. */
        { PROF_BEGIN();
          if(ARM9Timestamp>=timer_deadline[0]) timer_tick(0,ARM9Timestamp);
          if(ARM7Timestamp>=timer_deadline[1]) timer_tick(1,ARM7Timestamp);
          PROF_END(PROF_TIMERS); }
        { PROF_BEGIN(); display_tick(SysTimestamp); PROF_END(PROF_DISPLAY); }
        /* Fast mode: mix 16 samples at a time (snd_mix_steps); every sound
           register access still syncs to the exact time first. */
        if(me_snd_on) { PROF_BEGIN(); me_snd_tick(SysTimestamp); PROF_END(PROF_SOUND); }
        else if(!m5_fast || SysTimestamp>=snd_time+16u*1024u) { PROF_BEGIN(); sound_sync(SysTimestamp); PROF_END(PROF_SOUND); }
        if(!event_count && SysTimestamp>=3) {
            if((ARM9Timestamp>>1)<3 || ARM7Timestamp<3) {fault("EARLY_EVENT",0);break;}
            ++event_count; event_delivered=SysTimestamp;
        }
    }
    if(guard>=65536) fault("SCHEDULER_LIMIT",0);
}

/* Resume the preserved guest state for one frame, keeping per-frame runaway
   and missing-code guards. No register/PC/IRQ or ROM-state patching. */
static int execution_next_frame(void) {
    if(faults) return 0;
    rom_capture_target_frame=display_frames+present_interval;
    rom_capture_done=0;
    unsigned long long count=g_insn_count[0]>g_insn_count[1]?g_insn_count[0]:g_insn_count[1];
    instruction_limit=count+4000000ull*M5_FRAMESKIP;
    return 1;
}
static void execution_slice(void) {
    if(faults || rom_capture_done) return;
    FrameTarget=SysTimestamp+32768u;
    run_window(0);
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
    key_reset();
    timer_reset();
    sound_reset();
    ARM9Timestamp=ARM9Target=ARM7Timestamp=ARM7Target=SysTimestamp=0;
    memset(bios_delay,0,sizeof(bios_delay));
    memset(cpu_halted,0,sizeof(cpu_halted)); memset(halt_count,0,sizeof(halt_count)); memset(halt_slices,0,sizeof(halt_slices));
    memset(itcm,0,sizeof(itcm)); cp15_itcm_region=0x20u;
    cp15_dtcm_region=0x027E000Au; /* existing diagnostic stack fixture */
    memset(irq_wrapper_active,0,sizeof(irq_wrapper_active));
    event_count=0; event_delivered=0; startup_irq_fired=0; faults=0; fault_reason="NONE"; fault_pc=0;
    force_irq_fixture=0; FrameTarget=1024; instruction_limit=4096;
    graphics_display_writes=graphics_palette_writes=graphics_vram_writes=graphics_oam_writes=0;
    graphics_vram_attempts=graphics_vram_control_writes=0;
    memset(vram_control,0,sizeof(vram_control)); vram_map_changed();
    video_power=0x820Fu; /* pinned direct-boot POWCNT1 state */
    dma_reset();
    math_divcnt=math_sqrtcnt=0;
    math_div_dirty=math_sqrt_dirty=0;
    memset(math_div_numer,0,sizeof(math_div_numer));
    memset(math_div_denom,0,sizeof(math_div_denom));
    memset(math_div_quot,0,sizeof(math_div_quot));
    memset(math_div_rem,0,sizeof(math_div_rem));
    memset(math_sqrt_val,0,sizeof(math_sqrt_val)); math_sqrt_res=0;
    gx3d_reset();
    display_reset();
    rom_image_ready=rom_image_engine=0;
    rom_capture_first_frame=rom_capture_done=0;
    rom_capture_target_frame=0;
    first_display_addr=first_vram_addr=first_vram_value=0;
    return_depth=0; memset(return_depth_cpu,0,sizeof(return_depth_cpu)); memset(return_stack_cpu,0,sizeof(return_stack_cpu)); return_stack=return_stack_cpu[CurCPU&1u]; cp15_control=0x00012078u;
    memset(ram_page_gen,0,sizeof(ram_page_gen)); itcm_gen=itcm_gen+1u?itcm_gen+1u:1u; code_full_checks=0;
#ifdef M5_PERF
    memset(overlay_check_state,0,sizeof(overlay_check_state));
#endif
    m5_sync_fast_windows();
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
#ifdef M5_PERF
    g_insn_hook_armed=0; /* no per-instruction trace ring in performance mode */
#else
    g_insn_hook_armed=1;
#endif
    for(i=0;i<2;++i) {
        cpus[i].cpsr=0xD3; /* ARM state; full direct-boot mode setup is pending. */
        cpus[i].R[15]=i?ENTRY7:ENTRY9;
        /* Explicit diagnostic stack fixture, before ROM stack setup. */
        cpus[i].banked_sp[ARM_BANK_IRQ]=i?0x0380FF80u:0x027E3F00u;
    }
    CurCPU=NDS_ARM9; g_nds_active=NDS_ARM9; g_cpu=cpus[0]; g_cpu_live=-1;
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
            g_cpu.R[15]==RETURN9 && (M5_LEAN_BANKS_BUILT || g_insn_count[0]>4) && /* lean banks keep no count */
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
static int load_startup_images(int quick) {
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
    if(quick) {
        /* Resume path: the 64 MiB pass costs tens of seconds of memory-stick
           reads.  Check the size and the first 64 KiB (header, secure area,
           ARM9 start); the package's SHA256SUMS covers the full image. */
        for(unsigned page=0;page<16;page++) {
            size_t n=fread(block,1,sizeof(block),cartridge_file);
            for(size_t i=0;i<n;i++) checksum=(checksum^block[i])*16777619u;
            bytes+=(uint32_t)n;
        }
        int sized=!fseek(cartridge_file,0,SEEK_END) && ftell(cartridge_file)==0x04000000L;
        if(!sized || bytes!=0x10000u || checksum!=0xA66DF194u) {
            fault("CARTRIDGE_INVALID",bytes); return 0;
        }
        report("CARTRIDGE_CHECK QUICK size=64MiB head64k=%08X\n",checksum);
        bytes=0x04000000u; checksum=0x7AF9FDF3u;
    } else
    for(unsigned page=0;page<16384;page++) {
        size_t n=fread(block,1,sizeof(block),cartridge_file);
        for(size_t i=0;i<n;i++) checksum=(checksum^block[i])*16777619u;
        bytes+=(uint32_t)n;
        if(n!=sizeof(block)) break;
    }
    if(bytes!=0x04000000u || checksum!=0x7AF9FDF3u || (!quick && fgetc(cartridge_file)!=EOF)) {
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
    {
        uint8_t user[0x74];
        firmware_user_settings(user);
        for(unsigned i=0;i<sizeof(user);i++) bus_write_u8_slow(0x027FFC80u+i,user[i]);
    }
    /* The ROM load addresses and cartridge boot mirrors are populated.
       The generated autoload
       helper copies the two sections and clears their BSS. The WRAM alias
       code-generation base is not a loader destination for the whole image. */
    return 1;
}

#include "savestate.h"
#ifdef PROBE_HOST_TEST
#include "boundary_evidence.h"
#endif

#ifdef PROBE_HOST_TEST
/* Host-only sampling profiler (M5_PROFILE=1): SIGPROF records the native
   program counter; tools/m5_profile.py maps the samples to symbols. */
#include <signal.h>
#include <ucontext.h>
#include <stdint.h>
#define PROF_SLOTS 65536u
#include <execinfo.h>
#include <unistd.h>
/* Host-only: on a crash print the native backtrace (map with addr2line -f). */
static void crash_signal(int sig,siginfo_t *info,void *context) {
    void *frames[64]; int n=backtrace(frames,64);
    uintptr_t pc=(uintptr_t)((ucontext_t*)context)->uc_mcontext.gregs[16];
    fprintf(stderr,"CRASH signal=%d addr=%p rip=%p guest9=%08X\n",sig,info->si_addr,(void*)pc,cpus[0].R[15]);
    backtrace_symbols_fd(frames,n,2);
    _exit(139);
}
int main(int argc,char **argv);
static uintptr_t prof_pc[PROF_SLOTS]; static unsigned prof_count[PROF_SLOTS], prof_lost;
static void prof_signal(int sig,siginfo_t *info,void *context) {
    (void)sig; (void)info;
    uintptr_t pc=(uintptr_t)((ucontext_t*)context)->uc_mcontext.gregs[16] /* REG_RIP on x86-64 */;
    unsigned h=(unsigned)((pc>>2)*2654435761u)&(PROF_SLOTS-1u);
    for(unsigned i=0;i<64;i++,h=(h+1u)&(PROF_SLOTS-1u)) {
        if(prof_pc[h]==pc) { ++prof_count[h]; return; }
        if(!prof_pc[h]) { prof_pc[h]=pc; prof_count[h]=1; return; }
    }
    ++prof_lost;
}
static void prof_start(void) {
    if(!getenv("M5_PROFILE")) return;
    struct sigaction sa; memset(&sa,0,sizeof(sa));
    sa.sa_sigaction=prof_signal; sa.sa_flags=SA_SIGINFO|SA_RESTART;
    sigaction(SIGPROF,&sa,NULL);
    unsigned us=getenv("M5_PROFILE_US")?(unsigned)atoi(getenv("M5_PROFILE_US")):1000u; struct itimerval t={{0,us},{0,us}};
    setitimer(ITIMER_PROF,&t,NULL);
}
static void prof_dump(void) {
    if(!getenv("M5_PROFILE")) return;
    struct itimerval off={{0,0},{0,0}}; setitimer(ITIMER_PROF,&off,NULL);
    FILE *f=fopen("build/m5-profile.txt","w"); if(!f) return;
    fprintf(f,"BASE main %lx\nLOST %u\n",(unsigned long)(uintptr_t)&main,prof_lost);
    for(unsigned i=0;i<PROF_SLOTS;i++) if(prof_pc[i]) fprintf(f,"%lx %u\n",(unsigned long)prof_pc[i],prof_count[i]);
    fclose(f);
}
#endif
int main(int argc,char **argv) {
    unsigned startup_windows=272;
    unsigned long long startup_limit=68000000ull;
    unsigned requested_capture_frame=0;
#ifdef PROBE_HOST_TEST
    setvbuf(stdout,NULL,_IOLBF,0);
    { struct sigaction sa; memset(&sa,0,sizeof(sa)); sa.sa_sigaction=crash_signal; sa.sa_flags=SA_SIGINFO|SA_ONSTACK;
      static char alt[65536]; stack_t ss={0}; ss.ss_sp=alt; ss.ss_size=sizeof(alt); sigaltstack(&ss,NULL);
      sigaction(SIGSEGV,&sa,NULL); sigaction(SIGBUS,&sa,NULL); sigaction(SIGILL,&sa,NULL); }
    prof_start();
    if(argc>1 && !strcmp(argv[1],"--short")) { startup_windows=32; startup_limit=8000000; }
    if(argc>1 && !strcmp(argv[1],"--later")) {
        requested_capture_frame=180; startup_windows=1024; startup_limit=256000000;
    }
    if(argc>1 && !strcmp(argv[1],"--frames")) {
        char *end=NULL;
        unsigned long frame=argc==3?strtoul(argv[2],&end,10):0;
        if(!frame || frame>100000 || !end || *end) {
            fprintf(stderr,"Usage: %s --frames 1..100000\n",argv[0]); return 2;
        }
        requested_capture_frame=(unsigned)frame;
        startup_windows=(unsigned)frame*8u+272u;
        startup_limit=(unsigned long long)frame*1200000ull+68000000ull;
    }
#else
    (void)argc; (void)argv;
#endif
#ifndef PROBE_HOST_TEST
    pspDebugScreenInit();
    pspDebugScreenSetBackColor(0x00000000u);
    pspDebugScreenSetTextColor(0x00FFFFFFu);
    pspDebugScreenClear();
    pspDebugScreenPrintf("MPH v48 %s mode. Opening log...\n",M5_MODE_NAME);
    log_file=fopen("mph_m5.log","w");
    report("LAUNCH_STAGE MAIN_ENTERED LOG=%s\n",log_file?"OPEN":"WRITE_FAILED");
    report("LAUNCH_STAGE CALLBACK_SETUP_BEGIN\n");
    image_setup_callbacks();
    report("LAUNCH_STAGE CALLBACK_SETUP_END\n");
    /* Default is 222 MHz; run the CPU at the PSP's full 333 MHz. */
    { int clock=scePowerSetClockFrequency(333,333,166);
      report("PSP_CLOCK SET=%08X CPU=%d BUS=%d\n",(unsigned)clock,scePowerGetCpuClockFrequency(),scePowerGetBusClockFrequency()); }
    /* MEMSIZE=1 is checked while packaging, but report the live user-mode
       allocator state too.  This is the on-device proof that the CFW gave
       this PSP-3000 process its expanded partition, rather than merely
       trusting the PARAM.SFO request. */
    report("PSP_MEMORY MEMSIZE_REQUEST=1 TOTAL_FREE=%u MAX_FREE=%u\n",
           (unsigned)sceKernelTotalFreeMemSize(),
           (unsigned)sceKernelMaxFreeMemSize());
#endif
    report("MPH M5 v48 %s MODE / GUARDED RUNTIME\n",M5_MODE_NAME);
    report("Partial runtime; stop at first missing dependency.\n");
    unsigned long long benchmark_start_us=benchmark_time_us();
    unsigned fixture_writes, fixture_banks=run_vram_fixture(&fixture_writes);
    rom_capture_target_frame=requested_capture_frame;
    report("VRAM_FIXTURE %s BANKS=%u/9 WRITES=%u\n",
           fixture_banks==9?"PASS":"FAIL",fixture_banks,fixture_writes);
    report("VRAM_FIXTURE_SOURCE=CONTROLLED_ARM9_FILL\n");
    if(fixture_banks!=9) fault("VRAM_FIXTURE_FAILED",fixture_banks);
    /* Resume point: a host-made snapshot of this same runtime (savestate.h). */
    const char *resume_path=NULL;
    int resumed=0;
#ifdef PROBE_HOST_TEST
    resume_path=getenv("M5_LOAD_STATE");
    if(getenv("M5_INTERP_OFF")) m5_interp_fallback=0;
    if(getenv("M5_INTERP_ALL")) m5_interp_all=atoi(getenv("M5_INTERP_ALL"));
    if(getenv("M5_FAST_SLICE")) m5_slice_sys=(unsigned)atoi(getenv("M5_FAST_SLICE"));
    if(getenv("M5_LONG_SLICE")) m5_long_slice=(unsigned)atoi(getenv("M5_LONG_SLICE"));
    if(getenv("M5_MSR_EXACT")) m5_msr_exact=atoi(getenv("M5_MSR_EXACT"));
    if(getenv("M5_HBLANK_STRIDE")) m5_hblank_stride=(unsigned)atoi(getenv("M5_HBLANK_STRIDE"));
#else
    resume_path=psp_choose_start();
#endif
    if(!faults) {
        report("Checking cartridge and startup images...\n");
        if(load_startup_images(resume_path!=NULL)) {
            report("Cartridge verified. %s\n",resume_path?"Loading resume point...":"Running startup...");
            if(resume_path && !(resumed=state_load(resume_path))) {
                /* Never run a partly loaded machine: reset and cold-boot. */
                reset_test();
                report("STATE_FALLBACK COLD_BOOT\n");
                if(load_startup_images(0)) report("Cartridge verified. Running startup...\n");
            }
        }
    }
#ifdef PROBE_HOST_TEST
    if(!faults) me_snd_host_start();
#else
    if(!faults) psp_me_start();
#endif
    if(!resumed) run_window(0);
    if(!resumed && !faults && irq_trace_return && irq_accepts[1]) {
        uint32_t before=cpus[1].R[1];
        unsigned long long insns=g_insn_count[1];
        ARM7Target=ARM7Timestamp+32u;
        run_cpu(1);
        report("POST_IRQ_ARM7 R1=%08X->%08X INSN=%u IRQ_STAGE_FAULTS=%u\n",
               before,cpus[1].R[1],(unsigned)(g_insn_count[1]-insns),faults);
        report("IRQ_RESUME %s\n",!faults && cpus[1].R[1]>before &&
               before>=0x03800000u && cpus[1].R[1]<0x03810000u ? "PASS" : "FAIL");
    }
    if(!faults && (!resumed || requested_capture_frame)) {
        instruction_limit=startup_limit;
        /* A resumed host run first finishes the window the snapshot was cut
           in, so its slice boundaries match an uninterrupted run exactly. */
        if(resumed) run_window(0);
        for(unsigned window=0; !faults && !rom_capture_done && window<startup_windows; window++) {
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
#ifdef PROBE_HOST_TEST
    if(!faults && getenv("M5_SAVE_STATE") && !state_save(getenv("M5_SAVE_STATE"))) return 3;
#endif
    {
        unsigned long long elapsed_us=benchmark_time_us()-benchmark_start_us;
        unsigned long long guest_instructions=g_insn_count[0]+g_insn_count[1];
        unsigned long long guest_kips=elapsed_us ? guest_instructions*1000ull/elapsed_us : 0;
        report("BENCHMARK startup_us=%llu guest_instructions=%llu guest_kips=%llu windows=%u limit=%llu\n",
               elapsed_us,guest_instructions,guest_kips,startup_windows,startup_limit);
    }
#ifdef PROBE_HOST_TEST
    /* Optional local evidence for identifying the ROM-loaded overlay. */
    prof_dump();
    if(faults || getenv("M5_DUMP_EVIDENCE") || (argc>1 && !strcmp(argv[1],"--dump-overlay"))) {
        if(!dump_boundary_evidence()) {
            report("BOUNDARY_EVIDENCE WRITE_FAILED\n");
            return 2;
        }
        FILE *coverage=fopen("build/m5-executed-overlay-banks.txt","w");
        if(coverage) {
            for(unsigned i=0;i<sizeof(overlay_trace_used);i++)
                if(overlay_trace_used[i]) fprintf(coverage,"%08X\n",overlay_trace_starts[i]);
            fclose(coverage);
        }
        FILE *named=fopen("build/m5-executed-named.txt","w");
        if(named) {
            for(unsigned i=0;i<sizeof(overlay_trace_used);i++)
                if(overlay_trace_used[i]) fprintf(named,"%08X %s\n",overlay_trace_starts[i],overlay_trace_names[i]);
            for(unsigned i=0;i<ITCM_EXTRA_COUNT;i++)
                if(itcm_trace_used[i]) fprintf(named,"%08X ITCM\n",itcm_extra_banks[i].start);
            fclose(named);
        }
        FILE *startup=fopen("build/m5-executed-startup.txt","w");
        if(startup) {
            for(unsigned i=0;i<STARTUP_TRACE_MAX;i++)
                if(startup_trace_used[i]) fprintf(startup,"%u %08X\n",startup_trace_cpu[i],startup_trace_start[i]);
            fclose(startup);
        }
    }
#endif
    report("ARM9 PC=%08X INSN=%u DISPATCH=%u\n",cpus[0].R[15],(unsigned)g_insn_count[0],dispatches[0]);
    report("ARM7 PC=%08X INSN=%u DISPATCH=%u\n",cpus[1].R[15],(unsigned)g_insn_count[1],dispatches[1]);
#ifdef PROBE_HOST_TEST
    report("SCHED windows=%llu avg_cycles=%.1f long=%llu runs9=%llu runs7=%llu\n",sched_windows,
           sched_windows?(double)sched_cycles/(double)sched_windows:0.0,sched_long,sched_runs9,sched_runs7);
#endif
    report("HALT ARM9 count=%llu slices=%llu halted=%u ARM7 count=%llu slices=%llu halted=%u\n",
           halt_count[0],halt_slices[0],cpu_halted[0],halt_count[1],halt_slices[1],cpu_halted[1]);
    report("ARM7_CALL_027E8B50 entries=%u returns=%u\n",arm7_call_8b50_entries,arm7_call_8b50_returns);
    report("ARM9_CALL_020663C4 entries=%u returns=%u\n",arm9_call_663c4_entries,arm9_call_663c4_returns);
    report("ARCHIVE_CALLBACK entries=%u returns=%u\n",archive_call_entries,archive_call_returns);
    report("GUARDED_CODE dispatches=%u OVERLAYS=0,4 BYTE_GUARD=1 full_checks=%llu mode=%s\n",
           overlay_dispatches,code_full_checks,M5_MODE_NAME);
    report("CARD starts=%u words=%u completed=%u CMD=%02X ADDR=%02X%02X%02X%02X\n",card.starts,card.words,card.completions,card.command[0],card.command[1],card.command[2],card.command[3],card.command[4]);
    report("SAVE_SPI transfers=%u dirty=%u status=%02X VOLATILE=1\n",backup.transfers,backup.dirty,backup.status);
    report("IPC SEND9=%u RECV7=%u SEND7=%u RECV9=%u\n",sends[0],receives[1],sends[1],receives[0]);
    report("CPSR9=%08X CPSR7=%08X R0_9=%08X R1_9=%08X R12_9=%08X R0_7=%08X R1_7=%08X R2_7=%08X R3_7=%08X R4_7=%08X R6_7=%08X R12_7=%08X\n",cpus[0].cpsr,cpus[1].cpsr,cpus[0].R[0],cpus[0].R[1],cpus[0].R[12],cpus[1].R[0],cpus[1].R[1],cpus[1].R[2],cpus[1].R[3],cpus[1].R[4],cpus[1].R[6],cpus[1].R[12]);
    report("IME9=%u WRITES9=%u IME7=%u WRITES7=%u\n",IME[0],ime_writes[0],IME[1],ime_writes[1]);
    report("IRQ_ACCEPTS9=%u IRQ_ACCEPTS7=%u IE9=%08X IF9=%08X IE7=%08X IF7=%08X\n",irq_accepts[0],irq_accepts[1],IE[0],IF[0],IE[1],IF[1]);
    report("STARTUP_IRQ_SOURCE=%s\n",startup_irq_fired?"FORCED_TIMER2_FIXTURE":"ROM_ONLY_NO_INJECTION");
    report("INPUT reads9=%u reads7=%u changes=%u pressed=%03X\n",
           key_reads[0],key_reads[1],key_changes,key_pressed);
    report("DISPCAP writes=%u last=%08X now=%08X\n",dispcap_writes,dispcap_last_value,
           (uint32_t)display_regs[0][0x64]|((uint32_t)display_regs[0][0x65]<<8)|((uint32_t)display_regs[0][0x66]<<16)|((uint32_t)display_regs[0][0x67]<<24));
    report("DISPCAP completed=%u lines=%u pixels=%u unsupported=%X\n",
           dispcap_completed,dispcap_lines,dispcap_pixels,dispcap_unsupported);
    report("TOUCH spi_writes=%u tsc_commands=%u changes=%u down=%u x=%u y=%u spicnt=%04X\n",
           spi_writes,tsc_samples,touch_changes,touch_down,touch_x,touch_y,spi_cnt);
    for(unsigned cpu=0;cpu<2;cpu++)
        report("TIMERS ARM%u reads=%u writes=%u control=%04X,%04X,%04X,%04X overflows=%llu,%llu,%llu,%llu\n",
               cpu?7:9,timer_reads[cpu],timer_writes[cpu],timers[cpu][0].control,timers[cpu][1].control,
               timers[cpu][2].control,timers[cpu][3].control,
               (unsigned long long)timer_overflows[cpu][0],(unsigned long long)timer_overflows[cpu][1],
               (unsigned long long)timer_overflows[cpu][2],(unsigned long long)timer_overflows[cpu][3]);
    report("IRQ_TRACE entry=%u handler=%u return=%u vector=%08X handler_pc=%08X\n",irq_trace_entry,irq_trace_handler,irq_trace_return,irq_trace_vector,irq_trace_handler_pc);
    report("REJECTED_ENTRY=%u STARTUP_FAULTS=%u\n",rejected_entries,faults);
    report("STOP=%s CPU=ARM%u\n",fault_reason,first_cpu?7:9);
    report("INTERP_TOTAL entries=%u,%u insns=%llu,%llu m5x_dispatches=%u gcache_hits=%u overlay_dispatches=%u resume_misses=%llu hand_calls=%u\n",m5_interp_entries[0],m5_interp_entries[1],m5_interp_insns[0],m5_interp_insns[1],m5x_dispatches,gcache_hits,(unsigned)overlay_dispatches,m5n_resume_misses,m5h_calls);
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
    report("GX3D CPU fifo_words=%u commands=%u params=%u vertices=%u triangles=%u unknown=%u pending=%u\n",
           gx3d_fifo_words,gx3d_command_count,gx3d_parameter_count,gx3d_vertex_count,
           gx3d_triangle_count,gx3d_unknown_count,gx3d_pending_params);
    report("GX3D CPU attempts=%u reject_w=%u reject_clip=%u reject_cull=%u reject_area=%u swaps=%u viewport=%d,%d,%d,%d begin=%u end=%u vtx16=%u vtx10=%u mtx_mode=%u load4x4=%u load4x3=%u mult4x4=%u mult4x3=%u mult3x3=%u\n",
           gx3d_triangle_attempts,gx3d_reject_w,gx3d_reject_clip,gx3d_reject_cull,gx3d_reject_area,gx3d_swap_count,
           gx3d_viewport_x,gx3d_viewport_y,gx3d_viewport_width,gx3d_viewport_height,
           gx3d_command_hist[0x40],gx3d_command_hist[0x41],gx3d_command_hist[0x23],gx3d_command_hist[0x24],
           gx3d_command_hist[0x10],gx3d_command_hist[0x16],gx3d_command_hist[0x17],gx3d_command_hist[0x18],
           gx3d_command_hist[0x19],gx3d_command_hist[0x1A]);
    CurCPU=0;
    report("DISPLAY frames=%u VCOUNT=%u STAT9=%04X STAT7=%04X IRQ9=%u IRQ7=%u CNT_A=%08X CNT_B=%08X POWER=%04X\n",
           display_frames,display_vcount,display_stat[0],display_stat[1],display_vblank_irqs[0],display_vblank_irqs[1],
           display_read(0x04000000u),display_read(0x04001000u),video_power);
    report("DISPLAY_BG3 A=%04X B=%04X BRIGHT_A=%04X BRIGHT_B=%04X VRAM=%02X,%02X,%02X,%02X,%02X,%02X,%02X,%02X,%02X\n",
           render_reg16(0,14),render_reg16(1,14),render_reg16(0,0x6C),render_reg16(1,0x6C),
           vram_control[0],vram_control[1],vram_control[2],vram_control[3],vram_control[4],vram_control[5],vram_control[6],vram_control[7],vram_control[8]);
    report("DISPLAY_BG A=%04X,%04X,%04X,%04X B=%04X,%04X,%04X,%04X OAM=%04X,%04X,%04X/%04X,%04X,%04X\n",
           render_reg16(0,8),render_reg16(0,10),render_reg16(0,12),render_reg16(0,14),
           render_reg16(1,8),render_reg16(1,10),render_reg16(1,12),render_reg16(1,14),
           render_oam16(0,0),render_oam16(0,1),render_oam16(0,2),
           render_oam16(1,0),render_oam16(1,1),render_oam16(1,2));
    {
        unsigned bank_nonzero[9]={0}, pal_nonzero[2]={0}, oam_nonzero[2]={0};
        for(unsigned bank=0;bank<9;bank++) for(unsigned i=0;i<vram_size[bank];i++)
            bank_nonzero[bank] += vram[vram_offset[bank]+i]!=0;
        for(unsigned engine=0;engine<2;engine++) {
            const uint8_t *pal=(const uint8_t *)palette_ram+engine*0x400u;
            const uint8_t *oam=(const uint8_t *)oam_ram+engine*0x400u;
            for(unsigned i=0;i<0x400;i++) { pal_nonzero[engine]+=pal[i]!=0; oam_nonzero[engine]+=oam[i]!=0; }
        }
        report("GRAPHICS_DATA VRAM_NONZERO=%u,%u,%u,%u,%u,%u,%u,%u,%u PALETTE_NONZERO=%u,%u OAM_NONZERO=%u,%u\n",
               bank_nonzero[0],bank_nonzero[1],bank_nonzero[2],bank_nonzero[3],bank_nonzero[4],bank_nonzero[5],bank_nonzero[6],bank_nonzero[7],bank_nonzero[8],
               pal_nonzero[0],pal_nonzero[1],oam_nonzero[0],oam_nonzero[1]);
    }
    report("DMA starts=%u completed=%u units=%u\n",dma_starts,dma_completions,dma_units);
    report("SOUND block_samples=%u writes=%u starts=%u samples=%u capture_starts=%u capture_unsupported=%u master=%04X\n",snd_block_steps,snd_writes,snd_starts,snd_samples,snd_capture_starts,snd_capture_unsupported,snd_reg16(0x100u));
    if(!rom_image_ready) render_snapshot();
    report("IMAGE_RESULT %s ENGINE=%u\n",rom_image_ready?"NONUNIFORM_CAPTURE":"UNIFORM_CAPTURE",rom_image_engine);
    report("CAPTURE first_frame=%u final_frame=%u settled=%u GRAPHICS_CORRECTNESS=UNVERIFIED\n",
           rom_capture_first_frame?rom_capture_first_frame-1u:0u,display_frames,rom_capture_done);
    report("GX3D FRAME published=%u budget_hits=%u fifo_timing=APPROXIMATE\n",gx3d_publish_count,gx3d_budget_hits);
#ifdef PROBE_HOST_TEST
    if(getenv("M5_RASTER_CHECK")) { fprintf(stderr,"RASTER_CHECK span_errors=%u\n",gx3d_span_errors); if(gx3d_span_errors) exit(9); }
#endif
    report("GX3D TEXTURE samples=%u,%u,%u,%u,%u,%u,%u,%u transparent=%u lit=%u control=%04X modes_unverified=%u\n",
           gx3d_texture_samples[0],gx3d_texture_samples[1],gx3d_texture_samples[2],gx3d_texture_samples[3],
           gx3d_texture_samples[4],gx3d_texture_samples[5],gx3d_texture_samples[6],gx3d_texture_samples[7],
           gx3d_transparent_samples,gx3d_lit_vertices,gx3d_disp_control,gx3d_unsupported_modes);
    report("GX3D BLEND alpha_ref=%u alpha_rejected=%u duplicate_id_rejected=%u order=SUBMISSION\n",
           gx3d_alpha_ref,gx3d_alpha_rejected,gx3d_id_rejected);
    report("DISPLAY_BLEND A=%04X,%04X,%04X B=%04X,%04X,%04X CAPTURE_TARGET=%u\n",
           render_reg16(0,0x50),render_reg16(0,0x52),render_reg16(0,0x54),
           render_reg16(1,0x50),render_reg16(1,0x52),render_reg16(1,0x54),rom_capture_target_frame);
    report("ROM_SCANOUT A=%08X B=%08X NONUNIFORM_A=%u NONUNIFORM_B=%u UNSUPPORTED_A=%u UNSUPPORTED_B=%u\n",
           render_hash[0],render_hash[1],render_nonuniform[0],render_nonuniform[1],render_unsupported[0],render_unsupported[1]);
    report("RENDER_DATA SOURCE_NONZERO=%u,%u BG_PIXELS_A=%u,%u,%u,%u BG_PIXELS_B=%u,%u,%u,%u\n",
           render_source_nonzero[0],render_source_nonzero[1],
           render_layer_pixels[0][0],render_layer_pixels[0][1],render_layer_pixels[0][2],render_layer_pixels[0][3],
           render_layer_pixels[1][0],render_layer_pixels[1][1],render_layer_pixels[1][2],render_layer_pixels[1][3]);
    report("RENDER_SAMPLES BG_ENTRY_A=%04X,%04X,%04X,%04X BG_INDEX_A=%02X,%02X,%02X,%02X BG_ENTRY_B=%04X,%04X,%04X,%04X BG_INDEX_B=%02X,%02X,%02X,%02X\n",
           render_bg_entry_sample[0][0],render_bg_entry_sample[0][1],render_bg_entry_sample[0][2],render_bg_entry_sample[0][3],
           render_bg_index_sample[0][0],render_bg_index_sample[0][1],render_bg_index_sample[0][2],render_bg_index_sample[0][3],
           render_bg_entry_sample[1][0],render_bg_entry_sample[1][1],render_bg_entry_sample[1][2],render_bg_entry_sample[1][3],
           render_bg_index_sample[1][0],render_bg_index_sample[1][1],render_bg_index_sample[1][2],render_bg_index_sample[1][3]);
    report("OBJ_PIXELS A=%u B=%u\n",render_obj_pixels[0],render_obj_pixels[1]);
#ifdef PROBE_HOST_TEST
    report("ROM_SCANOUT_DUMP %s\n",render_dump("build/m5-rom-screens.ppm")?"build/m5-rom-screens.ppm":"FAILED");
#else
#ifdef M5_PERF
    /* V37 stopped during this optional memory-stick write; performance mode skips it. */
    report("ROM_SCANOUT_DUMP SKIPPED_IN_PERFORMANCE_MODE\n");
#else
    report("ROM_SCANOUT_DUMP_BEGIN\n");
    report("ROM_SCANOUT_DUMP %s\n",render_dump("psp-rom-screens.ppm")?"psp-rom-screens.ppm":"FAILED");
#endif
#endif
    report("GRAPHICS_STATUS %s\n",graphics_vram_writes?"VRAM_ACTIVITY":graphics_display_writes?"DISPLAY_REGISTER_ACTIVITY":graphics_palette_writes||graphics_oam_writes?"PALETTE_OAM_ONLY":"NO_DISPLAY_ACTIVITY");
    report("VRAM attempts=%u mapped_writes=%u control_writes=%u\n",graphics_vram_attempts,graphics_vram_writes,graphics_vram_control_writes);
    report("GRAPHICS_CAUSE %s\n",graphics_vram_writes?"VRAM_WRITE_REACHED":graphics_vram_attempts?"VRAM_WRITES_NOT_STORED":faults?(first_cpu?"ARM7_STARTUP_BLOCKER_BEFORE_VRAM":"ARM9_STARTUP_BLOCKER_BEFORE_VRAM"):"STARTUP_NOT_YET_RENDERING");
    report("VRAM_FIXTURE %s BANKS=%u/9 WRITES=%u (controlled test)\n",
           fixture_banks==9?"PASS":"FAIL",fixture_banks,fixture_writes);
#ifndef PROBE_HOST_TEST
    report("LOG %s\n",log_file?"mph_m5.log":"WRITE_FAILED");
    if(!faults) {
        report("START: resume execution. SELECT: pause/diagnostics. Analog+L: stylus. HOME: exit.\n");
        report("VIEWER_START PSP_FREE=%u resumed=%u\n",(unsigned)sceKernelTotalFreeMemSize(),resumed);
        report_to_screen=0;
        image_viewer();
    }
    if(log_file) fclose(log_file);
    sceKernelSleepThreadCB();
#endif
    return faults?1:0;
}

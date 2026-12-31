/* pspbench.c: run a PSP ELF (Hunters M5 build) in Unicorn MIPS and measure the
   cost per DS frame: instructions, plus a model of the Allegrex caches
   (16 KB I + 16 KB D, 2-way, 64-byte lines) so code size and memory traffic
   show up, not only instruction counts.

   usage: pspbench ELF SYMS ROOTDIR OUTDIR
     SYMS     psp-nm -n output for the ELF
     ROOTDIR  directory served as the program's current directory (data/, autotest.txt)
   env: BENCH_START=frame  BENCH_FRAMES=n  BENCH_MAX_INSNS=n (safety)
        BENCH_EDRAM_OPAQUE=1  BENCH_DCACHE=0|1 (default 1)  BENCH_PENALTY=cycles (40)
        BENCH_PROFILE=file (per-function instructions + I-misses over the window)
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unicorn/unicorn.h>

#define RAM_BASE 0x08000000u
#define RAM_SIZE 0x04000000u
#define EDRAM_SIZE 0x00200000u
#define EXIT_MAGIC 0x0BFFFFF0u

static uc_engine *uc;
static uint8_t *ram, *edram, *scratch;
static const char *rootdir, *outdir;
static char cwd[512] = "";

/* ---------- symbols ---------- */
typedef struct { uint32_t addr; char *name; } Sym;
static Sym *syms; static int nsyms;
static uint32_t sym_display_frames, stub_lo = 0xFFFFFFFFu, stub_hi = 0;
static uint32_t text_lo, text_hi;
static int cmp_sym(const void *a, const void *b) { uint32_t x = ((const Sym *)a)->addr, y = ((const Sym *)b)->addr; return x < y ? -1 : x > y; }
static void load_syms(const char *path) {
    FILE *f = fopen(path, "r"); char line[1024]; int cap = 0;
    if (!f) { perror(path); exit(1); }
    while (fgets(line, sizeof line, f)) {
        unsigned a; char t; char name[900];
        if (sscanf(line, "%x %c %899s", &a, &t, name) != 3) continue;
        if (nsyms == cap) { cap = cap ? cap * 2 : 4096; syms = realloc(syms, cap * sizeof(Sym)); }
        syms[nsyms].addr = a; syms[nsyms].name = strdup(name); nsyms++;
        if (!strcmp(name, "display_frames")) sym_display_frames = a;
    }
    fclose(f);
    qsort(syms, nsyms, sizeof(Sym), cmp_sym);
}
static const char *sym_name_exact(uint32_t a) {
    int lo = 0, hi = nsyms - 1;
    while (lo <= hi) { int m = (lo + hi) / 2; if (syms[m].addr == a) return syms[m].name; if (syms[m].addr < a) lo = m + 1; else hi = m - 1; }
    return 0;
}
static int sym_index_floor(uint32_t a) {
    int lo = 0, hi = nsyms - 1, r = -1;
    while (lo <= hi) { int m = (lo + hi) / 2; if (syms[m].addr <= a) { r = m; lo = m + 1; } else hi = m - 1; }
    return r;
}

/* ---------- memory helpers ---------- */
static uint8_t *gptr(uint32_t a) {
    uint32_t p = a & 0x1FFFFFFFu;
    if (p >= RAM_BASE && p < RAM_BASE + RAM_SIZE) return ram + (p - RAM_BASE);
    if (p >= 0x04000000u && p < 0x04000000u + EDRAM_SIZE) return edram + (p - 0x04000000u);
    if (p >= 0x00010000u && p < 0x00014000u) return scratch + (p - 0x00010000u);
    return 0;
}
static uint32_t rd32(uint32_t a) { uint8_t *p = gptr(a); uint32_t v = 0; if (p) memcpy(&v, p, 4); return v; }
static void wr32(uint32_t a, uint32_t v) { uint8_t *p = gptr(a); if (p) memcpy(p, &v, 4); }
static void rdstr(uint32_t a, char *out, int n) { int i; for (i = 0; i < n - 1; i++) { uint8_t *p = gptr(a + i); if (!p || !*p) break; out[i] = *p; } out[i] = 0; }
static uint32_t reg(int r) { uint32_t v; uc_reg_read(uc, r, &v); return v; }
static void setreg(int r, uint32_t v) { uc_reg_write(uc, r, &v); }

/* ---------- counters ---------- */
static uint64_t insns, blocks, imiss, dmiss_r, dmiss_w, dwb, dacc, edram_acc, uncached_acc;
static uint64_t vtime_us_extra;
static uint32_t *prof_insn, *prof_imiss, *prof_exec; /* per text word */
static int profiling;
static uint64_t mark_insns, mark_imiss, mark_dmr, mark_dmw, mark_dwb, mark_dacc, mark_edram, mark_unc;
static int bench_start = -1, bench_frames = 30, bench_started, penalty = 40, dcache_on = 1;
static uint32_t mark_frame;
static uint64_t max_insns = 4000000000ull;
static const char *profile_path;

/* 2-way, 64-byte lines, 128 sets */
typedef struct { uint32_t tag[128][2]; uint8_t valid[128][2], dirty[128][2], lru[128]; } Cache;
static Cache ic, dc;
static inline int cache_access(Cache *c, uint32_t addr, int write, int *wb) {
    uint32_t line = addr >> 6, set = line & 127u, tag = line >> 7;
    if (c->valid[set][0] && c->tag[set][0] == tag) { c->lru[set] = 1; if (write) c->dirty[set][0] = 1; return 0; }
    if (c->valid[set][1] && c->tag[set][1] == tag) { c->lru[set] = 0; if (write) c->dirty[set][1] = 1; return 0; }
    { int w = c->lru[set]; /* lru holds the way to replace */
      if (c->valid[set][w] && c->dirty[set][w]) (*wb)++;
      c->valid[set][w] = 1; c->tag[set][w] = tag; c->dirty[set][w] = (uint8_t)write; c->lru[set] = (uint8_t)(w ^ 1); }
    return 1;
}

static uint32_t cur_frame(void) { return sym_display_frames ? rd32(sym_display_frames) : 0; }
static uint64_t vtime_us(void) { return insns / 333u + vtime_us_extra; }

static void report_window(const char *tag) {
    uint32_t f = cur_frame(), n = f - mark_frame; double d = n ? n : 1;
    uint64_t I = insns - mark_insns, IM = imiss - mark_imiss, DR = dmiss_r - mark_dmr, DW = dmiss_w - mark_dmw, WB = dwb - mark_dwb;
    uint64_t cyc = I + (IM + DR + DW) * (uint64_t)penalty + WB * (uint64_t)(penalty / 2);
    printf("%s frames=%u..%u n=%u insns/frame=%.2fM imiss/frame=%.0fk dmiss/frame=%.0fk(r %.0fk w %.0fk) wb/frame=%.0fk dacc/frame=%.2fM edram/frame=%.0fk uncached/frame=%.0fk est_cycles/frame=%.1fM est_ds_fps=%.2f\n",
           tag, mark_frame, f, n, I / d / 1e6, IM / d / 1e3, (DR + DW) / d / 1e3, DR / d / 1e3, DW / d / 1e3, WB / d / 1e3,
           (dacc - mark_dacc) / d / 1e6, (edram_acc - mark_edram) / d / 1e3, (uncached_acc - mark_unc) / d / 1e3, cyc / d / 1e6, 333e6 / (cyc / d));
    fflush(stdout);
}

static uint32_t irq_if, irq_ie, irq_cur; static unsigned long long irq_bits[2][32], irq_n[2];
static void hook_irq(uc_engine *u, uint64_t addr, uint32_t size, void *ud) {
    (void)addr; (void)size; (void)ud; if (!bench_started) return;
    uint32_t c = rd32(irq_cur) & 1u, p = rd32(irq_if + 4 * c) & rd32(irq_ie + 4 * c); irq_n[c]++;
    for (int b = 0; b < 32; b++) if (p & (1u << b)) irq_bits[c][b]++; }
static void irq_report(void) { for (int c = 0; c < 2; c++) { printf("IRQ cpu=%d n=%llu:", c, irq_n[c]);
    for (int b = 0; b < 32; b++) if (irq_bits[c][b]) printf(" b%d=%llu", b, irq_bits[c][b]); printf("\n"); } }
static void write_profile(void) {
    typedef struct { uint64_t ins, im; int si; } P;
    P *p; int i, np = 0; FILE *f;
    if (!profile_path || !prof_insn) return;
    { const char *bp = getenv("BENCH_BLOCKS"); /* every block start: address, instructions, I-misses */
      if (bp) { FILE *bf = fopen(bp, "w");
        if (bf) { for (uint32_t w = 0; w < (text_hi - text_lo) / 4; w++) if (prof_insn[w] || prof_imiss[w])
            fprintf(bf, "%08x %u %u %u\n", text_lo + w * 4, prof_insn[w], prof_imiss[w], prof_exec[w]); fclose(bf); } } }
    p = calloc(nsyms + 1, sizeof(P));
    for (i = 0; i < nsyms; i++) p[i].si = i;
    for (uint32_t w = 0; w < (text_hi - text_lo) / 4; w++) {
        if (!prof_insn[w] && !prof_imiss[w]) continue;
        int si = sym_index_floor(text_lo + w * 4);
        if (si < 0) continue;
        p[si].ins += prof_insn[w]; p[si].im += prof_imiss[w];
    }
    { uint64_t ti = 0, tm = 0; for (i = 0; i < nsyms; i++) { ti += p[i].ins; tm += p[i].im; }
      /* sort by estimated cycles */
      for (i = 0; i < nsyms; i++) if (p[i].ins || p[i].im) p[np++] = p[i];
      int cmp(const void *a, const void *b) { const P *x = a, *y = b; uint64_t cx = x->ins + x->im * penalty, cy = y->ins + y->im * penalty; return cx < cy ? 1 : cx > cy ? -1 : 0; }
      qsort(p, np, sizeof(P), cmp);
      f = fopen(profile_path, "w");
      fprintf(f, "# total insns %llu imiss %llu (penalty %d)\n# est%%  ins%%  imiss%%  insns  imiss  function\n", (unsigned long long)ti, (unsigned long long)tm, penalty);
      uint64_t tc = ti + tm * penalty;
      for (i = 0; i < np && i < 400; i++)
          fprintf(f, "%6.2f %6.2f %6.2f %10llu %8llu %s\n", 100.0 * (p[i].ins + p[i].im * penalty) / tc, 100.0 * p[i].ins / ti, tm ? 100.0 * p[i].im / tm : 0,
                  (unsigned long long)p[i].ins, (unsigned long long)p[i].im, syms[p[i].si].name);
      fclose(f); }
    free(p);
}

static int restart_with_dcache;
static void hook_memop(uc_engine *u, uint64_t addr, uint32_t size, void *ud);
static uint32_t *memop;
static void install_dcache(void) {
    uint32_t nw = (text_hi - text_lo) / 4, cnt = 0; uc_hook h3; memop = calloc(nw, 4);
    for (uint32_t i = 0; i < nw; i++) { uint32_t w = rd32(text_lo + i * 4), op = w >> 26;
        int ld = (op >= 0x20 && op <= 0x26) || op == 0x31 || op == 0x30, st = (op >= 0x28 && op <= 0x2B) || op == 0x2E || op == 0x39 || op == 0x38;
        if (ld || st) { memop[i] = 0x80000000u | (st ? 0x40000000u : 0) | (((w >> 21) & 31) << 16) | (w & 0xFFFFu); cnt++; } }
    printf("memops %u, data cache model on\n", cnt); fflush(stdout);
    uc_hook_add(uc, &h3, UC_HOOK_CODE, hook_memop, 0, text_lo, text_hi - 1);
}
#define HN 8192
static uint32_t hist_k[HN], hist_n[HN], histr_k[HN], histr_n[HN];
static void hist_add(uint32_t *K, uint32_t *N, uint32_t k) { uint32_t h = (k * 2654435761u) >> 19; while (N[h] && K[h] != k) h = (h + 1) & (HN - 1); K[h] = k; N[h]++; }
static void hook_hist(uc_engine *u, uint64_t addr, uint32_t size, void *ud) {
    (void)addr; (void)size; (void)ud; if (!bench_started) return; uint32_t a0, ra; uc_reg_read(u, UC_MIPS_REG_A0, &a0); uc_reg_read(u, UC_MIPS_REG_RA, &ra);
    hist_add(hist_k, hist_n, a0 & ~3u); hist_add(histr_k, histr_n, ra); }
static void hist_print(uint32_t *K, uint32_t *N, const char *tag) { for (int t = 0; t < 25; t++) { int b = -1; for (int i = 0; i < HN; i++) if (N[i] && (b < 0 || N[i] > N[b])) b = i;
    if (b < 0) break; printf("%s %08x %u\n", tag, K[b], N[b]); N[b] = 0; } }
static void hist_report(void) { hist_print(hist_k, hist_n, "HIST_A"); hist_print(histr_k, histr_n, "HIST_RA"); }
static FILE *trace_f; static uint32_t trace_buf[1 << 16]; static unsigned trace_n;
static void trace_flush(void) { if (trace_f && trace_n) { fwrite(trace_buf, 4, trace_n, trace_f); trace_n = 0; } }
static uint32_t watch_addr, watch_last = 0xDEADBEEFu, iow_addr, iow_gcpu; static int iow_left = 50;
static void hook_iow(uc_engine *u, uint64_t addr, uint32_t size, void *ud) {
    (void)size; (void)ud; uint32_t a0, a1, ra; uc_reg_read(u, UC_MIPS_REG_A0, &a0); uc_reg_read(u, UC_MIPS_REG_A1, &a1); uc_reg_read(u, UC_MIPS_REG_RA, &ra);
    if (a0 == iow_addr && iow_left > 0) { iow_left--; printf("IOW fn=%08x a=%08x v=%08x pc=%08x lr=%08x ra=%08x frame=%u\n", (uint32_t)addr, a0, a1, rd32(iow_gcpu + 60), rd32(iow_gcpu + 56), ra, rd32(sym_display_frames)); } }
static void check_frame(void) {
    uint32_t f = cur_frame();
    if (watch_addr) { uint32_t v = rd32(watch_addr); if (v != watch_last) { printf("WATCH frame=%u %08x\n", f, v); watch_last = v; } }
    if (bench_start >= 0 && !bench_started && f >= (uint32_t)bench_start) {
        bench_started = 1; mark_frame = f; mark_insns = insns; mark_imiss = imiss; mark_dmr = dmiss_r; mark_dmw = dmiss_w; mark_dwb = dwb;
        mark_dacc = dacc; mark_edram = edram_acc; mark_unc = uncached_acc;
        if (profile_path) profiling = 1;
        if (dcache_on) { install_dcache(); uc_ctl_flush_tb(uc); }
        printf("BENCH_START frame=%u insns=%llu\n", f, (unsigned long long)insns); fflush(stdout);
    }
    if (bench_started && f >= mark_frame + (uint32_t)bench_frames) {
        report_window("BENCH");
        write_profile();
        uc_emu_stop(uc);
    }
}

/* ---------- hooks ---------- */
static void hook_block(uc_engine *u, uint64_t addr, uint32_t size, void *ud) {
    uint32_t a = (uint32_t)addr, n = size / 4u, l, l0 = a >> 6, l1 = (a + size - 1u) >> 6;
    int wb = 0;
    insns += n; blocks++;
    for (l = l0; l <= l1; l++) if (cache_access(&ic, l << 6, 0, &wb)) {
        imiss++;
        if (profiling && a >= text_lo && a < text_hi) prof_imiss[((l << 6 < a ? a : l << 6) - text_lo) / 4]++;
    }
    if (profiling && a >= text_lo && a + size <= text_hi) { prof_insn[(a - text_lo) / 4] += n; prof_exec[(a - text_lo) / 4]++; }
    if (profiling && trace_f && a >= text_lo && a + size <= text_hi) { trace_buf[trace_n++] = a; trace_buf[trace_n++] = size; if (trace_n >= (1u << 16)) trace_flush(); }
    if ((insns & 0xFFFFF) < n) check_frame();
    if (insns > max_insns) { printf("MAX_INSNS reached\n"); uc_emu_stop(u); }
}
static uint32_t *memop_unused; /* per text word: 0, or 0x80000000 | write<<30 | base<<16 | (uint16_t)offset */
static void data_access(uint32_t a, int write);
static void hook_memop(uc_engine *u, uint64_t addr, uint32_t size, void *ud) {
    uint32_t m = memop[((uint32_t)addr - text_lo) >> 2];
    if (!m) return;
    data_access(reg(UC_MIPS_REG_0 + ((m >> 16) & 31)) + (uint32_t)(int16_t)m, (m >> 30) & 1);
}
static void data_access(uint32_t a, int write) {
    int wb = 0; int type = write ? UC_MEM_WRITE : UC_MEM_READ;
    dacc++;
    if ((a & 0xF0000000u) == 0x40000000u) { uncached_acc++; return; }
    if ((a & 0x1FFFFFFFu) >= 0x04000000u && (a & 0x1FFFFFFFu) < 0x04200000u) { edram_acc++; return; }
    if (cache_access(&dc, a, type == UC_MEM_WRITE, &wb)) { if (type == UC_MEM_WRITE) dmiss_w++; else dmiss_r++; }
    dwb += (uint64_t)wb;
}

/* ---------- stubs ---------- */
typedef struct { char path[600]; FILE *f; int used; } Fd;
static Fd fds[64];
static uint32_t heap_next, heap_end, next_id = 0x100, threads_started;
static uint32_t blocks_addr[256]; static int nblocks;
static int edram_opaque;

static void resolve_path(const char *p, char *out, size_t n, int for_write) {
    const char *q = p; char tmp[600];
    if (!strncmp(q, "ms0:", 4) || !strncmp(q, "host0:", 6)) { q = strchr(q, ':') + 1; }
    /* absolute PSP paths: keep only the last component under root */
    if (q[0] == '/') { const char *s = strrchr(q, '/'); snprintf(tmp, sizeof tmp, "%s", s + 1);
        /* data/... keep */
        const char *d = strstr(q, "/data/"); if (d) snprintf(tmp, sizeof tmp, "%s", d + 1); }
    else snprintf(tmp, sizeof tmp, "%s%s", cwd, q);
    if (for_write) { snprintf(out, n, "%s/%s", outdir, tmp); return; }
    snprintf(out, n, "%s/%s", outdir, tmp);
    { FILE *t = fopen(out, "rb"); if (t) { fclose(t); return; } }
    snprintf(out, n, "%s/%s", rootdir, tmp);
}

static int stub_call(const char *name) {
    uint32_t a0 = reg(UC_MIPS_REG_A0), a1 = reg(UC_MIPS_REG_A1), a2 = reg(UC_MIPS_REG_A2), a3 = reg(UC_MIPS_REG_A3);
    uint32_t t0 = reg(UC_MIPS_REG_T0), v0 = 0, v1 = 0; int set_v1 = 0;
    if (!strcmp(name, "sceIoOpen")) {
        char p[600], full[1300]; rdstr(a0, p, sizeof p); int w = (a1 & 0x0602) || (a1 & 3) == 2 || (a1 & 3) == 3;
        int i; for (i = 3; i < 64 && fds[i].used; i++);
        resolve_path(p, full, sizeof full, w);
        const char *mode = (a1 & 0x100) ? "ab" : (a1 & 0x400) ? "w+b" : (a1 & 0x200) ? ((a1 & 3) == 3 ? "a+b" : "wb") : ((a1 & 3) == 3 ? "r+b" : (a1 & 3) == 2 ? "wb" : "rb");
        FILE *f = (i < 64) ? fopen(full, mode) : 0;
        if (!f && w) { /* create dirs not supported; try plain */ }
        if (!f) v0 = 0x80010002u; else { fds[i].f = f; fds[i].used = 1; snprintf(fds[i].path, sizeof fds[i].path, "%s", full); v0 = i; }
        if (getenv("BENCH_IOLOG")) printf("IO open %s -> %s %s %d\n", p, full, mode, (int)v0);
    } else if (!strcmp(name, "sceIoClose")) { if (a0 < 64 && fds[a0].used) { fclose(fds[a0].f); fds[a0].used = 0; } v0 = 0; }
    else if (!strcmp(name, "sceIoRead")) {
        if (a0 < 64 && fds[a0].used) { uint8_t *p = gptr(a1); size_t r = p ? fread(p, 1, a2, fds[a0].f) : 0; v0 = (uint32_t)r; } else v0 = 0x80020001u;
    } else if (!strcmp(name, "sceIoWrite")) {
        uint8_t *p = gptr(a1);
        if (a0 == 1 || a0 == 2) { if (p) fwrite(p, 1, a2, stdout); v0 = a2; }
        else if (a0 < 64 && fds[a0].used && p) { v0 = (uint32_t)fwrite(p, 1, a2, fds[a0].f); fflush(fds[a0].f); } else v0 = 0x80020001u;
    } else if (!strcmp(name, "sceIoLseek")) {
        int64_t off = (int64_t)(((uint64_t)a3 << 32) | a2); int wh = (int)t0;
        if (a0 < 64 && fds[a0].used) { fseeko(fds[a0].f, off, wh == 0 ? SEEK_SET : wh == 1 ? SEEK_CUR : SEEK_END); int64_t r = ftello(fds[a0].f); v0 = (uint32_t)r; v1 = (uint32_t)((uint64_t)r >> 32); }
        else { v0 = 0xFFFFFFFFu; v1 = 0xFFFFFFFFu; }
        set_v1 = 1;
    } else if (!strcmp(name, "sceIoGetstat")) {
        char p[600], full[1300]; rdstr(a0, p, sizeof p); resolve_path(p, full, sizeof full, 0);
        FILE *f = fopen(full, "rb");
        if (!f) v0 = 0x80010002u; else { fseeko(f, 0, SEEK_END); int64_t s = ftello(f); fclose(f); uint8_t *q = gptr(a1);
            if (q) { memset(q, 0, 16); uint32_t mode = 0x2000 | 0x1FF; memcpy(q, &mode, 4); memcpy(q + 8, &s, 8); } v0 = 0; }
    } else if (!strcmp(name, "sceIoDopen")) v0 = 0x80010002u;
    else if (!strcmp(name, "sceIoDclose")) v0 = 0;
    else if (!strcmp(name, "sceIoChdir")) { char p[600]; rdstr(a0, p, sizeof p); v0 = 0; /* stay at root */ }
    else if (!strcmp(name, "sceKernelStdin")) v0 = 0;
    else if (!strcmp(name, "sceKernelStdout")) v0 = 1;
    else if (!strcmp(name, "sceKernelStderr")) v0 = 2;
    else if (!strcmp(name, "sceKernelMaxFreeMemSize") || !strcmp(name, "sceKernelTotalFreeMemSize")) v0 = heap_end - heap_next;
    else if (!strcmp(name, "sceKernelAllocPartitionMemory")) {
        uint32_t size = (a3 + 255u) & ~255u;
        if (heap_next + size > heap_end || nblocks >= 256) v0 = 0x800200D9u;
        else { blocks_addr[nblocks] = heap_next; heap_next += size; v0 = 0x1000 + nblocks; nblocks++; }
    } else if (!strcmp(name, "sceKernelFreePartitionMemory")) v0 = 0;
    else if (!strcmp(name, "sceKernelGetBlockHeadAddr")) { int i = (int)a0 - 0x1000; v0 = (i >= 0 && i < nblocks) ? blocks_addr[i] : 0; }
    else if (!strcmp(name, "sceKernelCreateThread")) { v0 = next_id++; wr32(RAM_BASE + 0x100 + (v0 & 0xFF) * 8, a1); wr32(RAM_BASE + 0x104 + (v0 & 0xFF) * 8, a3); }
    else if (!strcmp(name, "sceKernelStartThread")) {
        if (!threads_started++) {
            uint32_t entry = rd32(RAM_BASE + 0x100 + (a0 & 0xFF) * 8), sp = 0x0BF00000u;
            uint8_t *src = gptr(a2), *dst;
            sp -= (a1 + 15u) & ~15u; dst = gptr(sp); if (src && dst && a1) memcpy(dst, src, a1);
            uint32_t argp = sp; sp -= 64;
            setreg(UC_MIPS_REG_A0, a1); setreg(UC_MIPS_REG_A1, a1 ? argp : 0); setreg(UC_MIPS_REG_SP, sp);
            setreg(UC_MIPS_REG_RA, entry); setreg(UC_MIPS_REG_PC, entry);
            return 1; /* PC already set; the stub's jr ra also lands on entry */
        }
        v0 = 0;
    } else if (!strcmp(name, "sceKernelExitThread") || !strcmp(name, "sceKernelExitGame") || !strcmp(name, "sceKernelSelfStopUnloadModule")) {
        printf("EXIT via %s\n", name); uc_emu_stop(uc); return 1;
    } else if (!strcmp(name, "sceKernelSleepThreadCB")) { printf("SLEEP (main thread done)\n"); uc_emu_stop(uc); return 1; }
    else if (!strcmp(name, "sceKernelDelayThreadCB")) { vtime_us_extra += a0; v0 = 0; }
    else if (!strcmp(name, "sceKernelGetSystemTimeWide")) { uint64_t t = vtime_us(); v0 = (uint32_t)t; v1 = (uint32_t)(t >> 32); set_v1 = 1; }
    else if (!strcmp(name, "sceKernelGetSystemTimeLow")) v0 = (uint32_t)vtime_us();
    else if (!strcmp(name, "sceKernelTryReceiveMsgPipe") || !strcmp(name, "sceKernelReceiveMsgPipe")) v0 = 0x800201B2u;
    else if (!strcmp(name, "sceKernelReferMsgPipeStatus")) { uint8_t *q = gptr(a1); if (q) memset(q, 0, 52); v0 = 0; }
    else if (!strcmp(name, "scePowerGetCpuClockFrequency")) v0 = 333;
    else if (!strcmp(name, "scePowerGetBusClockFrequency")) v0 = 166;
    else if (!strcmp(name, "sceGeEdramGetAddr")) v0 = 0x04000000u;
    else if (!strcmp(name, "sceGeListEnQueue")) { v0 = next_id++; if (!edram_opaque) { wr32(0x44000000u + 0x1DC000u, 0xFFFFFFFFu); wr32(0x44000000u + 0x1DC004u, 0xFFFFFFFFu); wr32(0x44000000u + 0x1DC008u, 0xFFFFFFFFu); wr32(0x44000000u + 0x1DC00Cu, 0xFFFFFFFFu); } }
    else if (!strcmp(name, "sceCtrlReadBufferPositive") || !strcmp(name, "sceCtrlPeekBufferPositive")) { uint8_t *q = gptr(a0); if (q) { memset(q, 0, 16); uint32_t ts = (uint32_t)vtime_us(); memcpy(q, &ts, 4); q[8] = 128; q[9] = 128; } v0 = 1; }
    else if (!strcmp(name, "sceAudioOutputBlocking")) v0 = 0;
    else v0 = 0; /* everything else: success */
    setreg(UC_MIPS_REG_V0, v0); if (set_v1) setreg(UC_MIPS_REG_V1, v1);
    return 0;
}
static void hook_stub(uc_engine *u, uint64_t addr, uint32_t size, void *ud) {
    const char *name = sym_name_exact((uint32_t)addr);
    uint32_t ra = reg(UC_MIPS_REG_RA);
    if (getenv("BENCH_STUBLOG")) printf("stub %s ra=%08x insns=%llu\n", name ? name : "?", ra, (unsigned long long)insns);
    if (!name) { printf("unknown stub at %08x\n", (unsigned)addr); uc_emu_stop(u); return; }
    if (!stub_call(name)) setreg(UC_MIPS_REG_PC, ra);
}
static long trace_left;
static void hook_trace(uc_engine *u, uint64_t addr, uint32_t size, void *ud) {
    if (trace_left-- > 0) printf("T %08x %08x sp=%08x ra=%08x a0=%08x v0=%08x\n", (unsigned)addr, rd32((uint32_t)addr), reg(UC_MIPS_REG_SP), reg(UC_MIPS_REG_RA), reg(UC_MIPS_REG_A0), reg(UC_MIPS_REG_V0));
}
static void hook_exit(uc_engine *u, uint64_t addr, uint32_t size, void *ud) { printf("main returned\n"); uc_emu_stop(u); }

/* Allegrex-only instructions emulated by per-address hooks */
static int sx16(uint32_t v) { return (int16_t)v; }
static void allegrex_exec(uint32_t w) {
    uint32_t rs = (w >> 21) & 31, rt = (w >> 16) & 31, rd = (w >> 11) & 31, sa = (w >> 6) & 31;
    int regs[32] = { UC_MIPS_REG_0, UC_MIPS_REG_1, UC_MIPS_REG_2, UC_MIPS_REG_3, UC_MIPS_REG_4, UC_MIPS_REG_5, UC_MIPS_REG_6, UC_MIPS_REG_7,
        UC_MIPS_REG_8, UC_MIPS_REG_9, UC_MIPS_REG_10, UC_MIPS_REG_11, UC_MIPS_REG_12, UC_MIPS_REG_13, UC_MIPS_REG_14, UC_MIPS_REG_15,
        UC_MIPS_REG_16, UC_MIPS_REG_17, UC_MIPS_REG_18, UC_MIPS_REG_19, UC_MIPS_REG_20, UC_MIPS_REG_21, UC_MIPS_REG_22, UC_MIPS_REG_23,
        UC_MIPS_REG_24, UC_MIPS_REG_25, UC_MIPS_REG_26, UC_MIPS_REG_27, UC_MIPS_REG_28, UC_MIPS_REG_29, UC_MIPS_REG_30, UC_MIPS_REG_31 };
    uint32_t vs = reg(regs[rs]), vt = reg(regs[rt]), r;
    if ((w >> 26) == 0 && (w & 63) == 0x2C) r = ((int32_t)vs > (int32_t)vt) ? vs : vt;
    else if ((w >> 26) == 0 && (w & 63) == 0x2D) r = ((int32_t)vs < (int32_t)vt) ? vs : vt;
    else { /* bitrev rd, rt */ r = 0; for (int i = 0; i < 32; i++) if (vt & (1u << i)) r |= 1u << (31 - i); }
    (void)sa;
    if (rd) setreg(regs[rd], r);
}
static void hook_allegrex(uc_engine *u, uint64_t addr, uint32_t size, void *ud) {
    uint32_t a = (uint32_t)addr; uint32_t w = rd32(a);
    allegrex_exec(w);
    insns++;
    setreg(UC_MIPS_REG_PC, a + 4);
}
/* branch whose delay slot holds an Allegrex op: evaluate the branch, run the slot, jump */
static int gpr_index_to_uc(int i) { return UC_MIPS_REG_0 + i; }
static void hook_branch_slot(uc_engine *u, uint64_t addr, uint32_t size, void *ud) {
    uint32_t a = (uint32_t)addr, w = rd32(a), slot = rd32(a + 4);
    uint32_t op = w >> 26, rs = (w >> 21) & 31, rt = (w >> 16) & 31;
    int32_t vs = (int32_t)reg(gpr_index_to_uc(rs)), vt = (int32_t)reg(gpr_index_to_uc(rt));
    uint32_t target = a + 8, taken = 0, likely = 0, link = 0, linkreg = 31;
    uint32_t btarget = a + 4 + ((uint32_t)sx16(w) << 2);
    switch (op) {
    case 0x00: if ((w & 63) == 8 || (w & 63) == 9) { taken = 1; btarget = (uint32_t)vs; if ((w & 63) == 9) { link = 1; linkreg = (w >> 11) & 31; } } break;
    case 0x01: switch (rt) { case 0: taken = vs < 0; break; case 1: taken = vs >= 0; break; case 2: taken = vs < 0; likely = 1; break; case 3: taken = vs >= 0; likely = 1; break;
                             case 16: taken = vs < 0; link = 1; break; case 17: taken = vs >= 0; link = 1; break; } break;
    case 0x02: taken = 1; btarget = ((a + 4) & 0xF0000000u) | ((w & 0x03FFFFFFu) << 2); break;
    case 0x03: taken = 1; link = 1; btarget = ((a + 4) & 0xF0000000u) | ((w & 0x03FFFFFFu) << 2); break;
    case 0x04: taken = vs == vt; break; case 0x05: taken = vs != vt; break; case 0x06: taken = vs <= 0; break; case 0x07: taken = vs > 0; break;
    case 0x14: taken = vs == vt; likely = 1; break; case 0x15: taken = vs != vt; likely = 1; break; case 0x16: taken = vs <= 0; likely = 1; break; case 0x17: taken = vs > 0; likely = 1; break;
    default: printf("unhandled branch %08x at %08x\n", w, a); uc_emu_stop(u); return;
    }
    if (link) setreg(gpr_index_to_uc(linkreg), a + 8);
    if (taken || !likely) allegrex_exec(slot);
    if (taken) target = btarget;
    insns += 2;
    setreg(UC_MIPS_REG_PC, target);
}

static int is_allegrex_hooked(uint32_t w) {
    if ((w >> 26) == 0 && ((w & 63) == 0x2C || (w & 63) == 0x2D)) return 1; /* max/min */
    if ((w >> 26) == 0x1F && (w & 63) == 0x20 && ((w >> 6) & 31) == 0x14) return 1; /* bitrev */
    return 0;
}
static int is_branch(uint32_t w) {
    uint32_t op = w >> 26;
    if (op == 0 && ((w & 63) == 8 || (w & 63) == 9)) return 1;
    if (op == 1 || op == 2 || op == 3 || (op >= 4 && op <= 7) || (op >= 0x14 && op <= 0x17)) return 1;
    if (op == 0x11 && ((w >> 21) & 31) == 8) return 2; /* bc1x: not handled */
    return 0;
}

static void patch_text(void) {
    int nrew = 0, nhook = 0, nslot = 0;
    for (uint32_t a = text_lo; a < text_hi; a += 4) {
        uint32_t w = rd32(a), op = w >> 26, fn = w & 63;
        if (op == 0x1C && fn == 0x24) { wr32(a, (((w >> 16) & 31) << 11) | 0x21); nrew++; continue; } /* mfic rt -> rt = 0 */
        if (op == 0x1C && fn == 0x26) { wr32(a, 0); nrew++; continue; } /* mtic -> nop */
        if (op == 0) {
            uint32_t rs = (w >> 21) & 31, rt = (w >> 16) & 31, rd = (w >> 11) & 31;
            if (fn == 0x16 && rt == 0 && ((w >> 6) & 31) == 0) { wr32(a, (0x1Cu << 26) | (rs << 21) | (rd << 16) | (rd << 11) | 0x20); nrew++; continue; } /* clz */
            if (fn == 0x17 && rt == 0 && ((w >> 6) & 31) == 0) { wr32(a, (0x1Cu << 26) | (rs << 21) | (rd << 16) | (rd << 11) | 0x21); nrew++; continue; } /* clo */
            if ((fn == 0x1C || fn == 0x1D || fn == 0x2E || fn == 0x2F) && rd == 0 && ((w >> 6) & 31) == 0) {
                uint32_t f2 = fn == 0x1C ? 0 : fn == 0x1D ? 1 : fn == 0x2E ? 4 : 5;
                wr32(a, (0x1Cu << 26) | (rs << 21) | (rt << 16) | f2); nrew++; continue; }
        }
    }
    for (uint32_t a = text_lo; a < text_hi; a += 4) {
        uint32_t w = rd32(a); uc_hook h;
        if (!is_allegrex_hooked(w)) continue;
        if (a > text_lo && is_branch(rd32(a - 4))) {
            if (is_branch(rd32(a - 4)) == 2) printf("warning: allegrex op in bc1 delay slot at %08x\n", a);
            uc_hook_add(uc, &h, UC_HOOK_CODE, hook_branch_slot, 0, a - 4, a - 4); nslot++;
        } else { uc_hook_add(uc, &h, UC_HOOK_CODE, hook_allegrex, 0, a, a); nhook++; }
    }
    printf("allegrex: rewritten %d, hooked %d, branch-slot hooks %d\n", nrew, nhook, nslot);
}

int main(int argc, char **argv) {
    FILE *f; uint8_t hdr[52];
    if (argc < 5) { fprintf(stderr, "usage: pspbench ELF SYMS ROOT OUT\n"); return 1; }
    rootdir = argv[3]; outdir = argv[4];
    if (getenv("BENCH_START")) bench_start = atoi(getenv("BENCH_START"));
    if (getenv("BENCH_FRAMES")) bench_frames = atoi(getenv("BENCH_FRAMES"));
    if (getenv("BENCH_PENALTY")) penalty = atoi(getenv("BENCH_PENALTY"));
    if (getenv("BENCH_DCACHE")) dcache_on = atoi(getenv("BENCH_DCACHE"));
    if (getenv("BENCH_MAX_INSNS")) max_insns = strtoull(getenv("BENCH_MAX_INSNS"), 0, 0);
    edram_opaque = getenv("BENCH_EDRAM_OPAQUE") && atoi(getenv("BENCH_EDRAM_OPAQUE"));
    profile_path = getenv("BENCH_PROFILE");
    load_syms(argv[2]);
    for (int i = 0; i < nsyms; i++) {
        if (!strncmp(syms[i].name, "sce", 3) && syms[i].addr >= 0x0A000000u) {}
    }
    ram = calloc(1, RAM_SIZE); edram = calloc(1, EDRAM_SIZE); scratch = calloc(1, 0x4000);
    if (uc_open(UC_ARCH_MIPS, UC_MODE_MIPS32 | UC_MODE_LITTLE_ENDIAN, &uc)) { fprintf(stderr, "uc_open failed\n"); return 1; }
    uc_ctl_set_cpu_model(uc, UC_CPU_MIPS32_24KF);
    uc_mem_map_ptr(uc, RAM_BASE, RAM_SIZE, UC_PROT_ALL, ram);
    uc_mem_map_ptr(uc, RAM_BASE | 0x40000000u, RAM_SIZE, UC_PROT_ALL, ram);
    uc_mem_map_ptr(uc, 0x04000000u, EDRAM_SIZE, UC_PROT_ALL, edram);
    uc_mem_map_ptr(uc, 0x44000000u, EDRAM_SIZE, UC_PROT_ALL, edram);
    uc_mem_map_ptr(uc, 0x00010000u, 0x4000, UC_PROT_ALL, scratch);
    if (edram_opaque) for (uint32_t i = 0; i < EDRAM_SIZE; i += 4) { uint32_t v = 0x1F000000u; memcpy(edram + i, &v, 4); }

    /* ELF */
    f = fopen(argv[1], "rb"); if (!f) { perror(argv[1]); return 1; }
    fread(hdr, 1, 52, f);
    uint32_t entry, phoff, shoff; uint16_t phnum, shnum, shstrndx, phentsize, shentsize;
    memcpy(&entry, hdr + 24, 4); memcpy(&phoff, hdr + 28, 4); memcpy(&shoff, hdr + 32, 4);
    memcpy(&phentsize, hdr + 42, 2); memcpy(&phnum, hdr + 44, 2); memcpy(&shentsize, hdr + 46, 2); memcpy(&shnum, hdr + 48, 2); memcpy(&shstrndx, hdr + 50, 2);
    uint32_t load_end = 0;
    for (int i = 0; i < phnum; i++) {
        uint8_t ph[32]; uint32_t type, off, va, fsz, msz;
        fseek(f, phoff + i * phentsize, SEEK_SET); fread(ph, 1, 32, f);
        memcpy(&type, ph, 4); memcpy(&off, ph + 4, 4); memcpy(&va, ph + 8, 4); memcpy(&fsz, ph + 16, 4); memcpy(&msz, ph + 20, 4);
        if (type != 1) continue;
        fseek(f, off, SEEK_SET); fread(gptr(va), 1, fsz, f);
        if (va + msz > load_end) load_end = va + msz;
    }
    { /* section names: .text and .sceStub.text */
        uint8_t sh[40]; uint32_t stroff; char *strs;
        fseek(f, shoff + shstrndx * shentsize, SEEK_SET); fread(sh, 1, 40, f);
        uint32_t ssz; memcpy(&stroff, sh + 16, 4); memcpy(&ssz, sh + 20, 4);
        strs = malloc(ssz); fseek(f, stroff, SEEK_SET); fread(strs, 1, ssz, f);
        for (int i = 0; i < shnum; i++) {
            uint32_t nm, addr, size;
            fseek(f, shoff + i * shentsize, SEEK_SET); fread(sh, 1, 40, f);
            memcpy(&nm, sh, 4); memcpy(&addr, sh + 12, 4); memcpy(&size, sh + 20, 4);
            if (!strcmp(strs + nm, ".text")) { text_lo = addr; text_hi = addr + size; }
            if (!strcmp(strs + nm, ".sceStub.text")) { stub_lo = addr; stub_hi = addr + size; }
        }
        free(strs);
    }
    fclose(f);
    printf("entry %08x text %08x-%08x stubs %08x-%08x load_end %08x display_frames %08x\n", entry, text_lo, text_hi, stub_lo, stub_hi, load_end, sym_display_frames);
    heap_next = (load_end + 0xFFFFu) & ~0xFFFFu; heap_end = 0x0BC00000u; /* thread stack above */

    prof_insn = calloc((text_hi - text_lo) / 4 + 1, 4); prof_imiss = calloc((text_hi - text_lo) / 4 + 1, 4); prof_exec = calloc((text_hi - text_lo) / 4 + 1, 4);
    patch_text();
    for (uint32_t a = stub_lo; a + 8 <= stub_hi; a += 8) { wr32(a, 0x03E00008u); wr32(a + 4, 0); } /* jr ra; nop */
    { uc_hook h1, h2, h3, h4;
      uc_hook_add(uc, &h1, UC_HOOK_CODE, hook_stub, 0, stub_lo, stub_hi - 1);
      uc_hook_add(uc, &h2, UC_HOOK_BLOCK, hook_block, 0, 1, 0);
      if (0) {
          uint32_t nw = (text_hi - text_lo) / 4, cnt = 0; memop = calloc(nw, 4);
          for (uint32_t i = 0; i < nw; i++) { uint32_t w = rd32(text_lo + i * 4), op = w >> 26;
              int ld = (op >= 0x20 && op <= 0x26) || op == 0x31 || op == 0x30, st = (op >= 0x28 && op <= 0x2B) || op == 0x2E || op == 0x39 || op == 0x38;
              if (ld || st) { memop[i] = 0x80000000u | (st ? 0x40000000u : 0) | (((w >> 21) & 31) << 16) | (w & 0xFFFFu); cnt++; } }
          printf("memops %u\n", cnt);
          uc_hook_add(uc, &h3, UC_HOOK_CODE, hook_memop, 0, text_lo, text_hi - 1); }
      if (getenv("BENCH_IOW")) { uc_hook h7, h8; uint32_t f1, f2; sscanf(getenv("BENCH_IOW"), "%x,%x,%x,%x", &iow_addr, &iow_gcpu, &f1, &f2);
          uc_hook_add(uc, &h7, UC_HOOK_CODE, hook_iow, 0, f1, f1); uc_hook_add(uc, &h8, UC_HOOK_CODE, hook_iow, 0, f2, f2); }
      if (getenv("BENCH_HIST")) { uc_hook h9; uint32_t fa; char *q = getenv("BENCH_HIST"); while (q && *q) { sscanf(q, "%x", &fa);
          uc_hook_add(uc, &h9, UC_HOOK_CODE, hook_hist, 0, fa, fa); q = strchr(q, ','); if (q) q++; } atexit(hist_report); }
      if (getenv("BENCH_TRACEFILE")) { trace_f = fopen(getenv("BENCH_TRACEFILE"), "wb"); atexit(trace_flush); }
      if (getenv("BENCH_WATCH")) sscanf(getenv("BENCH_WATCH"), "%x", &watch_addr);
      if (getenv("BENCH_IRQ")) { uc_hook h6; uint32_t ia; sscanf(getenv("BENCH_IRQ"), "%x,%x,%x,%x", &ia, &irq_if, &irq_ie, &irq_cur);
          uc_hook_add(uc, &h6, UC_HOOK_CODE, hook_irq, 0, ia, ia); atexit(irq_report); }
      if (getenv("BENCH_TRACE")) { uc_hook h5; trace_left = atol(getenv("BENCH_TRACE")); uc_hook_add(uc, &h5, UC_HOOK_CODE, hook_trace, 0, 1, 0); }
      uc_hook_add(uc, &h4, UC_HOOK_CODE, hook_exit, 0, EXIT_MAGIC, EXIT_MAGIC); }
    { uint32_t st; uc_reg_read(uc, UC_MIPS_REG_CP0_STATUS, &st); st |= 1u << 29; uc_reg_write(uc, UC_MIPS_REG_CP0_STATUS, &st); }
    /* crt0 entry: a0 = arg length, a1 = argp ("ms0:/PSP/GAME/BENCH/EBOOT.PBP") */
    { const char *arg = "ms0:/PSP/GAME/BENCH/EBOOT.PBP"; uint32_t sp = 0x0BFF0000u, ap = sp + 0x100;
      memcpy(gptr(ap), arg, strlen(arg) + 1);
      setreg(UC_MIPS_REG_A0, (uint32_t)strlen(arg) + 1); setreg(UC_MIPS_REG_A1, ap); setreg(UC_MIPS_REG_SP, sp); setreg(UC_MIPS_REG_RA, EXIT_MAGIC);
      setreg(UC_MIPS_REG_GP, 0); }
    uc_err e = uc_emu_start(uc, entry, 0xFFFFFFFFull, 0, 0);
    if (!e && restart_with_dcache) {
        uint32_t nw = (text_hi - text_lo) / 4, cnt = 0; uc_hook h3; memop = calloc(nw, 4);
        for (uint32_t i = 0; i < nw; i++) { uint32_t w = rd32(text_lo + i * 4), op = w >> 26;
            int ld = (op >= 0x20 && op <= 0x26) || op == 0x31 || op == 0x30, st = (op >= 0x28 && op <= 0x2B) || op == 0x2E || op == 0x39 || op == 0x38;
            if (ld || st) { memop[i] = 0x80000000u | (st ? 0x40000000u : 0) | (((w >> 21) & 31) << 16) | (w & 0xFFFFu); cnt++; } }
        printf("memops %u, data cache model on\n", cnt); fflush(stdout);
        uc_hook_add(uc, &h3, UC_HOOK_CODE, hook_memop, 0, text_lo, text_hi - 1);
        restart_with_dcache = 0;
        e = uc_emu_start(uc, reg(UC_MIPS_REG_PC), 0xFFFFFFFFull, 0, 0);
    }
    uint32_t pc = reg(UC_MIPS_REG_PC);
    printf("STOP err=%d (%s) pc=%08x insns=%llu frame=%u\n", e, uc_strerror(e), pc, (unsigned long long)insns, cur_frame());
    if (e) { int si = sym_index_floor(pc); printf("  in %s ra=%08x\n", si >= 0 ? syms[si].name : "?", reg(UC_MIPS_REG_RA)); }
    if (bench_started && cur_frame() < mark_frame + (uint32_t)bench_frames) { report_window("BENCH_PARTIAL"); write_profile(); }
    return 0;
}

/* layopt: choose a function order for the PSP I-cache (16 KB, 2-way, 64 B
   lines, the pspbench model) from block traces recorded by pspbench
   (BENCH_TRACEFILE: uint32 pairs addr,size).

   usage: layopt SYMS OUT_ORDER TRACE...
   Prints the simulated I-misses of the original layout and of each candidate
   order, and writes the best order (function names, one per line) to
   OUT_ORDER. Listed functions go first in that order; every other text
   symbol follows in its original order. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

typedef struct { uint32_t addr, size; char name[96]; } Fn;
static Fn *fn; static int nfn;
typedef struct { uint32_t *fid, *off, *sz; size_t n; } Trace;
static Trace tr[4]; static int ntr;

static int fn_at(uint32_t a) {
    int lo = 0, hi = nfn - 1;
    if (a < fn[0].addr) return -1;
    while (lo < hi) { int m = (lo + hi + 1) / 2; if (fn[m].addr <= a) lo = m; else hi = m - 1; }
    return a < fn[lo].addr + fn[lo].size ? lo : -1;
}

static uint32_t tag[128][2]; static uint8_t valid[128][2], lru[128];
static int access_line(uint32_t line) {
    uint32_t set = line & 127u, t = line >> 7;
    if (valid[set][0] && tag[set][0] == t) { lru[set] = 1; return 0; }
    if (valid[set][1] && tag[set][1] == t) { lru[set] = 0; return 0; }
    int w = lru[set]; valid[set][w] = 1; tag[set][w] = t; lru[set] = (uint8_t)(w ^ 1); return 1;
}
static uint64_t simulate(const uint32_t *base, const Trace *t) {
    memset(valid, 0, sizeof valid); memset(lru, 0, sizeof lru);
    uint64_t miss = 0;
    for (size_t i = 0; i < t->n; i++) {
        uint32_t a = base[t->fid[i]] + t->off[i], l0 = a >> 6, l1 = (a + t->sz[i] - 1u) >> 6;
        for (uint32_t l = l0; l <= l1; l++) miss += access_line(l);
    }
    return miss;
}
/* Bases for an order: listed functions first from the text start, then the
   rest in original order. Alignment: each function keeps its original
   address mod ALIGN. */
#define ALIGN 8u
static void layout(const int *order, int n, uint32_t *base) {
    char *placed = calloc(nfn, 1); uint32_t at = fn[0].addr;
    for (int i = 0; i < n; i++) { int f = order[i]; at = (at + ALIGN - 1) & ~(ALIGN - 1); base[f] = at; at += fn[f].size; placed[f] = 1; }
    for (int f = 0; f < nfn; f++) if (!placed[f]) { at = (at + ALIGN - 1) & ~(ALIGN - 1); base[f] = at; at += fn[f].size; }
    free(placed);
}

typedef struct { uint32_t a, b; uint64_t w; } Edge;
static int edge_cmp(const void *x, const void *y) { const Edge *p = x, *q = y; return p->w < q->w ? 1 : p->w > q->w ? -1 : 0; }
static uint64_t *heat; /* executed blocks per function */
static double *dens;
static int dens_cmp(const void *x, const void *y) { double a = dens[*(const int *)x], b = dens[*(const int *)y]; return a < b ? 1 : a > b ? -1 : 0; }

int main(int argc, char **argv) {
    if (argc < 4) { fprintf(stderr, "usage: layopt SYMS OUT_ORDER TRACE...\n"); return 1; }
    FILE *f = fopen(argv[1], "r"); char line[512]; int cap = 1 << 16;
    fn = malloc(sizeof(Fn) * cap);
    uint32_t *all = malloc(4 * (1 << 18)); int nall = 0; /* every symbol address, for sizes */
    while (fgets(line, sizeof line, f)) {
        unsigned a; char t; char nm[400];
        if (sscanf(line, "%x %c %399s", &a, &t, nm) != 3) continue;
        if (nall < (1 << 18)) all[nall++] = a;
        if (t != 't' && t != 'T') continue;
        if (nfn == cap) { cap *= 2; fn = realloc(fn, sizeof(Fn) * cap); }
        fn[nfn].addr = a; strncpy(fn[nfn].name, nm, 95); fn[nfn].name[95] = 0; nfn++;
    }
    fclose(f);
    /* sizes: to the next symbol of any kind at a higher address */
    for (int i = 0; i < nfn; i++) {
        uint32_t nx = 0xFFFFFFFFu;
        if (i + 1 < nfn) nx = fn[i + 1].addr;
        fn[i].size = nx == 0xFFFFFFFFu ? 64u : nx - fn[i].addr;
        if (!fn[i].size) fn[i].size = 4;
    }
    (void)all;
    heat = calloc(nfn, 8);
    for (int k = 3; k < argc && ntr < 4; k++) {
        FILE *t = fopen(argv[k], "rb"); fseek(t, 0, SEEK_END); size_t bytes = ftell(t); fseek(t, 0, SEEK_SET);
        size_t n = bytes / 8; uint32_t *raw = malloc(bytes); if (fread(raw, 8, n, t) != n) return 2; fclose(t);
        Trace *T = &tr[ntr++]; T->fid = malloc(4 * n); T->off = malloc(4 * n); T->sz = malloc(4 * n); T->n = 0;
        for (size_t i = 0; i < n; i++) { int id = fn_at(raw[2 * i]); if (id < 0) continue;
            T->fid[T->n] = id; T->off[T->n] = raw[2 * i] - fn[id].addr; T->sz[T->n] = raw[2 * i + 1]; heat[id]++; T->n++; }
        free(raw);
        fprintf(stderr, "trace %s: %zu blocks\n", argv[k], T->n);
    }
    uint32_t *base = malloc(4 * nfn);
    for (int i = 0; i < nfn; i++) base[i] = fn[i].addr;
    uint64_t orig[4], best_tot = 0; for (int k = 0; k < ntr; k++) { orig[k] = simulate(base, &tr[k]); best_tot += orig[k]; }
    printf("original:"); for (int k = 0; k < ntr; k++) printf(" %llu", (unsigned long long)orig[k]); printf(" total %llu\n", (unsigned long long)best_tot);
    /* hot set */
    int *hot = malloc(4 * nfn), nh = 0;
    for (int i = 0; i < nfn; i++) if (heat[i]) hot[nh++] = i;
    dens = calloc(nfn, sizeof(double));
    for (int i = 0; i < nfn; i++) dens[i] = (double)heat[i] / fn[i].size;
    /* edges between consecutive blocks of different functions */
    size_t ecap = 1 << 20, ne = 0; Edge *E = malloc(sizeof(Edge) * ecap);
    { /* hash of pair -> index */
      size_t hs = 1 << 22; int64_t *ht = malloc(8 * hs); memset(ht, -1, 8 * hs);
      for (int k = 0; k < ntr; k++) for (size_t i = 1; i < tr[k].n; i++) {
          uint32_t a = tr[k].fid[i - 1], b = tr[k].fid[i]; if (a == b) continue; if (a > b) { uint32_t s = a; a = b; b = s; }
          uint64_t key = ((uint64_t)a << 32) | b; size_t h = (key * 0x9E3779B97F4A7C15ull) >> 42;
          while (ht[h] >= 0 && (E[ht[h]].a != a || E[ht[h]].b != b)) h = (h + 1) & (hs - 1);
          if (ht[h] < 0) { if (ne == ecap) { ecap *= 2; E = realloc(E, sizeof(Edge) * ecap); } E[ne].a = a; E[ne].b = b; E[ne].w = 0; ht[h] = (int64_t)ne++; }
          E[ht[h]].w++; }
      free(ht); }
    qsort(E, ne, sizeof(Edge), edge_cmp);
    fprintf(stderr, "hot functions %d, edges %zu\n", nh, ne);
    int *best = malloc(4 * nfn), nbest = 0;
    /* candidate A: Pettis-Hansen chains (both orientations tried), chains by density */
    for (int variant = 0; variant < 3; variant++) {
        int *head = malloc(4 * nfn), *next = malloc(4 * nfn), *tail = malloc(4 * nfn), *chain = malloc(4 * nfn);
        for (int i = 0; i < nfn; i++) { head[i] = i; next[i] = -1; tail[i] = i; chain[i] = i; }
        size_t lim = variant == 0 ? ne : variant == 1 ? ne / 4 : ne / 16;
        for (size_t e = 0; e < lim; e++) {
            int ca = chain[E[e].a], cb = chain[E[e].b]; if (ca == cb) continue;
            /* append cb's list after ca's */
            next[tail[ca]] = head[cb]; tail[ca] = tail[cb];
            for (int x = head[cb]; x >= 0; x = next[x]) chain[x] = ca;
        }
        /* chains of hot functions, ordered by chain density */
        double *cd = calloc(nfn, sizeof(double)); uint64_t *ch = calloc(nfn, 8), *cs = calloc(nfn, 8);
        for (int i = 0; i < nh; i++) { int c = chain[hot[i]]; ch[c] += heat[hot[i]]; cs[c] += fn[hot[i]].size; }
        int *cl = malloc(4 * nfn), nc = 0;
        for (int i = 0; i < nh; i++) { int c = chain[hot[i]]; if (head[c] == hot[i] || (c == hot[i])) {} }
        char *seen = calloc(nfn, 1);
        for (int i = 0; i < nh; i++) { int c = chain[hot[i]]; if (!seen[c]) { seen[c] = 1; cl[nc++] = c; cd[c] = (double)ch[c] / (cs[c] ? cs[c] : 1); } }
        double *sv = dens; dens = cd; qsort(cl, nc, 4, dens_cmp); dens = sv;
        int *order = malloc(4 * nfn), no = 0;
        for (int i = 0; i < nc; i++) for (int x = head[cl[i]]; x >= 0; x = next[x]) if (heat[x]) order[no++] = x;
        layout(order, no, base);
        uint64_t tot = 0; printf("pettis-hansen v%d:", variant);
        for (int k = 0; k < ntr; k++) { uint64_t m = simulate(base, &tr[k]); tot += m; printf(" %llu", (unsigned long long)m); }
        printf(" total %llu\n", (unsigned long long)tot);
        if (tot < best_tot) { best_tot = tot; memcpy(best, order, 4 * no); nbest = no; }
        free(head); free(next); free(tail); free(chain); free(cd); free(ch); free(cs); free(cl); free(seen); free(order);
    }
    /* candidate B: hot functions by density */
    { int *order = malloc(4 * nh); memcpy(order, hot, 4 * nh); qsort(order, nh, 4, dens_cmp);
      layout(order, nh, base); uint64_t tot = 0; printf("density:");
      for (int k = 0; k < ntr; k++) { uint64_t m = simulate(base, &tr[k]); tot += m; printf(" %llu", (unsigned long long)m); }
      printf(" total %llu\n", (unsigned long long)tot);
      if (tot < best_tot) { best_tot = tot; memcpy(best, order, 4 * nh); nbest = nh; } free(order); }
    /* local search on the best: try swapping adjacent pairs of hot functions */
    if (nbest) {
        int improved = 1, rounds = 0;
        while (improved && rounds < 3) { improved = 0; rounds++;
            for (int i = 0; i + 1 < nbest && i < 600; i++) {
                int s = best[i]; best[i] = best[i + 1]; best[i + 1] = s;
                layout(best, nbest, base); uint64_t tot = 0; for (int k = 0; k < ntr; k++) tot += simulate(base, &tr[k]);
                if (tot < best_tot) { best_tot = tot; improved = 1; } else { s = best[i]; best[i] = best[i + 1]; best[i + 1] = s; }
            }
            printf("local search round %d: total %llu\n", rounds, (unsigned long long)best_tot); fflush(stdout); }
    }
    printf("best total %llu (%d listed)\n", (unsigned long long)best_tot, nbest);
    FILE *o = fopen(argv[2], "w"); for (int i = 0; i < nbest; i++) fprintf(o, "%s\n", fn[best[i]].name); fclose(o);
    return 0;
}

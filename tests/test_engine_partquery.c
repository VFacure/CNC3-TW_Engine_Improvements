/* PartitionPrefetch (src/partquery.c), differential test on the real engine code.
   The engine's per-cell range-query routine 0x98E360 runs in place in the engine-image host on
   synthetic cells laid out as the engine reads them: nodes {+4 entry, +0x14 next}, entries that are
   real Object partition interfaces (vtable 0xAAB244: geometry getter 0x72D8FC, object getter 0x72D907),
   positions behind entry+4, geometry radii at entry+0xA8+0x10/+0x14, the engine's four distance
   functions (table 0xBC6194) and its filter-chain walker 0x98A92E. Only the result push_back
   (0x98B6E9) is replaced by a recorder, and the filters' allow() is a recorder too.
   Every scenario (5 query modes, with and without filters, NaN positions, lists of 0..20000 nodes,
   several cells in a row, the non-main-thread path) records the full sequence of filter calls and
   inserts (object, distance bits); the sequences with the patch must equal those without it.
   Also times a cache-cold walk over 60000 scattered objects before and after. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine_image.h"
#include "twe.h"

void twe_log(const char *fmt, ...) { (void)fmt; }
DWORD twe_main_tid;

static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

#define OBJ_VTBL TWE_S_PQ_OBJ_VTBL
#define CELL_FN  TWE_S_PQ_CELL_FN
#define DIST_TAB TWE_S_PQ_DIST_TAB
#define GEO      TWE_S_PQ_GEOM_OFF   /* entry -> geometry: TW +0xA8, KW +0xB4 */

/* Event log: kind 1 = filter(filter, obj), kind 2 = insert(obj, dist bits). */
typedef struct { uint32_t kind, a, b; } Ev;
static Ev *evs; static unsigned nev, capev;
static int record = 1;
static void ev(uint32_t k, uint32_t a, uint32_t b) {
    if (!record) return;
    if (nev == capev) { capev = capev ? capev * 2 : 4096; evs = realloc(evs, capev * sizeof *evs); }
    evs[nev++] = (Ev){ k, a, b };
}
__attribute__((used)) void __cdecl rec_insert(uintptr_t result, uint32_t obj, uint32_t dist) { (void)result; ev(2, obj, dist); }
__attribute__((used)) int __cdecl rec_filter(uintptr_t filter, uint32_t obj) {
    ev(1, (uint32_t)filter, obj);
    return ((obj >> 4) * 2654435761u >> 28) % 5 != 0;   /* rejects about one object in five */
}
__attribute__((naked)) static void stub_insert(void) {      /* thiscall(result; obj, dist) ret 8 */
    __asm__ volatile("pushl 8(%esp)\n\tpushl 8(%esp)\n\tpushl %ecx\n\tcall _rec_insert\n\taddl $12, %esp\n\tret $8");
}
__attribute__((naked)) static void stub_allow(void) {       /* thiscall(filter; obj) ret 4, al */
    __asm__ volatile("pushl 4(%esp)\n\tpushl %ecx\n\tcall _rec_filter\n\taddl $8, %esp\n\tret $4");
}
static void put_jmp(uintptr_t at, void *to) { uint8_t *p = (uint8_t *)at; p[0] = 0xE9; *(int32_t *)(p + 1) = (int32_t)((uintptr_t)to - (at + 5)); }

static unsigned rng;
static unsigned rnd(void) { rng = rng * 1103515245u + 12345u; return rng >> 8; }
static float frnd(float lo, float hi) { return lo + (hi - lo) * (float)(rnd() & 0xFFFF) / 65535.0f; }

/* Arenas: objects 4 KB apart, nodes and positions in their own areas, all in shuffled order so
   that consecutive nodes are far apart in memory (as in the game's heap). */
enum { MAXO = 65536, OBJ_STRIDE = 4096, NODE_STRIDE = 64, POS_STRIDE = 256 };
static uint8_t *obj_arena, *node_arena, *pos_arena;
static unsigned *perm_o, *perm_n, *perm_p;
static void shuffle(unsigned *p, unsigned n) { for (unsigned i = 0; i < n; i++) p[i] = i; for (unsigned i = n - 1; i > 0; i--) { unsigned j = rnd() % (i + 1), t = p[i]; p[i] = p[j]; p[j] = t; } }

/* Builds a list of n nodes in `cell` (cell = {count, head}); returns the head. */
static uintptr_t build_list(uint32_t *cell, unsigned n, unsigned first, int with_nan) {
    uintptr_t head = 0, prev = 0;
    for (unsigned i = 0; i < n; i++) {
        unsigned k = first + i;
        uint8_t *obj = obj_arena + (size_t)perm_o[k] * OBJ_STRIDE;
        uint8_t *node = node_arena + (size_t)perm_n[k] * NODE_STRIDE;
        float *pos = (float *)(pos_arena + (size_t)perm_p[k] * POS_STRIDE);
        memset(obj, 0, 0x140); memset(node, 0, 0x20);
        uintptr_t entry = (uintptr_t)obj + 0x6C;
        *(uint32_t *)entry = OBJ_VTBL;
        *(uintptr_t *)(entry + 4) = (uintptr_t)pos;
        pos[0] = frnd(-500, 1500); pos[1] = frnd(-500, 1500); pos[2] = frnd(0, 60);
        if (with_nan && rnd() % 23 == 0) { uint32_t q = 0x7FC00000u; memcpy(&pos[rnd() % 2], &q, 4); }
        *(float *)(entry + GEO + 0x10) = frnd(0, 40);
        *(float *)(entry + GEO + 0x14) = frnd(0, 40);
        *(float *)(entry + GEO + 0x20) = frnd(0, 10);
        *(uintptr_t *)(node + 4) = entry;
        if (prev) *(uintptr_t *)(prev + 0x14) = (uintptr_t)node; else head = (uintptr_t)node;
        prev = (uintptr_t)node;
    }
    cell[0] = 0;                       /* no objects below: 0x98E360 returns after the list */
    cell[1] = (uint32_t)head;
    return head;
}

/* Query struct as 0x98E360 reads it (esi = [ebp+0x30]). */
typedef struct { uintptr_t center; float maxd; float extra; uintptr_t box; uint32_t pad; uintptr_t dist; uintptr_t filter; uint32_t pad2[4]; } Query;
typedef struct { uintptr_t vtbl, next; } Filter;
static uintptr_t filter_vtbl[4];
static Filter filters[2];
static float center[3], box[6];
static uint8_t result_obj[64];

typedef void (__attribute__((thiscall)) *CellFn)(void *self, void *result, uint32_t *cell, int stride, int x0, int y0, int x1, int y1, int ox, int oy, int size, Query *q);
static void run_cell(uint32_t *cell, Query *q) {
    static uint8_t self[0x200];
    ((CellFn)(uintptr_t)CELL_FN)(self, result_obj, cell, 0, 0, 0, 0, 0, 0, 0, 1, q);
}

typedef struct { int mode; int boxq; int filt; unsigned n; int nan; unsigned seed; } Scn;
static const Scn scn[] = {
    { 1, 0, 0, 0, 0, 1 }, { 1, 0, 0, 1, 0, 2 }, { 1, 0, 1, 2, 0, 3 }, { 3, 0, 1, 3, 0, 4 }, { 0, 0, 0, 7, 0, 5 },
    { 2, 0, 1, 8, 0, 6 }, { 1, 0, 1, 9, 1, 7 }, { 3, 0, 0, 17, 1, 8 }, { 0, 1, 1, 33, 1, 9 }, { 0, 1, 0, 1000, 0, 10 },
    { 1, 0, 1, 1000, 1, 11 }, { 2, 0, 0, 1000, 0, 12 }, { 3, 0, 1, 20000, 1, 13 }, { 0, 0, 1, 20000, 0, 14 }, { 0, 1, 1, 20000, 1, 15 },
};
enum { NSC = sizeof scn / sizeof *scn };

/* Runs one scenario: three cells in a row (n, n/3, 5 nodes), two queries each. */
static void scenario(const Scn *s) {
    rng = s->seed * 7919u;
    static uint32_t cells[3][2];
    build_list(cells[0], s->n, 0, s->nan);
    build_list(cells[1], s->n / 3, s->n, s->nan);
    build_list(cells[2], 5, s->n + s->n / 3, s->nan);
    center[0] = frnd(0, 1000); center[1] = frnd(0, 1000); center[2] = frnd(0, 30);
    box[0] = frnd(0, 400); box[1] = frnd(0, 400); box[2] = 0; box[3] = box[0] + frnd(50, 900); box[4] = box[1] + frnd(50, 900); box[5] = 100;
    Query q; memset(&q, 0, sizeof q);
    q.center = s->boxq ? 0 : (uintptr_t)center;
    q.box = (uintptr_t)box;
    q.dist = *(uintptr_t *)(DIST_TAB + 4u * (unsigned)s->mode);
    q.filter = s->filt ? (uintptr_t)&filters[0] : 0;
    for (int r = 0; r < 2; r++) {
        q.maxd = r ? 1e30f : frnd(100, 300) * frnd(100, 300);
        q.extra = frnd(0, 25);
        for (int c = 0; c < 3; c++) run_cell(cells[c], &q);
    }
}

static void flush_cache(void) {
    static uint8_t *junk; if (!junk) junk = malloc(64u << 20);
    for (size_t i = 0; i < (64u << 20); i += 64) junk[i]++;
}
/* Best of 5 cache-cold walks of the same list; *first = the first walk (no remembered addresses). */
static double time_walk(int mode, int filt, double *first) {
    static uint32_t cell[2];
    rng = 4242; build_list(cell, 60000, 0, 0);
    Query q; memset(&q, 0, sizeof q);
    center[0] = 500; center[1] = 500; center[2] = 0;
    q.center = (uintptr_t)center; q.maxd = 200.0f * 200.0f; q.extra = 5;
    q.dist = *(uintptr_t *)(DIST_TAB + 4u * (unsigned)mode); q.filter = filt ? (uintptr_t)&filters[0] : 0;
    LARGE_INTEGER f, t0, t1; QueryPerformanceFrequency(&f);
    double best = 1e30; record = 0;
    for (int r = 0; r < 5; r++) {
        flush_cache();
        QueryPerformanceCounter(&t0); run_cell(cell, &q); QueryPerformanceCounter(&t1);
        double ns = (double)(t1.QuadPart - t0.QuadPart) * 1e9 / (double)f.QuadPart / 60000.0;
        if (r == 0 && first) *first = ns;
        if (ns < best) best = ns;
    }
    record = 1;
    return best;
}

/* Game-like layout: 2000 cells of 30 objects, every cell walked once per query (best of 5 cache-cold
   queries; *first = the first query). */
static double time_cells(int mode, double *first) {
    enum { NC = 2000, PER = 30 };
    static uint32_t cells[NC][2];
    rng = 4343;
    for (int c = 0; c < NC; c++) build_list(cells[c], PER, (unsigned)c * PER, 0);
    Query q; memset(&q, 0, sizeof q);
    center[0] = 500; center[1] = 500; center[2] = 0;
    q.center = (uintptr_t)center; q.maxd = 200.0f * 200.0f; q.extra = 5;
    q.dist = *(uintptr_t *)(DIST_TAB + 4u * (unsigned)mode); q.filter = (uintptr_t)&filters[0];
    LARGE_INTEGER f, t0, t1; QueryPerformanceFrequency(&f);
    double best = 1e30; record = 0;
    for (int r = 0; r < 5; r++) {
        flush_cache();
        QueryPerformanceCounter(&t0); for (int c = 0; c < NC; c++) run_cell(cells[c], &q); QueryPerformanceCounter(&t1);
        double ns = (double)(t1.QuadPart - t0.QuadPart) * 1e9 / (double)f.QuadPart / (NC * PER);
        if (r == 0 && first) *first = ns;
        if (ns < best) best = ns;
    }
    record = 1;
    return best;
}

static LONG CALLBACK on_fault(EXCEPTION_POINTERS *e) {
    printf("exception %08lx at eip %08lx, info %08lx %08lx\n", e->ExceptionRecord->ExceptionCode, e->ContextRecord->Eip,
           (unsigned long)e->ExceptionRecord->ExceptionInformation[0], (unsigned long)e->ExceptionRecord->ExceptionInformation[1]);
    return EXCEPTION_CONTINUE_SEARCH;
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    AddVectoredExceptionHandler(1, on_fault);
    int rc = ei_child(); if (rc >= 0) return rc;
    const char *path = ei_default_path();
    uint8_t *img = ei_load(path);
    if (!img) { FILE *f = fopen(path, "rb"); if (f) { fclose(f); return 1; } return 0; }
    twe_main_tid = GetCurrentThreadId();
    put_jmp(TWE_S_PQ_PUSH_FN, (void *)stub_insert);
    filter_vtbl[1] = (uintptr_t)stub_allow;
    filters[0].vtbl = (uintptr_t)filter_vtbl; filters[0].next = (uintptr_t)&filters[1];
    filters[1].vtbl = (uintptr_t)filter_vtbl; filters[1].next = 0;

    obj_arena = VirtualAlloc(NULL, (size_t)MAXO * OBJ_STRIDE, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    node_arena = VirtualAlloc(NULL, (size_t)MAXO * NODE_STRIDE, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    pos_arena = VirtualAlloc(NULL, (size_t)MAXO * POS_STRIDE, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    perm_o = malloc(MAXO * sizeof *perm_o); perm_n = malloc(MAXO * sizeof *perm_n); perm_p = malloc(MAXO * sizeof *perm_p);
    if (!obj_arena || !node_arena || !pos_arena) { printf("FAIL arenas\n"); return 1; }
    rng = 77; shuffle(perm_o, MAXO); shuffle(perm_n, MAXO); shuffle(perm_p, MAXO);

    /* Reference run on the unpatched engine code. */
    Ev *ref[NSC]; unsigned nref[NSC];
    for (int i = 0; i < NSC; i++) { nev = 0; scenario(&scn[i]); ref[i] = malloc((nev + 1) * sizeof *evs); memcpy(ref[i], evs, nev * sizeof *evs); nref[i] = nev; }
    double t_orig[2] = { time_walk(1, 1, NULL), time_walk(3, 0, NULL) };
    double c_orig[2] = { time_cells(1, NULL), time_cells(3, NULL) };

    twe_exe_kind = TWE_EXE_GAME;
    CHECK(twe_partquery_install() == 1, "install on the " TWE_GAME_SHORT " image");
    CHECK(twe_partquery_install() == 0, "second install refused");
    CHECK(*(uint8_t *)TWE_S_PQ_HEAD_AT == 0xE9 && *(uint16_t *)TWE_S_PQ_FIRST_JMP == 0x00EB, "loop head jumps to the helper; first iteration enters at the head");

    unsigned long long st0, rs0; twe_partquery_stats(&st0, &rs0);
    unsigned total = 0;
    for (int i = 0; i < NSC; i++) {
        nev = 0; scenario(&scn[i]); total += nev;
        int same = nev == nref[i] && !memcmp(evs, ref[i], nev * sizeof *evs);
        CHECK(same, "scenario %2d (mode %d%s%s, %5u nodes%s): %u filter/insert calls identical", i, scn[i].mode, scn[i].boxq ? " box" : "",
              scn[i].filt ? ", 2 filters" : "", scn[i].n, scn[i].nan ? ", NaN positions" : "", nev);
    }
    unsigned long long st1, rs1; twe_partquery_stats(&st1, &rs1);
    CHECK(st1 > st0 && rs1 > rs0, "helper ran (%llu steps, %llu list starts)", st1 - st0, rs1 - rs0);
    CHECK(total > 10000, "scenarios produced %u events", total);

    /* Other threads take the one-node path: same results. */
    twe_main_tid = 0;
    { int i = 12; nev = 0; scenario(&scn[i]);
      CHECK(nev == nref[i] && !memcmp(evs, ref[i], nev * sizeof *evs), "non-main thread: scenario %d identical", i); }
    twe_main_tid = GetCurrentThreadId();

    double f0, f1, t_new[2] = { time_walk(1, 1, &f0), time_walk(3, 0, &f1) };
    printf("INFO cache-cold walk of 60000 scattered objects, ns per node: mode 1 + filters %.1f -> %.1f (first walk %.1f); mode 3 %.1f -> %.1f (first walk %.1f)\n",
           t_orig[0], t_new[0], f0, t_orig[1], t_new[1], f1);
    double g0, g1, c_new[2] = { time_cells(1, &g0), time_cells(3, &g1) };
    printf("INFO 2000 cells x 30 scattered objects, ns per node: mode 1 + filters %.1f -> %.1f (first query %.1f); mode 3 %.1f -> %.1f (first query %.1f)\n",
           c_orig[0], c_new[0], g0, c_orig[1], c_new[1], g1);
    CHECK(t_new[0] < t_orig[0] && t_new[1] < t_orig[1] && c_new[0] < c_orig[0] && c_new[1] < c_orig[1], "prefetching walk is faster");
    printf(failures ? "FAILED (%d)\n" : "ALL PASSED\n", failures);
    return failures != 0;
}

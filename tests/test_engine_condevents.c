/* FastConditionEvents (src/condevents.c), differential test on the real engine code.
   Runs the engine's own model-condition event scan 0x60E5E3 in place (engine-image host) on synthetic
   event tables, with the three functions it calls (event-parameter constructor 0x4B7616, fire 0x60676A,
   destructor 0x4B764F) redirected to recorders. Then installs the replacement and repeats the same
   scenarios. The full sequence of calls (which function, this, entry, object, parameter contents) and the
   final memory must be identical. Scenarios include handlers that change the old condition set, edit
   later entries, append entries (the table end moves) and cut the table short while the scan runs.
   Also checks register preservation (ebx esi edi ebp, xmm0-7) and times both versions. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine_image.h"
#include "twe.h"

void twe_log(const char *fmt, ...) { (void)fmt; }
DWORD twe_main_tid;
int twe_condevents_install(void);
int twe_bitsets_install(void);
void twe_condevents_stats(unsigned long long *calls, unsigned long long *entries, unsigned long long *fired);

static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static unsigned rng;
static uint32_t rnd(void) { rng = rng * 1103515245u + 12345u; uint32_t a = rng >> 16; rng = rng * 1103515245u + 12345u; return a << 16 | (rng >> 16); }
static uint32_t rword(int density) {
    switch (rnd() % 8) { case 0: case 1: case 2: return 0; case 3: return density ? 0xFFFFFFFFu : 0; case 4: return 1u << (rnd() % 32); default: return density ? rnd() : (rnd() & rnd() & rnd()); }
}

/* The world of one scenario: the script engine object, the table storage, the two masks and the object. */
enum { MAXE = 400, ESZ = 0xB0 };
typedef struct {
    uint8_t self[0x200];
    uint8_t tab[(MAXE + 8) * ESZ];
    uint8_t now[84], obj[0x400];          /* the old set lives in obj+0x290 */
} World;
static World *w;

/* Event log. */
typedef struct { char kind; uint32_t self, entry, obj; uint32_t hash; } Ev;
static Ev *evs; static int nev, capev;
static void log_ev(char k, void *self, void *entry, void *obj, uint32_t hash) {
    if (nev == capev) { capev = capev ? capev * 2 : 4096; evs = realloc(evs, capev * sizeof *evs); }
    evs[nev++] = (Ev){ k, (uint32_t)(uintptr_t)self, (uint32_t)(uintptr_t)entry, (uint32_t)(uintptr_t)obj, hash };
}
static uint32_t fnv(const uint8_t *p, int n) { uint32_t h = 2166136261u; for (int i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u; return h; }

/* Handler behaviour per scenario. */
static int mode;
static void *cur_params; static int bad_params;
__attribute__((thiscall)) static void rec_ctor(void *p) {
    cur_params = p; memset(p, 0x5A, 0x4C); memcpy(p, "PRMS", 4); log_ev('C', p == cur_params ? NULL : p, NULL, NULL, 0);
}
__attribute__((thiscall)) static void rec_dtor(void *p) {
    if (p != cur_params) bad_params++;
    log_ev('D', NULL, NULL, NULL, fnv(p, 0x4C));
}
__attribute__((thiscall)) static void rec_fire(void *self, void *entry, void *obj, void *params) {
    if (params != cur_params) bad_params++;
    log_ev('F', self, entry, obj, fnv(params, 0x4C));
    ((uint8_t *)params)[8] ^= 0x33;       /* the handler writes into its parameters */
    uint8_t *old = (uint8_t *)obj + 0x290;
    uint8_t **endp = (uint8_t **)(w->self + 0x140);
    switch (mode) {
    case 1: old[rnd() % 84] ^= (uint8_t)(1u << (rnd() % 8)); break;                 /* handler changes the object's condition set */
    case 2: { uint8_t *e = (uint8_t *)entry + ESZ * (1 + rnd() % 3);                 /* edits a later entry */
              if (e < *endp) memset(e + 8 + 4 * (rnd() % 21), (int)(rnd() & 0xFF), 4); break; }
    case 3: if (*endp < w->tab + MAXE * ESZ) { memcpy(*endp, entry, ESZ); *endp += ESZ; } break;   /* registers a new event */
    case 4: if (rnd() % 4 == 0) *endp = (uint8_t *)entry + ESZ; break;              /* the table is cut after this entry */
    case 5: memcpy(w->now, old, 84); break;                                          /* unrelated write */
    }
}

typedef void (__attribute__((thiscall)) *Scan)(void *self, void *now, void *before, void *obj);

static void jmp_to(uintptr_t at, void *fn) {
    uint8_t j[5] = { 0xE9 }; int32_t rel = (int32_t)((uintptr_t)fn - (at + 5)); memcpy(j + 1, &rel, 4);
    DWORD old; VirtualProtect((void *)at, 5, PAGE_EXECUTE_READWRITE, &old); memcpy((void *)at, j, 5); VirtualProtect((void *)at, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)at, 5);
}

/* Builds scenario s into *w: table of n entries, masks chosen so that a fair share of entries fire. */
static void build(int s) {
    rng = 7919u * (unsigned)s + 17u;
    memset(w, 0, sizeof *w);
    int n = (int)(rnd() % (s % 10 == 0 ? 3 : MAXE - 8));
    int dense = s & 1;
    for (int i = 0; i < 84; i += 4) { uint32_t a = rword(dense); memcpy(w->now + i, &a, 4); }
    uint8_t *old = w->obj + 0x290;
    for (int i = 0; i < 84; i += 4) { uint32_t a; memcpy(&a, w->now + i, 4); if (rnd() % 3 == 0) a ^= 1u << (rnd() % 32); if (rnd() % 7 == 0) a = rword(dense); memcpy(old + i, &a, 4); }
    for (int e = 0; e < n; e++) {
        uint8_t *t = w->tab + e * ESZ;
        for (int i = 0; i < ESZ; i += 4) { uint32_t a = rnd(); memcpy(t + i, &a, 4); }           /* key and garbage */
        for (int i = 0; i < 84; i += 4) {
            uint32_t m, R, F; memcpy(&m, w->now + i, 4);
            switch (rnd() % 4) {
            case 0: R = m & rnd() & rnd(); F = ~m & rnd() & rnd(); break;                       /* matches now */
            case 1: R = m & rnd(); F = rword(dense); break;
            case 2: R = 0; F = 0; break;
            default: R = rword(dense); F = rword(dense); break;
            }
            memcpy(t + 8 + i, &R, 4); memcpy(t + 0x5C + i, &F, 4);
        }
        if (rnd() % 5 == 0) { memset(t + 8, 0, 84); memset(t + 0x5C, 0, 84); }                 /* matches everything */
    }
    uint8_t *b = w->tab, *en = w->tab + n * ESZ;
    memcpy(w->self + 0x13C, &b, 4); memcpy(w->self + 0x140, &en, 4);
    mode = s % 6;
}

typedef struct { int nev; Ev *ev; uint32_t world_hash; } Run;
static Run run(int s) {
    build(s);
    nev = 0;
    ((Scan)(uintptr_t)TWE_S_CE_SCAN_AT)(w->self, w->now, w->obj + 0x290, w->obj);
    Run r = { nev, malloc((size_t)(nev ? nev : 1) * sizeof(Ev)), fnv((const uint8_t *)w, sizeof *w) };
    memcpy(r.ev, evs, (size_t)nev * sizeof(Ev));
    return r;
}

/* Register preservation: calls the scan with sentinels in ebx esi edi ebp and xmm0-7. */
__attribute__((used)) uint32_t g_regs[4], g_args[4]; __attribute__((used)) uint8_t g_xin[128], g_xout[128];
__attribute__((used)) uintptr_t g_scan_at = TWE_S_CE_SCAN_AT;
__attribute__((naked)) static void regcall(void) {
    __asm__ volatile("pushl %ebp\n\tpushl %ebx\n\tpushl %esi\n\tpushl %edi\n\t"
                     "movdqu _g_xin, %xmm0\n\tmovdqu _g_xin+16, %xmm1\n\tmovdqu _g_xin+32, %xmm2\n\tmovdqu _g_xin+48, %xmm3\n\t"
                     "movdqu _g_xin+64, %xmm4\n\tmovdqu _g_xin+80, %xmm5\n\tmovdqu _g_xin+96, %xmm6\n\tmovdqu _g_xin+112, %xmm7\n\t"
                     "pushl _g_args+12\n\tpushl _g_args+8\n\tpushl _g_args+4\n\tmovl _g_args, %ecx\n\t"
                     "movl $0x11111111, %ebx\n\tmovl $0x22222222, %esi\n\tmovl $0x33333333, %edi\n\tmovl $0x44444444, %ebp\n\t"
                     "movl _g_scan_at, %eax\n\tcall *%eax\n\t"
                     "movl %ebx, _g_regs\n\tmovl %esi, _g_regs+4\n\tmovl %edi, _g_regs+8\n\tmovl %ebp, _g_regs+12\n\t"
                     "movdqu %xmm0, _g_xout\n\tmovdqu %xmm1, _g_xout+16\n\tmovdqu %xmm2, _g_xout+32\n\tmovdqu %xmm3, _g_xout+48\n\t"
                     "movdqu %xmm4, _g_xout+64\n\tmovdqu %xmm5, _g_xout+80\n\tmovdqu %xmm6, _g_xout+96\n\tmovdqu %xmm7, _g_xout+112\n\t"
                     "popl %edi\n\tpopl %esi\n\tpopl %ebx\n\tpopl %ebp\n\tret");
}

/* ns per table entry, no entry firing (the common case: a condition change that no event cares about). */
static double time_scan(void) {
    rng = 4242; memset(w, 0, sizeof *w);
    enum { NE = 300 };
    for (int i = 0; i < 84; i += 4) { uint32_t a = rword(0); memcpy(w->now + i, &a, 4); memcpy(w->obj + 0x290 + i, &a, 4); }
    for (int e = 0; e < NE; e++) {
        uint8_t *t = w->tab + e * ESZ;
        for (int i = 0; i < 84; i += 4) { uint32_t R = rword(0), F = rword(0); memcpy(t + 8 + i, &R, 4); memcpy(t + 0x5C + i, &F, 4); }
    }
    uint8_t *b = w->tab, *en = w->tab + NE * ESZ; memcpy(w->self + 0x13C, &b, 4); memcpy(w->self + 0x140, &en, 4);
    mode = 0; nev = 0;
    LARGE_INTEGER f, t0, t1; QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    for (int r = 0; r < 4000; r++) { ((Scan)(uintptr_t)TWE_S_CE_SCAN_AT)(w->self, w->now, w->obj + 0x290, w->obj); nev = 0; }
    QueryPerformanceCounter(&t1);
    return (double)(t1.QuadPart - t0.QuadPart) * 1e9 / (double)f.QuadPart / (4000.0 * NE);
}

enum { NS = 3000 };
int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    int rc = ei_child(); if (rc >= 0) return rc;
    const char *path = ei_default_path();
    uint8_t *img = ei_load(path);
    if (!img) { FILE *f = fopen(path, "rb"); if (f) { fclose(f); return 1; } return 0; }
    twe_main_tid = GetCurrentThreadId();
    w = VirtualAlloc(NULL, sizeof *w, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    for (int i = 0; i < 128; i++) g_xin[i] = (uint8_t)(0x80 + i);

    jmp_to(TWE_S_CE_P_CTOR, (void *)rec_ctor); jmp_to(TWE_S_CE_P_DTOR, (void *)rec_dtor); jmp_to(TWE_S_CE_FIRE, (void *)rec_fire);

    static Run ref[NS];
    long fired = 0;
    for (int s = 0; s < NS; s++) { ref[s] = run(s); for (int i = 0; i < ref[s].nev; i++) fired += ref[s].ev[i].kind == 'F'; }
    double t_orig = time_scan();
    g_args[0] = (uint32_t)(uintptr_t)w->self; g_args[1] = (uint32_t)(uintptr_t)w->now; g_args[2] = (uint32_t)(uintptr_t)(w->obj + 0x290); g_args[3] = (uint32_t)(uintptr_t)w->obj;
    regcall();
    CHECK(g_regs[0] == 0x11111111 && g_regs[1] == 0x22222222 && g_regs[2] == 0x33333333 && g_regs[3] == 0x44444444, "original keeps ebx esi edi ebp (harness check)");

    twe_exe_kind = TWE_EXE_GAME;
    CHECK(twe_bitsets_install() == 1, "FastBitFlags installed (0.4.0 baseline)");
    double t_bf = time_scan();
    CHECK(twe_condevents_install() == 1, "install on the " TWE_GAME_SHORT " image");
    CHECK(twe_condevents_install() == 0, "second install refused");

    int bad = 0, badmode[6] = { 0 };
    for (int s = 0; s < NS; s++) {
        Run r = run(s);
        if (r.nev != ref[s].nev || memcmp(r.ev, ref[s].ev, (size_t)r.nev * sizeof(Ev)) || r.world_hash != ref[s].world_hash) {
            if (bad++ < 3) printf("  mismatch scenario %d (mode %d): %d vs %d events\n", s, s % 6, ref[s].nev, r.nev);
            badmode[s % 6]++;
        }
        free(r.ev);
    }
    CHECK(!bad, "%d scenarios (%ld events fired; handlers that edit the old set, later entries, append, cut the table): call sequence, arguments, parameters and memory identical", NS, fired);
    CHECK(!bad_params, "parameter buffer: constructed, passed to the handler and destroyed at the same address");
    CHECK(fired > 1000, "the scenarios exercise firing (%ld fires)", fired);

    build(1); mode = 0; regcall();
    CHECK(g_regs[0] == 0x11111111 && g_regs[1] == 0x22222222 && g_regs[2] == 0x33333333 && g_regs[3] == 0x44444444, "replacement keeps ebx esi edi ebp");
    CHECK(!memcmp(g_xin, g_xout, 128), "replacement keeps xmm0-xmm7");

    unsigned long long calls, entries, fires; twe_condevents_stats(&calls, &entries, &fires);
    CHECK(calls == NS + 1 && fires > 0, "stats: %llu calls, %llu entries, %llu fired", calls, entries, fires);
    double t_new = time_scan();
    printf("INFO model-condition event scan, 300 entries, warm cache, ns per entry: original %.2f, original with FastBitFlags %.2f, replacement %.2f\n", t_orig, t_bf, t_new);
    CHECK(t_new < t_bf, "replacement is faster than the FastBitFlags baseline");
    printf(failures ? "FAILED (%d)\n" : "ALL PASSED\n", failures);
    return failures != 0;
}

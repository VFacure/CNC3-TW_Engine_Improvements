/* ParticleBucketScan (src/particlescan.c), differential test on the real engine code.
   The engine's GPUParticleSystemStorageModule function (0x7570B6) and its vertex writer (0x74B434)
   run in place in the engine-image host on synthetic particle data laid out as the engine reads it;
   only the vertex-buffer lock/unlock and the draw helper are stubbed (they touch Direct3D).
   For several scenarios (random systems and particles, particles of nodes not in the list, duplicate
   slots inside one node so write order matters, data changed between sequences), the vertex buffers
   produced by the original loop are recorded, then the same scenarios are replayed with the patch
   installed and the buffers must be byte-identical. Also times a large scene before and after. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine_image.h"
#include "twe.h"

void twe_log(const char *fmt, ...) { (void)fmt; }
DWORD twe_main_tid;

static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

enum { MAXN = 256, CAPW = 64 };
typedef struct { uint8_t raw[0x60]; } Particle;
typedef struct { uintptr_t next; uint32_t pad; uint32_t slot; uint32_t ret; } Node;
typedef struct { uint8_t pad[0xC]; uint16_t cap; uint16_t pad2; } VB;
typedef struct { uintptr_t vb; uint8_t dirty; uint8_t pad[3]; } Slot;
typedef struct { uint8_t raw[0x40]; } Self;
typedef struct { uint8_t raw[0x40]; } Mgr;
typedef struct { uint8_t raw[0x40]; } Sys;

static Self self; static Mgr mgr; static Node head, nodes[MAXN]; static VB vbs[MAXN]; static Slot slots[MAXN];
static uint8_t gobj[0x40];
static uint8_t *buffers[MAXN]; static size_t bufsize;
static Sys *systems; static uintptr_t *sysvec; static Particle *particles; static uintptr_t **pvecs;
enum { STRIDE = 4 };
static int K, S, P, stride = STRIDE;

/* Stub for the VB lock helper 0x4132A4 (thiscall this = lock object; vb, flags; ret 8): [this+4] = buffer. */
__attribute__((used)) void *lock_target(uintptr_t vb) { for (int i = 0; i < MAXN; i++) if ((uintptr_t)&vbs[i] == vb) return buffers[i]; return NULL; }
__attribute__((naked)) static void stub_lock(void) {
    __asm__ volatile("pushl %ecx\n\tpushl 8(%esp)\n\tcall _lock_target\n\taddl $4, %esp\n\tpopl %ecx\n\t"
                     "movl %eax, 4(%ecx)\n\tmovl %ecx, %eax\n\tret $8");
}
static void put_jmp(uintptr_t at, void *to) { uint8_t *p = (uint8_t *)at; p[0] = 0xE9; *(int32_t *)(p + 1) = (int32_t)((uintptr_t)to - (at + 5)); }

static unsigned rng = 12345;
static unsigned rnd(void) { rng = rng * 1103515245u + 12345u; return rng >> 8; }

/* Builds a scene: K nodes in the manager's circular list, S systems with particles spread over the
   nodes, some particles pointing at foreign nodes, slot indices with duplicates. */
static void scene(int k, int s, int p, int dup_every) {
    K = k; S = s; P = p; stride = STRIDE;
    memset(&self, 0, sizeof self); memset(&mgr, 0, sizeof mgr);
    self.raw[0x10] = 1; *(uintptr_t *)(self.raw + 0x14) = (uintptr_t)&mgr; *(int32_t *)(self.raw + 0x28) = stride;
    *(uintptr_t *)(mgr.raw + 0x14) = (uintptr_t)&head;
    uintptr_t prev = (uintptr_t)&head;
    for (int i = 0; i < K; i++) {
        nodes[i].slot = (uint32_t)i; nodes[i].ret = 1000u + (uint32_t)i;
        ((Node *)prev)->next = (uintptr_t)&nodes[i]; prev = (uintptr_t)&nodes[i];
        vbs[i].cap = (uint16_t)(CAPW * stride); slots[i].vb = (uintptr_t)&vbs[i];
    }
    ((Node *)prev)->next = (uintptr_t)&head;
    *(uintptr_t *)(gobj + 0x18) = (uintptr_t)slots; *(uintptr_t *)TWE_S_PS_GLOBAL = (uintptr_t)gobj;
    free(systems); free(sysvec); free(particles); if (pvecs) { for (int i = 0; i < 4096 && pvecs[i]; i++) free(pvecs[i]); free(pvecs); }
    systems = calloc((size_t)S, sizeof *systems); sysvec = calloc((size_t)S, sizeof *sysvec);
    particles = calloc((size_t)P, sizeof *particles); pvecs = calloc(4096, sizeof *pvecs);
    int left = P, used = 0;
    for (int j = 0; j < S; j++) {
        int n = j == S - 1 ? left : (int)(rnd() % (unsigned)(2 * P / S + 1)); if (n > left) n = left; left -= n;
        pvecs[j] = calloc((size_t)n + 1, sizeof(uintptr_t));
        for (int q = 0; q < n; q++) {
            Particle *pp = &particles[used++];
            for (int b = 4; b < 0x54; b += 4) *(float *)(pp->raw + b) = (float)(rnd() % 100000) / 7.0f;
            *(int32_t *)(pp->raw + 0x28) = (int32_t)(rnd() % 50000) - 100;
            int nd = (int)(rnd() % (unsigned)(K + 2));            /* K, K+1: foreign nodes */
            *(uintptr_t *)(pp->raw + 0x54) = nd < K ? (uintptr_t)&nodes[nd] : (uintptr_t)0x1000 + (uintptr_t)nd * 16;
            *(int32_t *)(pp->raw + 0x58) = dup_every && q % dup_every == 0 ? 3 : (int32_t)(rnd() % CAPW);
            pvecs[j][q] = (uintptr_t)pp;
        }
        *(uintptr_t *)(systems[j].raw + 0x18) = (uintptr_t)pvecs[j]; *(uintptr_t *)(systems[j].raw + 0x1C) = (uintptr_t)(pvecs[j] + n);
        sysvec[j] = (uintptr_t)&systems[j];
    }
    *(uintptr_t *)(mgr.raw + 8) = (uintptr_t)sysvec; *(uintptr_t *)(mgr.raw + 0xC) = (uintptr_t)(sysvec + S);
}
/* Moves some particles to other nodes and drops the last system: the index must be rebuilt. */
static void mutate(void) {
    for (int i = 0; i < P; i += 3) *(uintptr_t *)(particles[i].raw + 0x54) = (uintptr_t)&nodes[rnd() % (unsigned)K];
    if (S > 1) *(uintptr_t *)(mgr.raw + 0xC) = (uintptr_t)(sysvec + S - 1);
}

typedef void (__attribute__((thiscall)) *StorageFn)(void *self, int i, uint32_t *a, uint32_t *b);
/* One node sequence as GpuDrawModule::v7 runs it: all slots dirty, i = 0..K-1. */
static void sequence(StorageFn fn) {
    for (int i = 0; i < K; i++) { slots[i].dirty = 1; memset(buffers[i], 0xCD, bufsize); }
    for (int i = 0; i < K; i++) { uint32_t a = 0, b = 0; fn(&self, i, &a, &b); }
}
static uint8_t *snapshot(void) { uint8_t *s = malloc((size_t)K * bufsize); for (int i = 0; i < K; i++) memcpy(s + (size_t)i * bufsize, buffers[i], bufsize); return s; }

static LONG CALLBACK on_fault(EXCEPTION_POINTERS *e) {
    printf("exception %08lx at eip %08lx (esp %08lx), info %08lx %08lx\n", e->ExceptionRecord->ExceptionCode,
           e->ContextRecord->Eip, e->ContextRecord->Esp,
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
    put_jmp(TWE_S_PS_VB_LOCK, (void *)stub_lock);
    *(uint8_t *)TWE_S_PS_VB_UNLOCK = 0xC3;                                        /* VB unlock: ret */
    uint8_t ret4[3] = { 0xC2, 0x04, 0x00 }; memcpy((void *)TWE_S_PS_DRAW_HELPER, ret4, 3);   /* draw helper: ret 4 */
    bufsize = (size_t)CAPW * STRIDE * 0x28 + 64;
    for (int i = 0; i < MAXN; i++) buffers[i] = malloc(bufsize);

    StorageFn orig = (StorageFn)(uintptr_t)TWE_S_PS_STORAGE_FN;
    struct { int k, s, p, dup; unsigned seed; } sc[] = { { 8, 5, 400, 0, 1 }, { 32, 20, 3000, 7, 2 }, { 3, 1, 50, 2, 3 }, { 64, 40, 6000, 0, 4 } };
    enum { NS = sizeof sc / sizeof *sc };
    uint8_t *expect[NS][2];
    for (int i = 0; i < NS; i++) {
        rng = sc[i].seed; scene(sc[i].k, sc[i].s, sc[i].p, sc[i].dup);
        sequence(orig);
        expect[i][0] = snapshot();
        mutate(); sequence(orig); expect[i][1] = snapshot();
    }
    /* Timing, original. */
    rng = 99; scene(200, 60, 20000, 0);
    LARGE_INTEGER f, t0, t1; QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0); for (int r = 0; r < 5; r++) sequence(orig); QueryPerformanceCounter(&t1);
    double ms_orig = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart / 5;
    uint8_t *big = snapshot();

    twe_exe_kind = TWE_EXE_GAME;
    CHECK(twe_particlescan_install() == 1, "install on the " TWE_GAME_SHORT " image");
    CHECK(twe_particlescan_install() == 0, "second install refused");
    int32_t rel = *(int32_t *)(TWE_S_PS_CALL_AT + 1); StorageFn viaseq = (StorageFn)(uintptr_t)(TWE_S_PS_CALL_AT + 5 + rel);
    CHECK((uintptr_t)viaseq != TWE_S_PS_STORAGE_FN, "call site %08x now enters the sequence stub", TWE_S_PS_CALL_AT);
    for (int i = 0; i < NS; i++) {
        rng = sc[i].seed; scene(sc[i].k, sc[i].s, sc[i].p, sc[i].dup); sequence(viaseq);
        uint8_t *got = snapshot(); CHECK(!memcmp(got, expect[i][0], (size_t)K * bufsize), "scenario %d (%d nodes, %d systems, %d particles%s): buffers identical", i, K, S, P, sc[i].dup ? ", duplicate slots" : ""); free(got);
        mutate(); sequence(viaseq);
        got = snapshot(); CHECK(!memcmp(got, expect[i][1], (size_t)K * bufsize), "scenario %d after particles moved and a system removed: identical (index rebuilt)", i); free(got);
    }
    rng = 99; scene(200, 60, 20000, 0);
    QueryPerformanceCounter(&t0); for (int r = 0; r < 5; r++) sequence(viaseq); QueryPerformanceCounter(&t1);
    double ms_new = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart / 5;
    uint8_t *got = snapshot(); CHECK(!memcmp(got, big, (size_t)K * bufsize), "large scene (200 nodes, 20000 particles): identical"); free(got);
    unsigned long long fills, builds; twe_particlescan_stats(&fills, &builds);
    CHECK(builds >= 2 * NS + 5, "index rebuilt once per sequence (%llu builds, %llu fills)", builds, fills);
    printf("INFO large scene, all 200 nodes dirty: original %.2f ms, bucketed %.2f ms per sequence\n", ms_orig, ms_new);
    CHECK(ms_new < ms_orig, "bucketed scan is faster");
    printf(failures ? "FAILED (%d)\n" : "ALL PASSED\n", failures);
    return failures != 0;
}

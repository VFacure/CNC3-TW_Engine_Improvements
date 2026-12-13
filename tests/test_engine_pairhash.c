/* BroadphasePairHash (src/pairhash.c), differential test on the real engine code.
   The engine's own broadphase manager runs in place in the engine-image host: constructed by its constructor
   0x99075C, objects registered by the partition-data constructor 0x98ACD1, updated by 0x9907EA (sweep and prune
   0x98FAF8, then the overlap pass 0x98F8DF that calls the objects back). The objects' owners are fakes with
   the vtable slots the manager calls: boxes (0, 1), contact data (3), id (4), group (5), shouldCollide (8) and
   onCollide (9). Thousands of boxes in a small area move every frame, so the pair table holds many times more
   pairs than the engine's 11131 buckets. Every callback (slot, own id, other id), in order, plus the number of
   pairs moved by the table's clear helper and the number of blocks its destroy helper frees, must be the same
   with the feature as without it. Also times the update both ways. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine_image.h"
#include "twe.h"

#ifndef TWE_S_PH_INIT_FN
#include <stdio.h>
void twe_log(const char *fmt, ...) { (void)fmt; }
DWORD twe_main_tid;
int main(void) { printf("SKIP BroadphasePairHash: no sites for " TWE_GAME_SHORT "\n"); return 0; }
#else

void twe_log(const char *fmt, ...) { (void)fmt; }
DWORD twe_main_tid;
int twe_pairhash_install(void);
void twe_pairhash_stats(unsigned long long *tables, unsigned long long *migrated, unsigned long long *fallback);

static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

#define MGR_CTOR   TWE_S_PH_T_MGR_CTOR
#define DATA_CTOR  TWE_S_PH_T_DATA_CTOR
#define MARK_DIRTY TWE_S_PH_T_MARK_DIRTY
#define MGR_UPDATE TWE_S_PH_T_MGR_UPDATE
#define TAB_CLEAR  TWE_S_PH_CLEAR_FN
#define TAB_DESTROY TWE_S_PH_DESTROY_FN
#define ALLOC_PTR  TWE_S_PH_T_ALLOC_PTR   /* engine operator new -> (*[ALLOC_PTR])(size, 1) */
#define FREE_PTR   TWE_S_PH_T_FREE_PTR
static const uintptr_t update_sites[] = TWE_S_PH_UPDATE_SITES;

static unsigned long frees;
static void *__cdecl e_alloc(size_t n, int flag) { (void)flag; return calloc(1, n ? n : 1); }
static void __cdecl e_free(void *p, int flag) { (void)flag; if (p) { frees++; free(p); } }

typedef struct { uint32_t slot, self, other; } Ev;
static Ev *evs; static unsigned nev, capev;
static void ev(uint32_t s, uint32_t a, uint32_t b) {
    if (nev == capev) { capev = capev ? capev * 2 : 65536; evs = realloc(evs, capev * sizeof *evs); }
    evs[nev++] = (Ev){ s, a, b };
}

typedef struct Owner { void **vtbl; float mn[3], mx[3]; uint32_t id, group; uint8_t *data; } Owner;
#define TC __attribute__((thiscall))
static void TC o_min(Owner *o, float *out) { memcpy(out, o->mn, 12); }
static void TC o_max(Owner *o, float *out) { memcpy(out, o->mx, 12); }
static void *TC o_contact(Owner *o, float *a, float *b) {
    for (int i = 0; i < 3; i++) { a[i] = (o->mn[i] + o->mx[i]) * 0.5f; b[i] = (float)((o->id + i) % 3) - 1.0f; }
    return o;
}
static uint32_t TC o_id(Owner *o) { return o->id; }
static uint32_t TC o_group(Owner *o) { return o->group; }
static int TC o_should(Owner *o, Owner *x) { ev(8, o->id, x->id); return ((o->id * 7u + x->id) % 5u) != 0; }
static void TC o_collide(Owner *o, Owner *x) { ev(9, o->id, x->id); }
static void TC o_trap(Owner *o) { printf("FAIL unexpected owner vtable call (owner %u)\n", o->id); exit(1); }
static void *vtbl[12] = { (void *)o_min, (void *)o_max, (void *)o_trap, (void *)o_contact, (void *)o_id, (void *)o_group,
                          (void *)o_trap, (void *)o_trap, (void *)o_should, (void *)o_collide, (void *)o_trap, (void *)o_trap };

typedef void (TC *CtorFn)(void *, void *owner, void *mgr);
typedef void (TC *VoidFn)(void *);

static unsigned rng;
static unsigned rnd(void) { rng = rng * 1103515245u + 12345u; return rng >> 8; }
static float frnd(float lo, float hi) { return lo + (hi - lo) * (float)(rnd() & 0xFFFF) / 65535.0f; }

static void place(Owner *o, float span) {
    float c[3] = { frnd(0, span), frnd(0, span), frnd(0, 40) }, r = frnd(2, 14);
    for (int i = 0; i < 3; i++) { o->mn[i] = c[i] - r; o->mx[i] = c[i] + r; }
}
static void nudge(Owner *o, float span) {
    float d[3] = { frnd(-6, 6), frnd(-6, 6), frnd(-1, 1) };
    for (int i = 0; i < 3; i++) { o->mn[i] += d[i]; o->mx[i] += d[i]; }
    if (o->mn[0] < -20 || o->mx[0] > span + 20 || o->mn[1] < -20 || o->mx[1] > span + 20) place(o, span);
}

typedef struct { unsigned n, frames, seed; float span, move; } Scn;
typedef struct { unsigned long cleared, freed; double ms; } Out;

/* Pair count by the table's free list after its clear helper (chains moved one entry at a time). */
static unsigned long free_list_len(uint8_t *mgr) { unsigned long k = 0; for (uintptr_t e = *(uintptr_t *)(mgr + 0x18 + 0xADEC); e; e = *(uintptr_t *)(e + 0x30)) k++; return k; }

static void scenario(const Scn *s, Out *out) {
    rng = s->seed;
    uint8_t *mgr = calloc(1, 0xC100);
    ((VoidFn)MGR_CTOR)(mgr);
    Owner *own = calloc(s->n, sizeof *own);
    for (unsigned i = 0; i < s->n; i++) {
        Owner *o = &own[i]; o->vtbl = vtbl; o->id = 1 + i * 3 + (i & 1);   /* distinct, not consecutive */
        o->group = (rnd() % 9 == 0) ? 1 + rnd() % 4 : 0;
        place(o, s->span);
        o->data = e_alloc(0xA4, 1);
        ((CtorFn)DATA_CTOR)(o->data, o, mgr);
    }
    LARGE_INTEGER f, t0, t1; QueryPerformanceFrequency(&f); double ms = 0;
    for (unsigned fr = 0; fr < s->frames; fr++) {
        if (fr) for (unsigned i = 0; i < s->n; i++) if (frnd(0, 1) < s->move) { nudge(&own[i], s->span); ((VoidFn)MARK_DIRTY)(own[i].data); }
        ev(100, fr, 0);
        QueryPerformanceCounter(&t0);
        ((VoidFn)MGR_UPDATE)(mgr);
        QueryPerformanceCounter(&t1); ms += (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart;
    }
    ((VoidFn)TAB_CLEAR)(mgr + 0x18);
    out->cleared = free_list_len(mgr);
    unsigned long f0 = frees;
    ((VoidFn)TAB_DESTROY)(mgr + 0x18);
    out->freed = frees - f0;
    out->ms = ms;
}

static LONG CALLBACK on_fault(EXCEPTION_POINTERS *x) {
    if (x->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
        printf("FAIL access violation at %p (address %p)\n", x->ExceptionRecord->ExceptionAddress, (void *)x->ExceptionRecord->ExceptionInformation[1]);
        exit(1);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    AddVectoredExceptionHandler(1, on_fault);
    int rc = ei_child(); if (rc >= 0) return rc;
    const char *path = ei_default_path();
    uint8_t *img = ei_load(path);
    if (!img) { FILE *fp = fopen(path, "rb"); if (fp) { fclose(fp); return 1; } return 0; }
    twe_main_tid = GetCurrentThreadId();
    *(void **)ALLOC_PTR = (void *)e_alloc;
    *(void **)FREE_PTR = (void *)e_free;

    static const Scn scn[] = {
        { 40, 6, 1, 200, 0.5f },          /* small: few pairs */
        { 1500, 8, 2, 2500, 0.3f },       /* spread out */
        { 1500, 6, 3, 1000, 0.3f },       /* crowded: many more pairs than buckets */
        { 2000, 4, 4, 900, 0.6f },        /* very crowded, most objects moving */
    };
    enum { NSC = sizeof scn / sizeof *scn };
    Ev *ref[NSC]; unsigned nref[NSC]; Out ro[NSC], po[NSC];
    for (int i = 0; i < NSC; i++) {
        nev = 0; scenario(&scn[i], &ro[i]);
        ref[i] = malloc((nev + 1) * sizeof *evs); memcpy(ref[i], evs, nev * sizeof *evs); nref[i] = nev;
    }

    twe_exe_kind = TWE_EXE_GAME;
    CHECK(twe_pairhash_install() == 1, "install on the " TWE_GAME_SHORT " image");
    CHECK(twe_pairhash_install() == 0, "second install refused (code already patched)");
    CHECK(*(uint8_t *)update_sites[2] == 0xE8 && *(uint8_t *)TAB_CLEAR == 0xE9, "bucket sites call the stub; helpers jump to the replacements");

    for (int i = 0; i < NSC; i++) {
        nev = 0; scenario(&scn[i], &po[i]);
        unsigned diff = nev == nref[i] ? nev : 0;
        for (unsigned k = 0; k < nev && k < nref[i]; k++) if (memcmp(&evs[k], &ref[i][k], sizeof *evs)) { diff = k; break; }
        unsigned calls = 0; for (unsigned k = 0; k < nref[i]; k++) calls += ref[i][k].slot != 100;
        CHECK(nev == nref[i] && diff == nev, "scenario %d (%u objects, %u frames): %u callbacks identical%s", i, scn[i].n, scn[i].frames, calls,
              nev == nref[i] && diff == nev ? "" : " -- first difference reported");
        if (!(nev == nref[i] && diff == nev)) printf("     at event %u of %u/%u\n", diff, nev, nref[i]);
        CHECK(po[i].cleared == ro[i].cleared, "scenario %d: clear moved %lu pairs to the free list (original %lu)", i, po[i].cleared, ro[i].cleared);
        CHECK(po[i].freed == ro[i].freed, "scenario %d: destroy freed %lu blocks (original %lu)", i, po[i].freed, ro[i].freed);
        printf("     update time: original %.1f ms, with the feature %.1f ms\n", ro[i].ms, po[i].ms);
    }
    unsigned long long t, m, fb; twe_pairhash_stats(&t, &m, &fb);
    CHECK(t == NSC && m == 0 && fb == 0, "one big array per table (%llu), nothing to migrate (%llu), no fallback (%llu)", t, m, fb);
    printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures != 0;
}
#endif

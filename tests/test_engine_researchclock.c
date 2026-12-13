/* ResearchClock (src/researchclock.c), differential test on the real Kane's Wrath code.
   Runs the engine's own upgrade-progress reader (0x9B4B0C, the command bar's research clock) in place, first as
   shipped, then patched. Its helper calls that need a live game (the button's view object, the local player, the
   object's owner, Object::getProductionUpdate, the entry's progress) are pointed at test functions working on
   test objects in the engine's layout: a queue is an object whose interface vtable has the engine's first-entry
   (0x64) and next-entry (0x6C) slots; an entry has its type at +0x0C and its template at +0x14.
   Checks:
   1. 4000 random buildings (no UPGRADE queue; an UPGRADE queue that is also the default queue; an UPGRADE queue
      next to a separate default unit queue; no queue), random entries (upgrades and units, several templates)
      in each queue, random owners: wherever the stock reader reports progress, the patched one reports exactly
      the same value; wherever the stock reader reports nothing, the patched one reports nothing too, except in the
      one case it is made for (the upgrade is in the default queue of a building that also has an UPGRADE queue),
      where it reports that entry's progress. Both are checked against an independent model of each.
   2. ebx, esi, edi, ebp and esp come back unchanged in every case (the stub keeps the function's frame).
   3. The byte gate: install patches exactly 5 bytes at 0x9B4B45 with a jump; a second install is refused. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine_image.h"
#include "twe.h"

void twe_log(const char *fmt, ...) { (void)fmt; }
DWORD twe_main_tid;

#ifndef TWE_S_RC_FN
int main(void) { printf("SKIP ResearchClock exists only in the Kane's Wrath build\n"); return 0; }
#else

static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)
#define TC __attribute__((thiscall))

extern uintptr_t twe_rc_getpu;
extern volatile LONG twe_rc_default_hits;

typedef struct Entry { uint8_t pad0[0x0C]; int32_t type; uint8_t pad1[4]; void *tmpl; int32_t pct; uint8_t pad2[0x60]; } Entry;
typedef struct Queue { void **vt; Entry *e[8]; int n; } Queue;
typedef struct Obj { void *owner; Queue *qu, *qd; } Obj;      /* qu: the UPGRADE queue, qd: the default queue */
typedef struct View { uint8_t pad[0x140]; Obj *obj; } View;

static TC Entry *q_first(Queue *q) { return q->n ? q->e[0] : NULL; }
static TC Entry *q_next(Queue *q, Entry *cur) { for (int i = 0; i + 1 < q->n; i++) if (q->e[i] == cur) return q->e[i + 1]; return NULL; }
static void *q_vtbl[0x40];
static TC void *f_getpu(Obj *o, int type) { return type == 5 ? (void *)o->qu : type == -1 ? (void *)o->qd : NULL; }
static View *g_view; static void *g_local = (void *)0x1234;
static void *__cdecl f_view(void *functor) { (void)functor; return g_view; }
static TC void *f_local(void *self) { (void)self; return g_local; }
static TC void *f_owner(Obj *o) { return o->owner; }
static TC int32_t f_pct(Entry *e) { return e->pct; }

/* Calls the reader with sentinel callee-saved registers and records them afterwards. */
__attribute__((used)) uint32_t g_fn = TWE_S_RC_FN, g_upg, g_functor, g_regs[5], g_save[5];
__attribute__((used)) float g_out;
__attribute__((naked)) static void call_reader(void) {
    __asm__ volatile("pushl %ebp\n\tpushl %ebx\n\tpushl %esi\n\tpushl %edi\n\t"
                     "movl %esp, _g_save\n\t"
                     "movl $0x11111111, %ebx\n\tmovl $0x22222222, %esi\n\tmovl $0x33333333, %edi\n\tmovl $0x44444444, %ebp\n\t"
                     "pushl _g_functor\n\tpushl _g_upg\n\t"
                     "call *_g_fn\n\t"
                     "addl $8, %esp\n\t"
                     "fstps _g_out\n\t"
                     "movl %ebx, _g_regs\n\tmovl %esi, _g_regs+4\n\tmovl %edi, _g_regs+8\n\tmovl %ebp, _g_regs+12\n\tmovl %esp, _g_regs+16\n\t"
                     "popl %edi\n\tpopl %esi\n\tpopl %ebx\n\tpopl %ebp\n\tret");
}
static int regs_ok(void) { return g_regs[0] == 0x11111111u && g_regs[1] == 0x22222222u && g_regs[2] == 0x33333333u && g_regs[3] == 0x44444444u && g_regs[4] == g_save[0]; }

static unsigned rng;
static uint32_t rnd(void) { rng = rng * 1103515245u + 12345u; return rng >> 8; }
static void *T[4] = { (void *)0x1001, (void *)0x1002, (void *)0x1003, (void *)0x1004 };
static Entry pool[64]; static int npool;
static Queue QU, QD; static Obj O;
static void fill(Queue *q) {
    q->vt = q_vtbl; q->n = (int)(rnd() % 5);
    for (int i = 0; i < q->n; i++) { Entry *e = &pool[npool++]; memset(e, 0, sizeof *e); e->type = rnd() % 3 ? 2 : 1; e->tmpl = T[rnd() % 4]; e->pct = (int32_t)(rnd() % 101); q->e[i] = e; }
}
static Entry *scan(Queue *q, void *u) { if (!q) return NULL; for (int i = 0; i < q->n; i++) if (q->e[i]->type == 2 && q->e[i]->tmpl == u) return q->e[i]; return NULL; }
typedef struct { int shape; void *upg; } Case;
static void make(Case *c) {
    npool = 0; memset(&QU, 0, sizeof QU); memset(&QD, 0, sizeof QD); fill(&QU); fill(&QD);
    c->shape = (int)(rnd() % 4); c->upg = T[rnd() % 4];
    O.owner = rnd() % 8 ? g_local : (void *)0x9999;
    switch (c->shape) {
    case 0: O.qu = NULL; O.qd = &QD; break;        /* no UPGRADE queue (a unit factory) */
    case 1: O.qu = &QU; O.qd = &QU; break;         /* research-only building: UPGRADE is the default queue */
    case 2: O.qu = &QU; O.qd = &QD; break;         /* the Tiberium Noon case: a unit queue is the default queue */
    default: O.qu = NULL; O.qd = NULL; break;      /* no production at all */
    }
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    int rc = ei_child(); if (rc >= 0) return rc;
    const char *path = ei_default_path();
    uint8_t *img = ei_load(path);
    if (!img) { FILE *f = fopen(path, "rb"); if (f) { fclose(f); return 1; } return 0; }
    twe_main_tid = GetCurrentThreadId();
    q_vtbl[0x64 / 4] = (void *)q_first; q_vtbl[0x6C / 4] = (void *)q_next;
    static View view; g_view = &view; view.obj = &O; g_functor = 0x5555;
    const float k = *(float *)(uintptr_t)TWE_S_RC_T_PCT_SCALE;  /* the reader's percent scale (its fmul operand) */

    uint8_t pristine[TWE_S_RC_LEN]; memcpy(pristine, (void *)TWE_S_RC_FN, TWE_S_RC_LEN);
    #define REL(at, fn) (*(int32_t *)((at) + 1) = (int32_t)((uintptr_t)(fn) - ((at) + 5)))
    #define FAKES() do { REL(TWE_S_RC_CALL_VIEW, f_view); REL(TWE_S_RC_CALL_LOCAL, f_local); REL(TWE_S_RC_CALL_OWNER, f_owner); \
                         REL(TWE_S_RC_CALL_GETPU5, f_getpu); REL(TWE_S_RC_CALL_GETPU, f_getpu); REL(TWE_S_RC_CALL_PERCENT, f_pct); } while (0)
    FAKES();
    twe_rc_getpu = (uintptr_t)f_getpu;

    enum { N = 4000 };
    static float stock[N]; static Case cs[N];
    rng = 7; int regs_bad = 0, model_bad = 0, shown = 0;
    for (int i = 0; i < N; i++) {
        make(&cs[i]); g_upg = (uint32_t)(uintptr_t)cs[i].upg; call_reader(); stock[i] = g_out;
        regs_bad += !regs_ok();
        /* model of the stock reader: UPGRADE queue if any, else the default queue; foreign owner -> nothing */
        Entry *e = O.owner != g_local ? NULL : scan(O.qu ? O.qu : O.qd, cs[i].upg);
        float want = e ? (float)e->pct * k : 1.0f;
        if (memcmp(&want, &stock[i], 4) && model_bad++ < 3) printf("  stock model mismatch case %d: %f vs %f\n", i, want, stock[i]);
    }
    CHECK(!model_bad, "original, %d random buildings: the stock reader reads the UPGRADE queue, else the default queue (independent model agrees)", N);
    CHECK(!regs_bad, "original: callee-saved registers and esp restored");

    /* ---- patched ---- */
    memcpy((void *)TWE_S_RC_FN, pristine, TWE_S_RC_LEN);
    twe_exe_kind = TWE_EXE_GAME;
    CHECK(twe_researchclock_install() == 1, "install on the " TWE_GAME_SHORT " image");
    CHECK(twe_researchclock_install() == 0, "second install refused (byte gate)");
    CHECK(*(uint8_t *)TWE_S_RC_PATCH_AT == 0xE9 && !memcmp((uint8_t *)TWE_S_RC_PATCH_AT + 5, pristine + (TWE_S_RC_PATCH_AT + 5 - TWE_S_RC_FN), TWE_S_RC_FN + TWE_S_RC_LEN - TWE_S_RC_PATCH_AT - 5)
          && !memcmp((void *)TWE_S_RC_FN, pristine, TWE_S_RC_PATCH_AT - TWE_S_RC_FN), "exactly the 5 bytes at %08x changed (a jump)", TWE_S_RC_PATCH_AT);
    FAKES();

    rng = 7; int same = 0, fixed = 0, bad = 0, fix_cases = 0; regs_bad = 0;
    for (int i = 0; i < N; i++) {
        Case c; make(&c); g_upg = (uint32_t)(uintptr_t)c.upg; call_reader(); regs_bad += !regs_ok();
        Entry *eu = O.owner != g_local ? NULL : scan(O.qu, c.upg);
        Entry *ed = O.owner != g_local || !O.qd || O.qd == O.qu ? NULL : scan(O.qd, c.upg);
        Entry *e = eu ? eu : O.qu ? ed : (O.owner != g_local ? NULL : scan(O.qd, c.upg));
        float want = e ? (float)e->pct * k : 1.0f;
        int is_fix = c.shape == 2 && !eu && ed;
        fix_cases += is_fix;
        if (memcmp(&want, &g_out, 4)) { if (bad++ < 3) printf("  patched mismatch case %d shape %d: %f vs %f\n", i, c.shape, want, g_out); continue; }
        if (!memcmp(&stock[i], &g_out, 4)) same++;
        else if (is_fix && stock[i] == 1.0f) { fixed++; if (shown++ < 2) printf("  case %d: research in the unit queue, stock %.2f -> patched %.2f\n", i, stock[i], g_out); }
        else if (bad++ < 3) printf("  case %d differs from stock outside the fix: %f vs %f\n", i, stock[i], g_out);
    }
    CHECK(!bad, "patched, the same %d buildings: %d identical to stock, %d now show the clock of a research that sits in the unit queue, no other difference", N, same, fixed);
    CHECK(fixed > 0 && same > 0, "both kinds of case occurred");
    CHECK(!regs_bad, "patched: callee-saved registers and esp restored");
    CHECK(twe_rc_default_hits == fix_cases, "the log counter counts exactly the reads the fix serves (%ld, of which %d at 100%% look the same as stock)", twe_rc_default_hits, fix_cases - fixed);
    printf(failures ? "FAILED (%d)\n" : "ALL PASSED\n", failures);
    return failures != 0;
}
#endif

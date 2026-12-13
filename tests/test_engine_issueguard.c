/* OrderIssueGuard (src/issueguard.c), differential test on the real Kane's Wrath code.
   Runs the engine's own AiOrdersManager::issue (0x5B6C3C) in place, first as shipped, then with the guard.
   The manager, its order map and object-queue map are built in test memory in the engine's own layout
   (hash maps of {next, key, value} nodes), the engine's own findOrder and map lookups run on them, and object
   removal goes through the engine's own SpecialPowerGroupOrder::removeObject (0x7AF530: vector erase, map
   erase, delete). Only the per-object calls that would start real game behaviour (cancel older orders
   0x5A07B3, queue the order 0x5A08B6, the front-order check 0x5A0890) are replaced by test functions that
   record their arguments and, by a per-case script, remove objects from the order the way a synchronously
   started power can. The order's vector sits at the end of a page followed by a no-access page, as the
   real crash ran into one; the deleted order's block is overwritten like a reused heap block.
   Checks:
   1. healthy inputs (nothing removed during the loop; modes 0 and 2, vectors of 0-40 objects, front-order
      answers that make the stock code swap-remove): guarded == original (call trace, return value, eax ebx
      esi edi esp, vector, maps), and neither crashes;
   2. random removals during the loop: wherever the original survives, guarded == original exactly; wherever
      the original crashes (access violation in the loop), the guarded code survives, returns 0 if the order
      was deleted (1 if it is alive), and never calls into a deleted order;
   3. the two crash shapes by hand: one object whose order is deleted when it starts (the owner's crash), and
      two objects where the first is removed while the second is issued (order alive, vector shrank). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine_image.h"
#include "twe.h"

void twe_log(const char *fmt, ...) { (void)fmt; }
DWORD twe_main_tid;

#ifndef TWE_S_IG_FN
int main(void) { printf("SKIP OrderIssueGuard exists only in the Kane's Wrath build\n"); return 0; }
#else

static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

extern volatile LONG twe_ig_dead_count, twe_ig_overrun_count;

#define PAGE 4096u
#define NOBJ 48          /* object IDs 1..NOBJ have queues */
#define CAP  64          /* vector capacity: the vector's storage ends at the guard page */
#define FILLER_OBJ 7     /* what the stale slots past the end hold (a real object, as on the heap) */

typedef struct { uint32_t next, key, value; } Node;
typedef struct { uint32_t obj; } Queue;
/* Test-memory layout (one committed page run, then the vector page, then a no-access page). */
typedef struct {
    uint32_t mgr[0x40];                      /* AiOrdersManager: +0x1C order map, +0x30 queue map */
    uint32_t order_buckets[7], queue_buckets[13];
    Node order_node, queue_nodes[NOBJ + 1];
    Queue queues[NOBJ + 1];
    uint32_t order[0x10];                    /* SpecialPowerGroupOrder (0x40 bytes) */
    uint32_t front_order[0x10];              /* another order: answers the stock front-order check */
    uint32_t vtbl[0x20], front_vtbl[0x20];
} World;
static World *w;
static uint32_t *vec;                        /* CAP slots ending at the guard page */

/* --- recorded trace ------------------------------------------------------------------------------- */
typedef struct { uint8_t kind; uint32_t obj, a, b; } Ev;
static Ev trace[4096]; static int ntrace, order_alive, called_dead;
static void rec(uint8_t k, uint32_t obj, uint32_t a, uint32_t b) { if (ntrace < 4096) trace[ntrace++] = (Ev){ k, obj, a, b }; }

/* --- per-case script: at the k-th queue call, remove objects (through the engine's removeObject) ---- */
typedef struct { int at; int nrm; uint32_t rm[4]; } Act;
static Act acts[4]; static int nacts, nvisit;
static uint8_t front_answer[NOBJ + 1];

#define ORDER_ID 0x4242u
#define TC __attribute__((thiscall))
typedef void (TC *remove_fn)(void *order, uint32_t obj, uint32_t flag);
static void run_acts(void) {
    for (int i = 0; i < nacts; i++) if (acts[i].at == nvisit)
        for (int r = 0; r < acts[i].nrm && order_alive; r++) ((remove_fn)(uintptr_t)TWE_S_IG_T_REMOVE_FN)(w->order, acts[i].rm[r], 0);
    nvisit++;
}
static TC void fake_cancel(Queue *q, uint32_t flags) { if (!order_alive) called_dead++; rec('C', q->obj, flags, 0); }
static TC void fake_push(Queue *q, uint32_t mode, uint32_t id) { if (!order_alive) called_dead++; rec('P', q->obj, mode, id); run_acts(); }
static TC uint8_t fake_front(Queue *q) { rec('F', q->obj, 0, 0); return front_answer[q->obj]; }
/* order vtable: [0] deleting dtor, [6] per-object release, [12] "issue as group" query, [10] front check */
static TC void vt_dtor(uint32_t *self, uint32_t flag) {
    rec('D', self[4], flag, 0); order_alive = 0;
    self[0] = 0; self[1] = 0x00000310u; self[2] = 0x00000F18u; self[3] = 0x11; self[4] = 0x00000F30u;   /* a reused block: garbage (never-mapped low addresses) */
}
static TC void vt_release(uint32_t *self, uint32_t obj) { rec('R', obj, self[4], 0); }
static TC uint8_t vt_false(void *self) { return 0; }
static TC uint8_t vt_front_true(void *self) { return 1; }
static void __cdecl fake_free(void *p, int kind) { rec('X', (uint32_t)(uintptr_t)p == (uint32_t)(uintptr_t)&w->order_node, (uint32_t)kind, 0); }
static void bad_slot(void) { printf("FAIL engine called an unexpected virtual\n"); fflush(stdout); ExitProcess(4); }

/* --- the world ------------------------------------------------------------------------------------ */
static void map_init(uint32_t *map, uint32_t *buckets, int nb) {
    map[1] = (uint32_t)(uintptr_t)buckets; map[2] = (uint32_t)(uintptr_t)(buckets + nb); map[4] = 0;
}
static void map_put(uint32_t *map, Node *n, uint32_t key, uint32_t value) {
    uint32_t *b = (uint32_t *)(uintptr_t)map[1]; int nb = (int)((map[2] - map[1]) / 4);
    n->key = key; n->value = value; n->next = b[key % nb]; b[key % nb] = (uint32_t)(uintptr_t)n; map[4]++;
}
static void world(const uint32_t *ids, int n, int mode2_front) {
    memset(w, 0, sizeof *w);
    for (int i = 0; i < 0x20; i++) w->vtbl[i] = w->front_vtbl[i] = (uint32_t)(uintptr_t)bad_slot;
    w->vtbl[0] = (uint32_t)(uintptr_t)vt_dtor; w->vtbl[6] = (uint32_t)(uintptr_t)vt_release; w->vtbl[12] = (uint32_t)(uintptr_t)vt_false;
    w->front_vtbl[10] = (uint32_t)(uintptr_t)vt_front_true;
    map_init(w->mgr + 0x1C / 4, w->order_buckets, 7); map_init(w->mgr + 0x30 / 4, w->queue_buckets, 13);
    for (uint32_t o = 1; o <= NOBJ; o++) { w->queues[o].obj = o; map_put(w->mgr + 0x30 / 4, &w->queue_nodes[o], o, (uint32_t)(uintptr_t)&w->queues[o]); }
    w->order[0] = (uint32_t)(uintptr_t)w->vtbl; w->order[4] = ORDER_ID;
    for (int i = 0; i < CAP; i++) vec[i] = FILLER_OBJ;
    memcpy(vec, ids, (size_t)n * 4);
    w->order[1] = (uint32_t)(uintptr_t)vec; w->order[2] = (uint32_t)(uintptr_t)(vec + n); w->order[3] = (uint32_t)(uintptr_t)(vec + CAP);
    map_put(w->mgr + 0x1C / 4, &w->order_node, ORDER_ID, (uint32_t)(uintptr_t)w->order);
    (void)mode2_front;
    *(uint32_t *)(uintptr_t)TWE_S_IG_MGR_GLOBAL = (uint32_t)(uintptr_t)w->mgr;
    ntrace = 0; nvisit = 0; order_alive = 1; called_dead = 0;
}

/* --- calling issue, with a landing for the access violation of the stock runaway ------------------- */
__attribute__((used)) uint32_t g_mode, g_order, g_mgr, g_saved_esp, g_out[5], g_crashed, g_fault_eip, g_fault_addr;
__attribute__((used)) uintptr_t g_fn = TWE_S_IG_FN;
__attribute__((naked)) static uint32_t call_issue(void) {
    __asm__ volatile("pushl %ebp\n\tpushl %ebx\n\tpushl %esi\n\tpushl %edi\n\t"
                     "movl %esp, _g_saved_esp\n\t"
                     "pushl _g_order\n\tpushl _g_mode\n\tmovl _g_mgr, %ecx\n\t"
                     "movl $0x11111111, %ebx\n\tmovl $0x22222222, %esi\n\tmovl $0x33333333, %edi\n\t"
                     "call *_g_fn\n\t"
                     "movl %eax, _g_out\n\tmovl %ebx, _g_out+4\n\tmovl %esi, _g_out+8\n\tmovl %edi, _g_out+12\n\tmovl %esp, _g_out+16\n\t"
                     "popl %edi\n\tpopl %esi\n\tpopl %ebx\n\tpopl %ebp\n\tret");
}
__attribute__((naked)) static void crash_landing(void) {
    __asm__ volatile("movl _g_saved_esp, %esp\n\tmovl $1, _g_crashed\n\txorl %eax, %eax\n\t"
                     "popl %edi\n\tpopl %esi\n\tpopl %ebx\n\tpopl %ebp\n\tret");
}
static LONG CALLBACK veh(EXCEPTION_POINTERS *e) {
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    g_fault_eip = (uint32_t)(uintptr_t)e->ExceptionRecord->ExceptionAddress;
    g_fault_addr = (uint32_t)e->ExceptionRecord->ExceptionInformation[1];
    e->ContextRecord->Eip = (DWORD)(uintptr_t)crash_landing;
    return EXCEPTION_CONTINUE_EXECUTION;
}

typedef struct { uint32_t out[5]; int crashed; uint32_t fault_eip, fault_addr; int ntrace; Ev trace[256]; uint32_t vec[CAP]; uint32_t order[5]; uint32_t maps; int alive, called_dead; } Res;
static void run(uint32_t mode, Res *r) {
    g_mode = mode; g_order = (uint32_t)(uintptr_t)w->order; g_mgr = (uint32_t)(uintptr_t)w->mgr; g_crashed = 0; g_fault_eip = g_fault_addr = 0;
    call_issue();
    memset(r, 0, sizeof *r);
    memcpy(r->out, g_out, sizeof g_out); r->crashed = (int)g_crashed; r->fault_eip = g_fault_eip; r->fault_addr = g_fault_addr;
    r->ntrace = ntrace < 256 ? ntrace : 256; memcpy(r->trace, trace, (size_t)r->ntrace * sizeof(Ev));
    memcpy(r->vec, vec, sizeof r->vec); memcpy(r->order, w->order, sizeof r->order);
    r->maps = w->mgr[0x1C / 4 + 4] * 1000 + w->mgr[0x30 / 4 + 4]; r->alive = order_alive; r->called_dead = called_dead;
    if (r->crashed) memset(r->out, 0, sizeof r->out);
}
static int same(const Res *a, const Res *b) {
    if (a->ntrace != b->ntrace || memcmp(a->trace, b->trace, (size_t)a->ntrace * sizeof(Ev))) return 0;
    return !memcmp(a->out, b->out, sizeof a->out) && a->crashed == b->crashed && !memcmp(a->vec, b->vec, sizeof a->vec) &&
           !memcmp(a->order, b->order, sizeof a->order) && a->maps == b->maps && a->alive == b->alive;
}

/* --- cases ---------------------------------------------------------------------------------------- */
typedef struct { uint32_t mode; int n; uint32_t ids[40]; int nacts; Act acts[4]; uint8_t front[NOBJ + 1]; } Case;
static unsigned rng;
static uint32_t rnd(void) { rng = rng * 1103515245u + 12345u; return rng >> 8; }
static void make_case(Case *c, int healthy) {
    memset(c, 0, sizeof *c);
    c->mode = rnd() % 2 ? 2 : 0;
    c->n = (int)(rnd() % 41); if (!healthy && c->n == 0) c->n = 1 + (int)(rnd() % 6);
    if (!healthy && c->n > 8) c->n = 1 + (int)(rnd() % 8);
    for (int i = 0; i < c->n; i++) c->ids[i] = 1 + rnd() % NOBJ;
    for (int o = 1; o <= NOBJ; o++) c->front[o] = c->mode == 2 && rnd() % 4 == 0;
    if (!healthy) {
        c->nacts = 1 + (int)(rnd() % 2);
        for (int k = 0; k < c->nacts; k++) {
            c->acts[k].at = (int)(rnd() % (unsigned)c->n); c->acts[k].nrm = 1 + (int)(rnd() % 3);
            for (int r = 0; r < c->acts[k].nrm; r++) c->acts[k].rm[r] = c->ids[rnd() % (unsigned)c->n];
        }
    }
}
static void load(const Case *c) {
    world(c->ids, c->n, 0); memcpy(front_answer, c->front, sizeof front_answer);
    nacts = c->nacts; memcpy(acts, c->acts, sizeof acts);
    /* the stock front check asks the queue's front order: point every queue at front_order when the answer is yes */
}

static Case cases_h[3000], cases_r[3000];
static Res ref_h[3000], ref_r[3000];

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    int rc = ei_child(); if (rc >= 0) return rc;
    const char *path = ei_default_path();
    uint8_t *img = ei_load(path);
    if (!img) { FILE *f = fopen(path, "rb"); if (f) { fclose(f); return 1; } return 0; }
    twe_main_tid = GetCurrentThreadId();
    w = VirtualAlloc(NULL, sizeof *w, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    uint8_t *vp = VirtualAlloc(NULL, 2 * PAGE, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    DWORD old; VirtualProtect(vp + PAGE, PAGE, PAGE_NOACCESS, &old);
    vec = (uint32_t *)(vp + PAGE) - CAP;
    AddVectoredExceptionHandler(1, veh);
    *(uint32_t *)(uintptr_t)TWE_S_PH_T_FREE_PTR = (uint32_t)(uintptr_t)fake_free;   /* the engine's operator delete hook */

    /* Replace the three per-object calls inside issue with the recording functions. */
    uint8_t pristine[TWE_S_IG_LEN]; memcpy(pristine, (void *)TWE_S_IG_FN, TWE_S_IG_LEN);
    #define REL(at, fn) (*(int32_t *)((at) + 1) = (int32_t)((uintptr_t)(fn) - ((at) + 5)))
    #define FAKES() do { REL(TWE_S_IG_CALL_CANCEL, fake_cancel); REL(TWE_S_IG_CALL_PUSH, fake_push); REL(TWE_S_IG_CALL_FRONT, fake_front); } while (0)
    CHECK(*(uint8_t *)TWE_S_IG_CALL_CANCEL == 0xE8 && *(uint8_t *)TWE_S_IG_CALL_PUSH == 0xE8 && *(uint8_t *)TWE_S_IG_CALL_FRONT == 0xE8, "engine call sites found");
    FAKES();

    /* ---- original ---- */
    rng = 1; int h_crash = 0, r_crash = 0, r_crash_dead = 0, r_crash_alive = 0;
    for (int i = 0; i < 3000; i++) { make_case(&cases_h[i], 1); load(&cases_h[i]); run(cases_h[i].mode, &ref_h[i]); h_crash += ref_h[i].crashed; }
    for (int i = 0; i < 3000; i++) {
        make_case(&cases_r[i], 0); load(&cases_r[i]); run(cases_r[i].mode, &ref_r[i]);
        if (ref_r[i].crashed) { r_crash++; if (ref_r[i].alive) r_crash_alive++; else r_crash_dead++; }
    }
    int swaps = 0; for (int i = 0; i < 3000; i++) for (int k = 0; k < ref_h[i].ntrace; k++) if (ref_h[i].trace[k].kind == 'F') { swaps += cases_h[i].front[ref_h[i].trace[k].obj]; }
    CHECK(h_crash == 0, "original, 3000 healthy cases: no crash (%d front checks answered yes: the stock swap-remove path ran)", swaps);
    CHECK(r_crash > 0, "original, 3000 cases with removals during the loop: %d crash (%d with the order deleted, %d with the order alive and its vector shrunk)", r_crash, r_crash_dead, r_crash_alive);

    /* the owner's crash by hand: one object, its order is deleted when it starts */
    Case one = { .mode = 0, .n = 1, .ids = { 9 }, .nacts = 1, .acts = { { .at = 0, .nrm = 1, .rm = { 9 } } } };
    Res r1o; load(&one); run(0, &r1o);
    CHECK(r1o.crashed && r1o.fault_eip == TWE_S_IG_LOOP && (r1o.fault_addr & (PAGE - 1)) == 0,
          "original, one object, order deleted when it starts: access violation at %08x reading %08x (the crash in the owner's reports: 005b6d0c reading a page boundary)", r1o.fault_eip, r1o.fault_addr);
    Case two = { .mode = 0, .n = 2, .ids = { 5, 9 }, .nacts = 1, .acts = { { .at = 1, .nrm = 1, .rm = { 5 } } } };
    Res r2o; load(&two); run(0, &r2o);
    CHECK(r2o.crashed && r2o.fault_eip == TWE_S_IG_LOOP, "original, two objects, the first removed while the second is issued (order alive): access violation at %08x", r2o.fault_eip);

    /* ---- guarded ---- */
    memcpy((void *)TWE_S_IG_FN, pristine, TWE_S_IG_LEN);
    twe_exe_kind = TWE_EXE_GAME;
    CHECK(twe_issueguard_install() == 1, "install on the " TWE_GAME_SHORT " image");
    CHECK(twe_issueguard_install() == 0, "second install refused (byte gate)");
    CHECK(*(uint8_t *)TWE_S_IG_ENTRY_AT == 0xE9 && *(uint8_t *)TWE_S_IG_STEP_AT == 0xE9 && *(uint8_t *)TWE_S_IG_CMP_AT == 0xE9, "three sites patched");
    FAKES();

    int bad = 0; Res r;
    for (int i = 0; i < 3000; i++) { load(&cases_h[i]); run(cases_h[i].mode, &r); if (!same(&r, &ref_h[i])) { if (bad++ < 3) printf("  healthy mismatch case %d (n %d mode %u)\n", i, cases_h[i].n, cases_h[i].mode); } }
    CHECK(!bad && twe_ig_dead_count == 0 && twe_ig_overrun_count == 0,
          "guarded, 3000 healthy cases: call trace, return value, eax ebx esi edi esp, vector and maps identical to the original; guard never fired");

    int same_ok = 0, same_bad = 0, surv = 0, surv_bad = 0, dead_calls = 0;
    for (int i = 0; i < 3000; i++) {
        load(&cases_r[i]); run(cases_r[i].mode, &r);
        dead_calls += r.called_dead;
        if (!ref_r[i].crashed) { if (same(&r, &ref_r[i])) same_ok++; else if (same_bad++ < 3) printf("  mismatch where the original survived, case %d\n", i); }
        else {
            int ok = !r.crashed && (r.out[0] & 0xFF) == (r.alive ? 1u : 0u) && r.out[1] == 0x11111111u && r.out[2] == 0x22222222u && r.out[3] == 0x33333333u;
            if (ok) surv++; else if (surv_bad++ < 3) printf("  case %d: crashed %d al %u alive %d\n", i, r.crashed, r.out[0] & 0xFF, r.alive);
        }
    }
    CHECK(!same_bad, "guarded, removals during the loop, %d cases where the original survives: identical to the original", same_ok);
    CHECK(!surv_bad && surv == r_crash, "guarded, the %d cases where the original crashes: no crash, registers restored, returns 0 when the order was deleted and 1 when it is alive", surv);
    CHECK(dead_calls == 0, "guarded: no call into the engine after the order was deleted");

    LONG d0 = twe_ig_dead_count, o0 = twe_ig_overrun_count;
    Res r1; load(&one); run(0, &r1);
    CHECK(!r1.crashed && (r1.out[0] & 0xFF) == 0 && !r1.alive && r1.ntrace == 5 && r1.trace[4].kind == 'D' && !r1.called_dead && twe_ig_dead_count == d0 + 1,
          "guarded, the owner's crash: survives, returns 0 (order gone), stops after the one object, logs one event");
    Res r2; load(&two); run(0, &r2);
    CHECK(!r2.crashed && (r2.out[0] & 0xFF) == 1 && r2.alive && twe_ig_overrun_count == o0 + 1 && r2.vec[0] == 9 && r2.order[2] == r2.order[1] + 4,
          "guarded, order alive with a shrunk vector: survives, returns 1, the order keeps object 9, logs one event");
    printf("INFO guard events in this run: %ld deleted, %ld shrunk\n", twe_ig_dead_count, twe_ig_overrun_count);
    printf(failures ? "FAILED (%d)\n" : "ALL PASSED\n", failures);
    return failures != 0;
}
#endif

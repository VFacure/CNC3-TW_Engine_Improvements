/* PartitionPrefetch: hides the memory latency of the PartitionManager range query.
   Every range query of the simulation (splash damage, area effects, attribute modifiers, AI scans)
   ends in 0x98E360, which walks each quadtree cell's linked list of nodes. Per node the original loop
   loads node -> entry (node+4; an Object's partition interface, Object+0x6C) -> position (entry+4)
   -> geometry (entry+0xA8, through entry->vtbl[0]) one after the other, and the objects are spread
   over a 2 GB heap, so almost every load misses the cache: in the 8-AI captures the loop and its
   distance callbacks are 16-20 % of the main thread, sitting on exactly those loads.
   This patch leaves the loop and every callback untouched. It only calls a helper at the top of each
   iteration that runs ahead along the same list and asks the CPU to fetch the lines the loop will
   need a few iterations later (node, entry, position, geometry). Prefetches have no architectural
   effect, and the helper's own reads (node->next, node->entry, entry->position) are reads of memory
   the original loop itself reads in the same query, while the list cannot change: the callbacks
   reached from the loop are the four distance functions at 0xBC6194, the Object partition interface
   getters (0x72D8FC, 0x72D907), PartitionFilter::allow chains and a vector push_back of the result,
   none of which touches the partition lists. So the query returns the same objects, in the same
   order, with the same distances, computed by the same instructions: bit-identical by construction,
   and checked by tests/test_engine_partquery.c on the engine's own code. */
#include "twe.h"
#include <string.h>
#include <xmmintrin.h>

#define LOOP_AT    TWE_S_PQ_LOOP_AT     /* start of the per-cell list loop (TW 1.9: 0x98E373) */
#define LOOP_LEN   TWE_S_PQ_LOOP_LEN    /* 268 bytes, up to the code after the loop */
#define FIRST_JMP  TWE_S_PQ_FIRST_JMP   /* jmp +3 (first iteration skips the reload of ecx) */
#define HEAD_AT    TWE_S_PQ_HEAD_AT     /* loop head: mov ecx,[ebp+0x30]; mov eax,[esi] */
#define HEAD_NEXT  TWE_S_PQ_HEAD_NEXT
#define GEOM       (TWE_S_PQ_GEOM_OFF + 0x10)   /* entry -> geometry fields the distance functions read (TW +0xA8, KW +0xB4) */

static const char loop_sha[] = TWE_S_PQ_LOOP_SHA;

__attribute__((used)) uintptr_t twe_pq_resume = HEAD_NEXT;
static unsigned long long stat_steps, stat_restarts;

/* Two prefetchers, both purely advisory (a wrong address only wastes a prefetch):
   1. A lookahead along the live list. ring[k % RING] holds the node with sequence number k of the
      current walk; `cur` is the node being processed, `last` the furthest node whose next pointer has
      been followed. A node is requested D iterations ahead, its entry (object) D/2 ahead, its position
      and geometry P ahead. This chain can only advance one node per iteration.
   2. A per-cell memory of the addresses seen on the previous walk of the same cell (node, entry,
      position; first CAP nodes). Lists change slowly between queries, so those addresses let the
      helper request many nodes at once instead of one after another. It is never used for anything
      but prefetch hints, so stale addresses are harmless.
   Only the engine's main thread uses them; other threads get a one-node prefetch. */
#ifndef PQ_D
#define PQ_D 8
#endif
#ifndef PQ_P
#define PQ_P 2
#endif
enum { D = PQ_D, P = PQ_P, RING = 32, CAP = 64, NSLOT = 8192, AN = 12, AP = 6 };
static uintptr_t ring[RING];
static unsigned cur, last;
typedef struct { uintptr_t cell; unsigned n; uintptr_t a[CAP][3]; } Slot;
static Slot *slots, *cs;

static inline void pf(uintptr_t a) { _mm_prefetch((const char *)a, _MM_HINT_T0); }
static inline uintptr_t ld(uintptr_t a) { return *(volatile uintptr_t *)a; }
static inline void stage_entry(uintptr_t node) { uintptr_t e = ld(node + 4); pf(e); pf(e + GEOM); }
static inline void stage_pos(uintptr_t node) { uintptr_t e = ld(node + 4); pf(ld(e + 4)); }
static inline Slot *slot_of(uintptr_t cell) { return &slots[((uint32_t)(cell >> 3) * 2654435761u) >> 19 & (NSLOT - 1)]; }
static inline void cached_nodes(const Slot *s, unsigned k) { if (k < s->n) { pf(s->a[k][0]); pf(s->a[k][1]); } }
static inline void cached_data(const Slot *s, unsigned k) { if (k < s->n) { pf(s->a[k][2]); pf(s->a[k][1] + GEOM); } }

static inline DWORD tid(void) { DWORD t; __asm__("movl %%fs:0x24, %0" : "=r"(t)); return t; }   /* TEB ClientId.UniqueThread */

__attribute__((used)) void __cdecl twe_pq_step(uintptr_t node, uintptr_t cell) {
    if (tid() != twe_main_tid) { pf(ld(node + 0x14)); return; }
    stat_steps++;
    if (last > cur && ring[(cur + 1) & (RING - 1)] == node) {
        cur++;                                            /* the expected successor */
        uintptr_t tail = ring[last & (RING - 1)];
        if (last < cur + D) {                             /* extend by one node */
            uintptr_t nx = ld(tail + 0x14);
            if (nx) { ring[++last & (RING - 1)] = nx; pf(nx); }   /* nx == 0: end of list */
        }
        if (cs) { cached_nodes(cs, cur + AN); cached_data(cs, cur + AP); }
        if (cur + D / 2 <= last) stage_entry(ring[(cur + D / 2) & (RING - 1)]);
        if (cur + P <= last) stage_pos(ring[(cur + P) & (RING - 1)]);
    } else {
        /* A new list (or anything unexpected): restart at this node. */
        stat_restarts++;
        cs = slots ? slot_of(cell) : NULL;
        if (cs) {
            if (cs->cell != cell) { cs->cell = cell; cs->n = 0; }
            for (unsigned k = 1; k <= AN; k++) cached_nodes(cs, k);
            for (unsigned k = 1; k <= AP; k++) cached_data(cs, k);
        }
        cur = last = 0; ring[0] = node;
        for (uintptr_t p = node; last < D; ) {
            uintptr_t nx = ld(p + 0x14);
            if (!nx) break;
            ring[++last & (RING - 1)] = nx; pf(nx); p = nx;
        }
        for (unsigned k = 1; k <= last && k <= D / 2; k++) stage_entry(ring[k & (RING - 1)]);
        for (unsigned k = 1; k <= last && k <= P; k++) stage_pos(ring[k & (RING - 1)]);
    }
    if (cs && cur < CAP) {                                /* remember this node for the next walk */
        uintptr_t e = ld(node + 4);
        cs->a[cur][0] = node; cs->a[cur][1] = e; cs->a[cur][2] = ld(e + 4);
        if (cs->n <= cur) cs->n = cur + 1;
    }
}

/* Replaces the loop head 0x98E383 (5 bytes). ebx = the cell; ecx is reloaded from [ebp+0x30] as the
   original does; flags are dead here (0x98E388 is `test eax,eax`). */
__attribute__((naked)) static void head_stub(void) {
    __asm__ volatile("pushal\n\t"
                     "pushl %ebx\n\t"
                     "pushl 0x30(%ebp)\n\t"
                     "call _twe_pq_step\n\t"
                     "addl $8, %esp\n\t"
                     "popal\n\t"
                     "movl 0x30(%ebp), %ecx\n\t"
                     "movl (%esi), %eax\n\t"
                     "jmp *_twe_pq_resume");
}

static void patch(uintptr_t at, const uint8_t *bytes, unsigned n) {
    DWORD old; VirtualProtect((void *)at, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void *)at, bytes, n);
    VirtualProtect((void *)at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)at, n);
}

int twe_partquery_install(void) {
    if (twe_exe_kind != TWE_EXE_GAME) { twe_log("PartitionPrefetch: unknown exe, not installed"); return 0; }
    uint8_t h[32]; char hex[65];
    twe_sha256((const void *)LOOP_AT, LOOP_LEN, h); twe_hex(h, 32, hex);
    if (strcmp(hex, loop_sha)) { twe_log("PartitionPrefetch: code differs from " TWE_GAME_SHORT " (already patched?), not installed"); return 0; }
    slots = VirtualAlloc(NULL, sizeof(Slot) * NSLOT, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);   /* zeroed; NULL = lookahead only */
    uint8_t j[5] = { 0xE9, 0, 0, 0, 0 };
    int32_t rel = (int32_t)((uintptr_t)head_stub - (HEAD_AT + 5)); memcpy(j + 1, &rel, 4);
    patch(HEAD_AT, j, 5);
    /* The first iteration now enters at the head too (the reload of ecx from [ebp+0x30] is a no-op
       there: 0x98E378 just stored ecx to it). */
    const uint8_t first[2] = { 0xEB, 0x00 };
    patch(FIRST_JMP, first, 2);
    twe_log("PartitionPrefetch: installed");
    return 1;
}
void twe_partquery_stats(unsigned long long *steps, unsigned long long *restarts) { *steps = stat_steps; *restarts = stat_restarts; }

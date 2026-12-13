/* PartitionQueryFast: the closest-object search and the all-objects scan of the PartitionManager, same results.

   In the late-game test battle the AI's "closest object within this radius that passes these filters" query
   (PartitionManager 0x98A782 -> 0x98ED1F; one AI caller, 0x7D1BBD, alone is about 16 % of the main thread) and
   the scan over every object (0x98F3C2) are the largest part of the map search that is left once the
   broadphase pair table is fixed (BroadphasePairHash). Their own costs, in % of the main thread:
   - the search's priority queue, the Dinkumware heap routines push 0x98E5C2, adjust 0x98E60B, push_heap
     0x98E6BF and pop_heap 0x98E6F3: about 4.4 %. Every move of a 24-byte queue entry is a `rep movsd`, which
     costs far more than six plain moves on this CPU, and push_heap/pop_heap divide by 24 with `idiv`;
   - the search's per-object loop (0x98EF93..0x98F0E6) and the distance callbacks it calls: about 10 %, waiting
     on node -> entry -> position loads that miss the cache (objects are spread over the heap);
   - the all-objects scan's loop (0x98F3E3..0x98F412): about 4 %, same pattern.

   This feature
   1. replaces the four heap routines by C versions of the same algorithm (same comparisons on the same int
      keys, same tie handling, same final layout of the heap), so the queue pops the same entries in the same
      order;
   2. calls a prefetch helper at the top of each of the two loops. It runs ahead along the same list and asks
      the CPU for the nodes, entries and positions the loop will read a few iterations later. Prefetches have no
      architectural effect; the helper's own reads (node->next, node->entry, entry->position) are reads the loop
      itself makes during the same query, and nothing the loops call modifies the lists (the distance
      functions, the entry's object/geometry getters and the filters only read).
   So the queries return the same object with the same distance: bit-exact, no single-player gate needed.
   Checked by tests/test_engine_partfast.c against the engine's own routines. */
#include "twe.h"
#include <string.h>
#include <xmmintrin.h>

#ifndef TWE_GAME_KW
#define PF_PUSHUP   0x98E5C2u   /* _Push_heap(first, hole, top, val, pred), cdecl */
#define PF_ADJUST   0x98E60Bu   /* _Adjust_heap(first, hole, bottom, val, pred), cdecl */
#define PF_PUSHHEAP 0x98E6BFu   /* push_heap(first, last, pred), cdecl */
#define PF_POPHEAP  0x98E6F3u   /* _Pop_heap(first, last, dest, val, pred), cdecl */
#define PF_CL_AT    0x98EF93u   /* closest search, top of the per-object loop (esi = node, next at +0x14) */
#define PF_CL_NEXT  0x98EF9Au
#define PF_AS_AT    0x98F3E3u   /* all-objects scan, top of its loop (esi = node, next at +0x0C) */
#define PF_AS_NEXT  0x98F3E8u
#endif

typedef struct { int32_t key; uint32_t v[5]; } Item;   /* the queue entry: an int priority and 20 bytes */

/* Dinkumware _Push_heap: move val up from hole while its parent's key is smaller. */
__attribute__((used)) void __cdecl twe_pf_pushup(Item *first, int hole, int top, Item val, int pred) {
    (void)pred;
    int parent = (hole - 1) / 2;
    while (top < hole && first[parent].key < val.key) { first[hole] = first[parent]; hole = parent; parent = (hole - 1) / 2; }
    first[hole] = val;
}
/* _Adjust_heap: move the hole down to a leaf along the larger children (the left one on a tie), then push val up. */
__attribute__((used)) void __cdecl twe_pf_adjust(Item *first, int hole, int bottom, Item val, int pred) {
    int top = hole, child = 2 * hole + 2;
    while (child < bottom) {
        if (first[child].key < first[child - 1].key) child--;
        first[hole] = first[child]; hole = child; child = 2 * child + 2;
    }
    if (child == bottom) { first[hole] = first[bottom - 1]; hole = bottom - 1; }
    twe_pf_pushup(first, hole, top, val, pred);
}
__attribute__((used)) void __cdecl twe_pf_pushheap(Item *first, Item *last, int pred) {
    twe_pf_pushup(first, (int)(last - first) - 1, 0, last[-1], pred);
}
__attribute__((used)) void __cdecl twe_pf_popheap(Item *first, Item *last, Item *dest, Item val, int pred) {
    *dest = *first;
    twe_pf_adjust(first, 0, (int)(last - first), val, pred);
}

/* Lookahead along a singly linked list of partition nodes {+4 entry, +next_off next}; entry+4 = position.
   ring[k % RING] holds the node with sequence number k of the current walk; `cur` is the node being processed,
   `last` the furthest node reached. Nodes are requested D ahead, entries D/2 ahead, positions P ahead. */
enum { D = 8, P = 2, RING = 16 };
typedef struct { uintptr_t ring[RING]; unsigned cur, last; } Walk;
static Walk w_cl, w_as;
static unsigned long long stat_cl, stat_as;

static inline void pf(uintptr_t a) { _mm_prefetch((const char *)a, _MM_HINT_T0); }
static inline uintptr_t ld(uintptr_t a) { return *(volatile uintptr_t *)a; }
static inline DWORD tid(void) { DWORD t; __asm__("movl %%fs:0x24, %0" : "=r"(t)); return t; }

static inline void step(Walk *w, uintptr_t node, unsigned nx_off) {
    if (w->last > w->cur && w->ring[(w->cur + 1) & (RING - 1)] == node) {
        w->cur++;
        if (w->last < w->cur + D) {
            uintptr_t nx = ld(w->ring[w->last & (RING - 1)] + nx_off);
            if (nx) { w->ring[++w->last & (RING - 1)] = nx; pf(nx); }
        }
    } else {                                   /* a new list: restart here */
        w->cur = w->last = 0; w->ring[0] = node;
        for (uintptr_t p = node; w->last < D; ) {
            uintptr_t nx = ld(p + nx_off);
            if (!nx) break;
            w->ring[++w->last & (RING - 1)] = nx; pf(nx); p = nx;
        }
        for (unsigned k = 1; k <= w->last && k < D / 2; k++) { uintptr_t e = ld(w->ring[k & (RING - 1)] + 4); pf(e); }
        for (unsigned k = 1; k <= w->last && k < P; k++) pf(ld(ld(w->ring[k & (RING - 1)] + 4) + 4));
    }
    if (w->cur + D / 2 <= w->last) { uintptr_t e = ld(w->ring[(w->cur + D / 2) & (RING - 1)] + 4); pf(e); pf(e + TWE_S_PQ_GEOM_OFF + 0x10); }
    if (w->cur + P <= w->last) pf(ld(ld(w->ring[(w->cur + P) & (RING - 1)] + 4) + 4));
}
__attribute__((used)) void __cdecl twe_pf_step_cl(uintptr_t node) { if (tid() == twe_main_tid) { stat_cl++; step(&w_cl, node, 0x14); } }
__attribute__((used)) void __cdecl twe_pf_step_as(uintptr_t node) { if (tid() == twe_main_tid) { stat_as++; step(&w_as, node, 0x0C); } }

__attribute__((used)) uintptr_t twe_pf_cl_resume = 0, twe_pf_as_resume = 0;
/* closest search: replaces `fld dword [ebp+0xC]; push ecx; fstp dword [esp]` (7 bytes); flags are dead there. */
__attribute__((naked, unused)) static void cl_stub(void) {   /* unused only in the KW build */
    __asm__ volatile("pushal\n\tpushl %esi\n\tcall _twe_pf_step_cl\n\taddl $4, %esp\n\tpopal\n\t"
                     "flds 0xC(%ebp)\n\tpushl %ecx\n\tfstps (%esp)\n\tjmp *_twe_pf_cl_resume");
}
/* all-objects scan: replaces `mov ecx,[esi+4]; mov eax,[ecx]` (5 bytes); flags are dead there. */
__attribute__((naked, unused)) static void as_stub(void) {
    __asm__ volatile("pushal\n\tpushl %esi\n\tcall _twe_pf_step_as\n\taddl $4, %esp\n\tpopal\n\t"
                     "movl 4(%esi), %ecx\n\tmovl (%ecx), %eax\n\tjmp *_twe_pf_as_resume");
}

static void patch(uintptr_t at, const uint8_t *bytes, unsigned n) {
    DWORD old; VirtualProtect((void *)at, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void *)at, bytes, n);
    VirtualProtect((void *)at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)at, n);
}
__attribute__((unused)) static void put_jmp(uintptr_t at, void *to, unsigned len) {
    uint8_t b[8] = { 0xE9 };
    int32_t rel = (int32_t)((uintptr_t)to - (at + 5)); memcpy(b + 1, &rel, 4);
    for (unsigned i = 5; i < len; i++) b[i] = 0x90;
    patch(at, b, len);
}

#ifndef TWE_GAME_KW
/* The replaced code, byte for byte (TW 1.9). */
static const uint8_t pushup_bytes[] = { 0x55,0x8b,0xec,0x53,0x8b,0x5d,0x08,0x56,0x57,0x8b,0x7d,0x0c,0x8d,0x47,0xff,0xeb,0x1c,0x8b,0xc8,0x6b,0xc9,
    0x18,0x8d,0x34,0x19,0x8b,0x0e,0x3b,0x4d,0x14,0x7d,0x17,0x6b,0xff,0x18,0x03,0xfb,0x6a,0x06,0x59,0xf3,0xa5,0x8b,0xf8,0x48,0x99,0x2b,0xc2,0xd1,
    0xf8,0x3b,0x7d,0x10,0x7f,0xda,0x6b,0xff,0x18,0x6a,0x06,0x59,0x03,0xfb,0x8d,0x75,0x14,0xf3,0xa5,0x5f,0x5e,0x5b,0x5d,0xc3 };
static const uint8_t adjust_bytes[] = { 0x55,0x8b,0xec,0x8b,0x55,0x0c,0x53,0x8b,0x5d,0x08,0x56,0x57,0x89,0x55,0x0c,0x8d,0x44,0x12,0x02,0xeb,0x28,
    0x8b,0xc8,0x6b,0xc9,0x18,0x03,0xcb,0x8b,0x31,0x3b,0x71,0xe8,0x7d,0x01,0x48,0x8b,0xf0,0x6b,0xf6,0x18,0x8b,0xfa,0x6b,0xff,0x18,0x03,0xf3,0x6a,
    0x06,0x03,0xfb,0x59,0x8b,0xd0,0xf3,0xa5,0x8d,0x44,0x00,0x02,0x3b,0x45,0x10,0x7c,0xd3,0x75,0x18,0x8b,0xc8,0x6b,0xc9,0x18,0x8b,0xfa,0x6b,0xff,
    0x18,0x8d,0x74,0x19,0xe8,0x6a,0x06,0x03,0xfb,0x59,0xf3,0xa5,0x8d,0x50,0xff,0xff,0x75,0x2c,0x8d,0x75,0x14,0x83,0xec,0x18,0x6a,0x06,0x59,0x8b,
    0xfc,0xff,0x75,0x0c,0xf3,0xa5,0x52,0x53,0xe8,0x41,0xff,0xff,0xff,0x83,0xc4,0x28,0x5f,0x5e,0x5b,0x5d,0xc3 };
static const uint8_t pushheap_bytes[] = { 0x8b,0x44,0x24,0x08,0x56,0x57,0xff,0x74,0x24,0x14,0x8d,0x70,0xe8,0x2b,0x44,0x24,0x10,0x83,0xec,0x18,
    0x6a,0x06,0x59,0x8b,0xfc,0x6a,0x00,0x6a,0x18,0x99,0xf3,0xa5,0x59,0xf7,0xf9,0x48,0x50,0xff,0x74,0x24,0x30,0xe8,0xd5,0xfe,0xff,0xff,0x83,0xc4,
    0x28,0x5f,0x5e,0xc3 };
static const uint8_t popheap_bytes[] = { 0x55,0x8b,0xec,0x8b,0x45,0x0c,0x2b,0x45,0x08,0x56,0x8b,0x75,0x08,0x57,0x8b,0x7d,0x10,0x6a,0x06,0x59,
    0xff,0x75,0x2c,0xf3,0xa5,0x83,0xec,0x18,0x6a,0x06,0x59,0x8b,0xfc,0x6a,0x18,0x8d,0x75,0x14,0xf3,0xa5,0x59,0x99,0xf7,0xf9,0x50,0x6a,0x00,0xff,
    0x75,0x08,0xe8,0xe1,0xfe,0xff,0xff,0x83,0xc4,0x28,0x5f,0x5e,0x5d };
static const uint8_t cl_bytes[] = { 0xd9,0x45,0x0c,0x51,0xd9,0x1c,0x24 };
static const uint8_t as_bytes[] = { 0x8b,0x4e,0x04,0x8b,0x01 };
#endif

int twe_partfast_install(void) {
#ifdef TWE_GAME_KW
    twe_log("PartitionQueryFast: Tiberium Wars only, not installed"); return 0;
#else
    if (twe_exe_kind != TWE_EXE_GAME) { twe_log("PartitionQueryFast: unknown exe, not installed"); return 0; }
    if (memcmp((void *)PF_PUSHUP, pushup_bytes, sizeof pushup_bytes) || memcmp((void *)PF_ADJUST, adjust_bytes, sizeof adjust_bytes) ||
        memcmp((void *)PF_PUSHHEAP, pushheap_bytes, sizeof pushheap_bytes) || memcmp((void *)PF_POPHEAP, popheap_bytes, sizeof popheap_bytes) ||
        memcmp((void *)PF_CL_AT, cl_bytes, sizeof cl_bytes) || memcmp((void *)PF_AS_AT, as_bytes, sizeof as_bytes)) {
        twe_log("PartitionQueryFast: code differs from " TWE_GAME_SHORT " (already patched?), not installed"); return 0;
    }
    twe_pf_cl_resume = PF_CL_NEXT; twe_pf_as_resume = PF_AS_NEXT;
    put_jmp(PF_PUSHUP, (void *)twe_pf_pushup, 5);
    put_jmp(PF_ADJUST, (void *)twe_pf_adjust, 5);
    put_jmp(PF_PUSHHEAP, (void *)twe_pf_pushheap, 5);
    put_jmp(PF_POPHEAP, (void *)twe_pf_popheap, 5);
    put_jmp(PF_CL_AT, (void *)cl_stub, 7);
    put_jmp(PF_AS_AT, (void *)as_stub, 5);
    twe_log("PartitionQueryFast: installed");
    return 1;
#endif
}
void twe_partfast_stats(unsigned long long *closest_steps, unsigned long long *scan_steps) { *closest_steps = stat_cl; *scan_steps = stat_as; }

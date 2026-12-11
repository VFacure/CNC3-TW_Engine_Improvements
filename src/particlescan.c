/* ParticleBucketScan: removes a quadratic scan from the GPU particle renderer.
   GPUParticleSystemStorageModule (0x7570B6, called once per storage node by GpuDrawModule::v7 at
   0x75DB83, for i = 0..count-1 in each effect pass) refills a node's vertex buffer when it is dirty.
   To find that node's particles it walks every particle of every particle system and keeps those
   whose +0x54 field is the node (loop 0x757149..0x7571A1), so the cost is nodes x particles and
   grows through a match (0.6 % -> 3.8 % of the main thread over the owner's 1v1 captures).
   Here the same loop is replaced by a lookup in an index built in one pass over the same lists, in
   the same order. For each node, the same particles are passed to the same vertex writer (0x74B434,
   which only reads the particle and writes its slot) in the same order with the same destination
   (base + p[+0x58] * this[+0x28] * 0x28, 32-bit arithmetic), so the vertex buffers are identical.
   The index is rebuilt at the start of every node sequence (call with i == 0), so it never outlives
   the caller's loop, inside which only Direct3D calls run (no particle is created, moved or freed).
   Rendering only; no simulation state is read or written. */
#include "twe.h"
#include <string.h>

#define SCAN_AT    TWE_S_PS_SCAN_AT
#define SCAN_END   TWE_S_PS_SCAN_END
#define CALL_AT    TWE_S_PS_CALL_AT
#define STORAGE_FN TWE_S_PS_STORAGE_FN
#define FILL_FN    TWE_S_PS_FILL_FN

static const uint8_t scan_bytes[88] = TWE_S_PS_SCAN_BYTES;
static const uint8_t call_bytes[5] = TWE_S_PS_CALL_BYTES;   /* call STORAGE_FN */


__attribute__((used)) volatile uint32_t twe_pscan_gen = 1;
__attribute__((used)) uintptr_t twe_pscan_resume = SCAN_END, twe_pscan_storage = STORAGE_FN;
static uint32_t built_gen;
static uint8_t *built_self, *built_mgr;
static unsigned long long stat_fills, stat_builds;

/* Index: particles in scan order, chained per node; open-addressing table node -> first/last. */
typedef struct { uintptr_t node; int head, tail; } Bucket;
static uintptr_t *parts; static int *next_; static unsigned nparts, cap_parts, cap_next;
static Bucket *tab; static unsigned cap_tab, built_mask_;

static void call_fill(uint8_t *self, uintptr_t p, uint8_t *dest) {
    /* thiscall 0x74B434(this = self; p, dest); callee pops 8 bytes. It uses x87 (balanced) and xmm0/xmm1. */
    __asm__ volatile("pushl %2\n\tpushl %1\n\tcall *%3"
                     : "+c"(self) : "r"(p), "r"(dest), "r"((uintptr_t)FILL_FN)
                     : "eax", "edx", "memory", "cc", "xmm0", "xmm1");
}
static uint8_t *dest_of(uint8_t *self, uintptr_t p, uint8_t *base) {
    uint32_t off = *(uint32_t *)(p + 0x58) * *(uint32_t *)(self + 0x28) * 0x28u;
    return (uint8_t *)((uintptr_t)base + off);
}
/* The original loop, kept for when the index cannot be allocated. */
static void scan_direct(uint8_t *self, uint8_t *mgr, uintptr_t node, uint8_t *base) {
    for (uintptr_t *s = *(uintptr_t **)(mgr + 8), *se = *(uintptr_t **)(mgr + 0xC); s != se; s++) {
        uint8_t *sys = (uint8_t *)*s;
        for (uintptr_t *q = *(uintptr_t **)(sys + 0x18), *qe = *(uintptr_t **)(sys + 0x1C); q != qe; q++)
            if (*(uintptr_t *)(*q + 0x54) == node) call_fill(self, *q, dest_of(self, *q, base));
    }
}
static int grow(void **p, unsigned *cap, unsigned need, size_t elem) {
    if (need <= *cap) return 1;
    unsigned c = *cap ? *cap : 1024; while (c < need) c *= 2;
    void *n = *p ? HeapReAlloc(GetProcessHeap(), 0, *p, (SIZE_T)c * elem) : HeapAlloc(GetProcessHeap(), 0, (SIZE_T)c * elem);
    if (!n) return 0;
    *p = n; *cap = c; return 1;
}
static unsigned hash(uintptr_t v, unsigned mask) { return (unsigned)((v >> 3) * 2654435761u) & mask; }
static int build(uint8_t *mgr) {
    unsigned n = 0;
    for (uintptr_t *s = *(uintptr_t **)(mgr + 8), *se = *(uintptr_t **)(mgr + 0xC); s != se; s++) {
        uint8_t *sys = (uint8_t *)*s;
        n += (unsigned)(*(uintptr_t **)(sys + 0x1C) - *(uintptr_t **)(sys + 0x18));
    }
    if (!grow((void **)&parts, &cap_parts, n + 1, sizeof *parts) || !grow((void **)&next_, &cap_next, n + 1, sizeof *next_)) return 0;
    unsigned want = 64; while (want < 2 * n + 2) want *= 2;
    if (!grow((void **)&tab, &cap_tab, want, sizeof *tab)) return 0;
    unsigned mask = want - 1;
    memset(tab, 0, (size_t)want * sizeof *tab);
    nparts = 0;
    for (uintptr_t *s = *(uintptr_t **)(mgr + 8), *se = *(uintptr_t **)(mgr + 0xC); s != se; s++) {
        uint8_t *sys = (uint8_t *)*s;
        for (uintptr_t *q = *(uintptr_t **)(sys + 0x18), *qe = *(uintptr_t **)(sys + 0x1C); q != qe; q++) {
            uintptr_t p = *q, node = *(uintptr_t *)(p + 0x54);
            int i = (int)nparts++; parts[i] = p; next_[i] = -1;
            unsigned h = hash(node, mask);
            while (tab[h].node && tab[h].node != node) h = (h + 1) & mask;
            if (!tab[h].node) { tab[h].node = node; tab[h].head = tab[h].tail = i; }
            else { next_[tab[h].tail] = i; tab[h].tail = i; }
        }
    }
    built_mask_ = mask;
    return 1;
}

__attribute__((used)) void __cdecl twe_pscan_fill(uint8_t *self, uintptr_t node, uint8_t *base) {
    uint8_t *mgr = *(uint8_t **)(self + 0x14);
    if (built_gen != twe_pscan_gen || built_self != self || built_mgr != mgr) {
        if (!build(mgr)) { built_gen = 0; scan_direct(self, mgr, node, base); return; }
        built_gen = twe_pscan_gen; built_self = self; built_mgr = mgr; stat_builds++;
    }
    stat_fills++;
    if (!node) { scan_direct(self, mgr, node, base); return; }   /* 0 marks an empty table slot */
    unsigned h = hash(node, built_mask_);
    while (tab[h].node && tab[h].node != node) h = (h + 1) & built_mask_;
    if (!tab[h].node) return;
    for (int i = tab[h].head; i >= 0; i = next_[i]) call_fill(self, parts[i], dest_of(self, parts[i], base));
}

/* Replaces 0x757149: the memset's three arguments are still on the stack (the original pops them
   at 0x757152). Registers: ebx = node, esi = slot, [ebp-4] = this, [ebp-8] = locked buffer base.
   Continues at 0x7571A1 with ebx, esi (and ebp) intact, as the original loop leaves them. */
__attribute__((naked)) static void scan_stub(void) {
    __asm__ volatile("addl $12, %esp\n\t"
                     "pushal\n\t"
                     "pushl -8(%ebp)\n\t"
                     "pushl %ebx\n\t"
                     "pushl -4(%ebp)\n\t"
                     "call _twe_pscan_fill\n\t"
                     "addl $12, %esp\n\t"
                     "popal\n\t"
                     "jmp *_twe_pscan_resume");
}
/* Replaces the target of the call at 0x75DB83: a new node sequence starts when i == 0. */
__attribute__((naked)) static void seq_stub(void) {
    __asm__ volatile("cmpl $0, 4(%esp)\n\t"
                     "jne 1f\n\t"
                     "incl _twe_pscan_gen\n"
                     "1:\n\t"
                     "jmp *_twe_pscan_storage");
}

static void patch(uintptr_t at, const uint8_t *bytes, unsigned n) {
    DWORD old; VirtualProtect((void *)at, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void *)at, bytes, n);
    VirtualProtect((void *)at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)at, n);
}

int twe_particlescan_install(void) {
    if (twe_exe_kind != TWE_EXE_GAME) { twe_log("ParticleBucketScan: unknown exe, not installed"); return 0; }
    if (memcmp((void *)SCAN_AT, scan_bytes, sizeof scan_bytes) || memcmp((void *)CALL_AT, call_bytes, sizeof call_bytes)) {
        twe_log("ParticleBucketScan: code differs from " TWE_GAME_SHORT " (already patched?), not installed"); return 0;
    }
    uint8_t j[6] = { 0xE9, 0, 0, 0, 0, 0x90 };
    int32_t rel = (int32_t)((uintptr_t)scan_stub - (SCAN_AT + 5)); memcpy(j + 1, &rel, 4);
    uint8_t c[5] = { 0xE8, 0, 0, 0, 0 };
    rel = (int32_t)((uintptr_t)seq_stub - (CALL_AT + 5)); memcpy(c + 1, &rel, 4);
    patch(CALL_AT, c, 5);          /* first, so the sequence counter is live before the loop moves */
    patch(SCAN_AT, j, 6);
    twe_log("ParticleBucketScan: installed");
    return 1;
}
void twe_particlescan_stats(unsigned long long *fills, unsigned long long *builds) { *fills = stat_fills; *builds = stat_builds; }

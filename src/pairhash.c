/* BroadphasePairHash: a bigger hash table for the collision broadphase's pair cache.

   The engine keeps every object's bounding box in three sorted endpoint lists (sweep and prune, the update
   is 0x98FAF8). Each pair of objects whose boxes overlap on at least one axis has an entry in a hash table
   inside the manager (manager+0x18): 11131 chained buckets, key (idA << 16) + idB, chain link at entry+0x30,
   back pointer to the link that points at it at entry+0x2C. Whenever an object moves, the update drops all
   its pairs and rebuilds them while it re-sorts the object's six endpoints, and each endpoint swap looks a
   pair up in that table. In a late game with several hundred units the table holds far more pairs than
   it has buckets, the chains get long, and walking them (one cache miss per entry) is about 11 % of the
   main thread (0x99017E alone 9 %).

   This feature leaves the table's entries, its free list and every line of the update alone and only gives
   the table more buckets: 2^18 of them in a separate array. The five places in the update that turn a key
   into a bucket (`xor edx,edx; mov edi,11131; div edi`, then [ebx+edx*4+0x18]) call a stub instead, which
   returns the "index" whose address [ebx+index*4+0x18] lands on the right bucket of the big array (32-bit
   address arithmetic wraps, and both addresses are 4-aligned). The update then reads, links and stores the
   bucket exactly as before. The three helpers that touch every bucket (construct 0x98F721, clear 0x98F747,
   destroy 0x98FA0C) are replaced by versions that do the same work on both arrays. Removing an entry
   (0x98F77A) goes through the entry's own back pointer, so it needs no change.

   Why the results are identical: a lookup returns the one entry with that key (keys are unique), whichever
   bucket it hangs in; nothing iterates this table in bucket order except clear (which only moves entries to
   the free list) and destroy (which frees them). The order in which pairs are created, counted, handed to
   the overlap table (manager+0xAE10, unchanged) and reported to the objects is the update's own and does
   not change. Checked by tests/test_engine_pairhash.c, which runs the engine's own update on moving boxes
   with and without the feature and compares every collision callback. */
#include "twe.h"
#include <string.h>

#ifndef TWE_GAME_KW
#define PH_UPDATE_SITES { 0x98FCB0u, 0x98FE90u, 0x99016Cu, 0x990313u, 0x9904DCu }
#define PH_INIT_FN      0x98F721u   /* thiscall(table): zero buckets, iterator and free list; returns table */
#define PH_CLEAR_FN     0x98F747u   /* thiscall(table): every entry to the free list */
#define PH_DESTROY_FN   0x98FA0Cu   /* thiscall(table): free every chain and the free list */
#define PH_FREE_CHAIN   0x990716u   /* thiscall(table; head) ret 4: frees a chain */
#else
/* Kane's Wrath: the feature never installs, so its stubs and the TW 1.9 byte tables go unused there. */
#define PH_FREE_CHAIN   0u
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wunused-const-variable"
#endif

enum { OLD_N = 11131, FREE_OFF = 0xADEC, IT_OFF = 0xADF0, IT2_OFF = 0xADF4,
       BITS = 18, NB = 1u << BITS, MAXT = 8, NEXT = 0x30, BACK = 0x2C };

typedef struct { uintptr_t table; uint32_t *b; } Inst;
static Inst inst[MAXT];
static Inst *last;
static unsigned long long stat_tables, stat_migrated, stat_fallback;

static inline uint32_t key_of(uintptr_t e) { return (*(uint32_t *)(e + 8) << 16) + *(uint32_t *)(e + 0xC); }
static inline uint32_t hash(uint32_t key) { return (key * 0x9E3779B1u) >> (32 - BITS); }
static inline uintptr_t old_bucket(uintptr_t t, uint32_t key) { return t + (key % OLD_N) * 4; }

/* Pushes entry e at the head of the chain whose head pointer is at `slot` (as the update does). */
static void link_head(uintptr_t slot, uintptr_t e) {
    uintptr_t h = *(uintptr_t *)slot;
    *(uintptr_t *)(e + BACK) = slot;
    *(uintptr_t *)(e + NEXT) = h;
    if (h) *(uintptr_t *)(h + BACK) = e + NEXT;
    *(uintptr_t *)slot = e;
}

static Inst *find(uintptr_t table) {
    if (last && last->table == table) return last;
    for (unsigned i = 0; i < MAXT; i++) if (inst[i].table == table) return last = &inst[i];
    return NULL;
}

/* A table seen for the first time: give it a big array and move whatever already hangs in its own buckets
   (normally nothing: the construct helper runs first). NULL when out of slots or memory: the table then keeps
   its own buckets, which the stub keeps using (the original behaviour). */
static Inst *create(uintptr_t table) {
    Inst *s = NULL;
    for (unsigned i = 0; i < MAXT && !s; i++) if (!inst[i].table) s = &inst[i];
    if (!s) { stat_fallback++; return NULL; }
    uint32_t *b = VirtualAlloc(NULL, NB * 4, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!b) { stat_fallback++; return NULL; }
    s->table = table; s->b = b; stat_tables++;
    for (unsigned i = 0; i < OLD_N; i++) {
        uintptr_t slot = table + i * 4, e;
        while ((e = *(uintptr_t *)slot)) {
            uintptr_t nx = *(uintptr_t *)(e + NEXT);
            *(uintptr_t *)slot = nx; if (nx) *(uintptr_t *)(nx + BACK) = slot;
            link_head((uintptr_t)&b[hash(key_of(e))], e); stat_migrated++;
        }
    }
    return last = s;
}

/* The bucket (address of its head pointer) for key in table. */
__attribute__((used)) uintptr_t __cdecl twe_ph_bucket(uintptr_t table, uint32_t key) {
    Inst *s = find(table);
    if (!s) s = create(table);
    return s ? (uintptr_t)&s->b[hash(key)] : old_bucket(table, key);
}

/* Replaces `xor edx,edx; mov edi,11131; div edi` (9 bytes) with a call: eax = key, ebx = manager (table at
   ebx+0x18). Out: edx = the index the next instruction scales ([ebx+edx*4+0x18] = the bucket), eax = key / 11131
   and edi = 11131 as after the original div; every other register is kept. */
__attribute__((naked)) static void bucket_stub(void) {
    __asm__ volatile(
        "pushl %ecx\n\t"
        "pushl %eax\n\t"                 /* key, kept for the quotient */
        "leal 0x18(%ebx), %ecx\n\t"
        "pushl %eax\n\t"
        "pushl %ecx\n\t"
        "call _twe_ph_bucket\n\t"
        "addl $8, %esp\n\t"
        "subl %ebx, %eax\n\t"
        "subl $0x18, %eax\n\t"
        "shrl $2, %eax\n\t"              /* index * 4 == bucket - (ebx + 0x18) modulo 2^32 */
        "movl %eax, %ecx\n\t"
        "popl %eax\n\t"
        "xorl %edx, %edx\n\t"
        "movl $11131, %edi\n\t"
        "divl %edi\n\t"
        "movl %ecx, %edx\n\t"
        "popl %ecx\n\t"
        "ret");
}

/* construct: the original zeroes the buckets, the iterator and the free list. A table constructed again at the
   address of a dead one (its destroy may not have run) starts with an empty big array. */
__attribute__((used)) uintptr_t __cdecl twe_ph_init(uintptr_t t) {
    memset((void *)t, 0, OLD_N * 4);
    *(uint32_t *)(t + IT_OFF) = 0; *(uint32_t *)(t + IT2_OFF) = 0; *(uint32_t *)(t + FREE_OFF) = 0;
    Inst *s = find(t);
    if (s) memset(s->b, 0, NB * 4);
    return t;
}
/* clear: every chain to the free list, entry by entry in chain order, then the bucket is emptied. */
static void clear_buckets(uintptr_t t, uint32_t *b, unsigned n) {
    for (unsigned i = 0; i < n; i++) {
        uintptr_t e = b[i];
        if (!e) continue;
        do {
            uintptr_t nx = *(uintptr_t *)(e + NEXT);
            *(uintptr_t *)(e + NEXT) = *(uintptr_t *)(t + FREE_OFF);
            *(uintptr_t *)(t + FREE_OFF) = e;
            e = nx;
        } while (e);
        b[i] = 0;
    }
}
__attribute__((used)) void __cdecl twe_ph_clear(uintptr_t t) {
    clear_buckets(t, (uint32_t *)t, OLD_N);
    Inst *s = find(t);
    if (s) clear_buckets(t, s->b, NB);
}
/* destroy: the engine's own chain free for every bucket, then for the free list; the big array goes back. */
typedef void (__attribute__((thiscall)) *FreeChain)(uintptr_t t, uintptr_t head);
__attribute__((used)) void __cdecl twe_ph_destroy(uintptr_t t) {
    FreeChain fc = (FreeChain)PH_FREE_CHAIN;
    for (unsigned i = 0; i < OLD_N; i++) fc(t, *(uintptr_t *)(t + i * 4));
    Inst *s = find(t);
    if (s) {
        for (unsigned i = 0; i < NB; i++) if (s->b[i]) fc(t, s->b[i]);
        VirtualFree(s->b, 0, MEM_RELEASE);
        if (last == s) last = NULL;
        s->table = 0; s->b = NULL;
    }
    fc(t, *(uintptr_t *)(t + FREE_OFF));
}
__attribute__((naked)) static void init_thunk(void) {
    __asm__ volatile("pushl %ecx\n\tcall _twe_ph_init\n\taddl $4, %esp\n\tret");
}
__attribute__((naked)) static void clear_thunk(void) {
    __asm__ volatile("pushl %ecx\n\tcall _twe_ph_clear\n\taddl $4, %esp\n\tret");
}
__attribute__((naked)) static void destroy_thunk(void) {
    __asm__ volatile("pushl %ecx\n\tcall _twe_ph_destroy\n\taddl $4, %esp\n\tret");
}

static void patch(uintptr_t at, const uint8_t *bytes, unsigned n) {
    DWORD old; VirtualProtect((void *)at, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void *)at, bytes, n);
    VirtualProtect((void *)at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)at, n);
}
static void put_rel(uintptr_t at, uint8_t op, void *to, unsigned len) {   /* call/jmp rel32, padded with a nop */
    uint8_t b[16] = { op };
    int32_t rel = (int32_t)((uintptr_t)to - (at + 5)); memcpy(b + 1, &rel, 4);
    static const uint8_t nop4[4] = { 0x0F, 0x1F, 0x40, 0x00 };
    if (len == 9) memcpy(b + 5, nop4, 4);
    patch(at, b, len);
}

/* The code this feature replaces, byte for byte (TW 1.9). */
static const uint8_t div_bytes[9] = { 0x33, 0xD2, 0xBF, 0x7B, 0x2B, 0x00, 0x00, 0xF7, 0xF7 };
static const uint8_t init_bytes[0x26] = { 0x8B,0xD1,0x83,0xA2,0xF0,0xAD,0x00,0x00,0x00,0x83,0xA2,0xF4,0xAD,0x00,0x00,0x00,0x57,0x33,0xC0,
    0xB9,0x7B,0x2B,0x00,0x00,0x8B,0xFA,0xF3,0xAB,0x21,0x82,0xEC,0xAD,0x00,0x00,0x8B,0xC2,0x5F,0xC3 };
static const uint8_t clear_bytes[0x33] = { 0x53,0x56,0x57,0x33,0xFF,0x8B,0x04,0xB9,0x85,0xC0,0x74,0x16,0x8D,0x91,0xEC,0xAD,0x00,0x00,
    0x8B,0x70,0x30,0x85,0xF6,0x8B,0x1A,0x89,0x58,0x30,0x89,0x02,0x8B,0xC6,0x75,0xF0,0x83,0x24,0xB9,0x00,0x47,0x81,0xFF,0x7B,0x2B,
    0x00,0x00,0x72,0xD6,0x5F,0x5E,0x5B,0xC3 };
static const uint8_t destroy_bytes[0x29] = { 0x56,0x57,0x8B,0xF1,0x33,0xFF,0xFF,0x34,0xBE,0x8B,0xCE,0xE8,0xFA,0x0C,0x00,0x00,0x47,
    0x81,0xFF,0x7B,0x2B,0x00,0x00,0x72,0xED,0xFF,0xB6,0xEC,0xAD,0x00,0x00,0x8B,0xCE,0xE8,0xE4,0x0C,0x00,0x00,0x5F,0x5E,0xC3 };

int twe_pairhash_install(void) {
#ifdef TWE_GAME_KW
    twe_log("BroadphasePairHash: Tiberium Wars only, not installed"); return 0;
#else
    if (twe_exe_kind != TWE_EXE_GAME) { twe_log("BroadphasePairHash: unknown exe, not installed"); return 0; }
    static const uintptr_t sites[] = PH_UPDATE_SITES;
    for (unsigned i = 0; i < sizeof sites / sizeof *sites; i++) {
        const uint8_t *p = (const uint8_t *)sites[i];
        /* each site is followed by the load of the bucket, mov eax|edx,[ebx+edx*4+0x18], directly or after
           one mov [ebp+0x28],ecx|esi */
        const uint8_t *l = p + 9;
        if (l[0] == 0x89 && (l[1] == 0x4D || l[1] == 0x75) && l[2] == 0x28) l += 3;
        if (memcmp(p, div_bytes, 9) || l[0] != 0x8B || (l[1] != 0x44 && l[1] != 0x54) || l[2] != 0x93 || l[3] != 0x18) {
            twe_log("BroadphasePairHash: code at %08X differs from " TWE_GAME_SHORT " (already patched?), not installed", (unsigned)sites[i]);
            return 0;
        }
    }
    if (memcmp((void *)PH_INIT_FN, init_bytes, sizeof init_bytes) || memcmp((void *)PH_CLEAR_FN, clear_bytes, sizeof clear_bytes) ||
        memcmp((void *)PH_DESTROY_FN, destroy_bytes, sizeof destroy_bytes)) {
        twe_log("BroadphasePairHash: table helpers differ from " TWE_GAME_SHORT ", not installed"); return 0;
    }
    put_rel(PH_INIT_FN, 0xE9, (void *)init_thunk, 5);
    put_rel(PH_CLEAR_FN, 0xE9, (void *)clear_thunk, 5);
    put_rel(PH_DESTROY_FN, 0xE9, (void *)destroy_thunk, 5);
    for (unsigned i = 0; i < sizeof sites / sizeof *sites; i++) put_rel(sites[i], 0xE8, (void *)bucket_stub, 9);
    twe_log("BroadphasePairHash: installed (%u buckets per table instead of %u)", NB, OLD_N);
    return 1;
#endif
}
void twe_pairhash_stats(unsigned long long *tables, unsigned long long *migrated, unsigned long long *fallback) {
    *tables = stat_tables; *migrated = stat_migrated; *fallback = stat_fallback;
}

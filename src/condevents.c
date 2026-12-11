/* FastConditionEvents: an inline version of the script engine's model-condition event scan.
   Whenever an object's 672-bit condition set changes (0x6AC6CB), the engine calls 0x60E5E3 on
   TheLuaScriptEngine (0xC0E0D4) with the new set, the old set (object+0x290) and the object. It walks
   every registered model-condition event (a vector of 0xB0-byte entries at this+0x13C .. this+0x140;
   required flags at entry+8, forbidden flags at entry+0x5C, 21 dwords each) and fires the event
   (0x60676A, which runs the Lua handler) for each entry that matches the new set and did not match the
   old one. Each test is an out-of-line call to 0x5DF9E1, which copies the mask to the stack with
   `rep movsd` and compares with `repe cmpsd`; in the 8-AI captures that scan is about 4.5 % of the
   main thread.

   The replacement runs the same loop with the two tests inlined as SSE2 integer operations:
   - entries are visited in the same order, starting from the begin pointer read once at entry, and the
     end pointer is re-read before every entry, exactly as the original does (a Lua handler may register
     new events while the scan runs);
   - each test reads the entry and the mask from memory at the same point of the loop as the original
     (the old set lives in the object and a handler may change it), and gives the same boolean:
     match(T, M) = (forbidden(T) & M) == 0 && (required(T) & ~M) == 0;
   - for a firing entry it calls the same three engine functions with the same arguments: the event
     parameter constructor 0x4B7616 on a 0x4C-byte stack buffer, 0x60676A(entry, object, &params) on
     the same `this`, and the destructor 0x4B764F.
   No other state is read or written. Only the stack address of the parameter buffer differs, as with
   any stack frame. Integer SSE2 does not touch MXCSR or the x87 state; the thunk saves and restores
   xmm0-xmm7, so the caller sees the registers the original would leave (eax, ecx, edx and the flags are
   dead after the call: the only caller, 0x6AD167, overwrites eax at once).
   Gated on the canonical exe hash and on the SHA-256 of the whole original function. */
#include "twe.h"
#include <string.h>
#include <emmintrin.h>

#define SCAN_AT   TWE_S_CE_SCAN_AT   /* TW 1.9 0x60E5E3, KW 1.2 0x63B746 (same code) */
#define SCAN_LEN  TWE_S_CE_SCAN_LEN  /* up to and including its `ret 0Ch` */
#define P_CTOR    TWE_S_CE_P_CTOR
#define P_DTOR    TWE_S_CE_P_DTOR
#define FIRE      TWE_S_CE_FIRE

static const char scan_sha[] = TWE_S_CE_SCAN_SHA;
static unsigned long long stat_calls, stat_entries, stat_fired;

typedef void (__attribute__((thiscall)) *ThisFn)(void *self);
typedef void (__attribute__((thiscall)) *FireFn)(void *self, void *entry, void *obj, void *params);

static inline __m128i ld16(const uint8_t *p) { return _mm_loadu_si128((const __m128i *)p); }
static inline uint32_t ld4(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }

/* The engine's match21(T, M) as a boolean (0x5DF9E1 returns it in al). */
static inline int match21(const uint8_t *t, const uint8_t *m) {
    const uint8_t *f = t + 0x5C, *r = t + 8;
    __m128i a = _mm_and_si128(ld16(f), ld16(m));
    a = _mm_or_si128(a, _mm_and_si128(ld16(f + 16), ld16(m + 16)));
    a = _mm_or_si128(a, _mm_and_si128(ld16(f + 32), ld16(m + 32)));
    a = _mm_or_si128(a, _mm_and_si128(ld16(f + 48), ld16(m + 48)));
    a = _mm_or_si128(a, _mm_and_si128(ld16(f + 64), ld16(m + 64)));
    if (_mm_movemask_epi8(_mm_cmpeq_epi8(a, _mm_setzero_si128())) != 0xFFFF || (ld4(f + 80) & ld4(m + 80))) return 0;
    __m128i b = _mm_andnot_si128(ld16(m), ld16(r));                       /* required & ~M */
    b = _mm_or_si128(b, _mm_andnot_si128(ld16(m + 16), ld16(r + 16)));
    b = _mm_or_si128(b, _mm_andnot_si128(ld16(m + 32), ld16(r + 32)));
    b = _mm_or_si128(b, _mm_andnot_si128(ld16(m + 48), ld16(r + 48)));
    b = _mm_or_si128(b, _mm_andnot_si128(ld16(m + 64), ld16(r + 64)));
    return _mm_movemask_epi8(_mm_cmpeq_epi8(b, _mm_setzero_si128())) == 0xFFFF && !(ld4(r + 80) & ~ld4(m + 80));
}

__attribute__((used)) void __cdecl twe_ce_scan(uint8_t *self, const uint8_t *now, const uint8_t *before, void *obj) {
    stat_calls++;
    uint8_t *e = *(uint8_t *volatile *)(self + 0x13C);
    while (e != *(uint8_t *volatile *)(self + 0x140)) {
        stat_entries++;
        if (match21(e, now) && !match21(e, before)) {
            uint8_t params[0x4C] __attribute__((aligned(4)));
            stat_fired++;
            ((ThisFn)(uintptr_t)P_CTOR)(params);
            ((FireFn)(uintptr_t)FIRE)(self, e, obj, params);
            ((ThisFn)(uintptr_t)P_DTOR)(params);
        }
        e += 0xB0;
    }
}

/* __thiscall entry: ecx = this, three stack arguments, callee pops 12 bytes. */
__attribute__((naked)) static void scan_thunk(void) {
    __asm__ volatile("pushl %ebp\n\tmovl %esp, %ebp\n\tsubl $128, %esp\n\t"
                     "movdqu %xmm0, (%esp)\n\tmovdqu %xmm1, 16(%esp)\n\tmovdqu %xmm2, 32(%esp)\n\tmovdqu %xmm3, 48(%esp)\n\t"
                     "movdqu %xmm4, 64(%esp)\n\tmovdqu %xmm5, 80(%esp)\n\tmovdqu %xmm6, 96(%esp)\n\tmovdqu %xmm7, 112(%esp)\n\t"
                     "pushl 16(%ebp)\n\tpushl 12(%ebp)\n\tpushl 8(%ebp)\n\tpushl %ecx\n\t"
                     "call _twe_ce_scan\n\t"
                     "addl $16, %esp\n\t"
                     "movdqu (%esp), %xmm0\n\tmovdqu 16(%esp), %xmm1\n\tmovdqu 32(%esp), %xmm2\n\tmovdqu 48(%esp), %xmm3\n\t"
                     "movdqu 64(%esp), %xmm4\n\tmovdqu 80(%esp), %xmm5\n\tmovdqu 96(%esp), %xmm6\n\tmovdqu 112(%esp), %xmm7\n\t"
                     "movl %ebp, %esp\n\tpopl %ebp\n\tret $12");
}

static void patch(uintptr_t at, const uint8_t *bytes, unsigned n) {
    DWORD old; VirtualProtect((void *)at, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void *)at, bytes, n);
    VirtualProtect((void *)at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)at, n);
}

int twe_condevents_install(void) {
    if (twe_exe_kind != TWE_EXE_GAME) { twe_log("FastConditionEvents: unknown exe, not installed"); return 0; }
    uint8_t h[32]; char hex[65];
    twe_sha256((const void *)SCAN_AT, SCAN_LEN, h); twe_hex(h, 32, hex);
    if (strcmp(hex, scan_sha)) { twe_log("FastConditionEvents: code differs from " TWE_GAME_SHORT " (already patched?), not installed"); return 0; }
    uint8_t j[5] = { 0xE9, 0, 0, 0, 0 };
    int32_t rel = (int32_t)((uintptr_t)scan_thunk - (SCAN_AT + 5)); memcpy(j + 1, &rel, 4);
    patch(SCAN_AT, j, 5);
    twe_log("FastConditionEvents: installed");
    return 1;
}
void twe_condevents_stats(unsigned long long *calls, unsigned long long *entries, unsigned long long *fired) {
    *calls = stat_calls; *entries = stat_entries; *fired = stat_fired;
}

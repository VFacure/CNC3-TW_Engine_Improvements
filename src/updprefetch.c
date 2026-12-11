/* UpdatePrefetch: hides the cache misses of the logic tick's update-module scheduler.
   Inside GameLogic::update (0x5BFADD), phases 3-6 walk three arrays of update-module pointers
   (this+0xD4, +0xE0, +0xEC; 12-byte vectors). Forward loop (0x5C02B7): for every module it loads the
   module's wake-up frame (module+4) and compares it with the logic frame; most modules are asleep, so
   the loop mostly loads one cache line per module, and the modules are scattered over the heap: the
   instruction after that load is the hottest of the scheduler (0.72 % of the main thread in the 8-AI
   captures). Backward loop (0x5C03A5, phases 4-6): checks module+4 again for removed modules (0.24 %).

   The patch replaces the first instructions of each loop iteration with a stub that executes the same
   instructions and additionally issues one prefetch of module+4 for the module D slots ahead (forward)
   or behind (backward). The array index is bounded by the vector's current size (forward) or by zero
   (backward), so the stub only reads array slots the loop itself reads; the prefetched address is never
   dereferenced (a prefetch has no architectural effect and never faults, even for NULL or stale
   pointers). Registers are restored, the flags written by the stub are dead (the next instruction after
   the resume point is `test edi,edi` / `test edx,edx`), no memory is written and no floating-point
   state is touched: the scheduler runs exactly the same instructions on exactly the same data.
   Gated on the canonical exe hash and the SHA-256 of the whole per-list loop (0x5C027F..0x5C0419). */
#include "twe.h"
#include <string.h>

#define LOOP_AT   TWE_S_UP_LOOP_AT   /* TW 1.9 0x5C027F, KW 1.2 0x5EEC61 */
#define LOOP_LEN  (TWE_S_UP_LOOP_END - TWE_S_UP_LOOP_AT)
#define A_AT      TWE_S_UP_A_AT      /* mov eax,[esi]; mov ecx,[ebp-0Ch]          (5 bytes) */
#define A_NEXT    TWE_S_UP_A_NEXT    /* mov edi,[eax+ecx*4]; test edi,edi */
#define B_AT      TWE_S_UP_B_AT      /* mov eax,[esi]; dec edi; mov edx,[eax+edi*4] (6 bytes) */
#define B_NEXT    TWE_S_UP_B_NEXT    /* test edx,edx */
#define DIST      16

static const char loop_sha[] = TWE_S_UP_LOOP_SHA;
__attribute__((used)) uintptr_t twe_up_a_next = A_NEXT, twe_up_b_next = B_NEXT;

#define STR2(x) #x
#define STR(x) STR2(x)

/* Forward loop: esi = vector {begin, end}, [ebp-0Ch] = index. */
__attribute__((naked)) void twe_up_stub_a(void) {
    __asm__ volatile("movl (%esi), %eax\n\t"
                     "movl -0xC(%ebp), %ecx\n\t"
                     "pushl %edx\n\tpushl %ecx\n\t"
                     "addl $" STR(DIST) ", %ecx\n\t"
                     "movl 4(%esi), %edx\n\tsubl %eax, %edx\n\tsarl $2, %edx\n\t"   /* current size */
                     "cmpl %edx, %ecx\n\tjge 1f\n\t"
                     "movl (%eax,%ecx,4), %edx\n\t"
                     "prefetcht0 4(%edx)\n"
                     "1:\n\t"
                     "popl %ecx\n\tpopl %edx\n\t"
                     "jmp *_twe_up_a_next");
}

/* Backward loop: esi = vector, edi = index + 1 on entry. */
__attribute__((naked)) void twe_up_stub_b(void) {
    __asm__ volatile("movl (%esi), %eax\n\t"
                     "decl %edi\n\t"
                     "movl (%eax,%edi,4), %edx\n\t"
                     "pushl %ecx\n\t"
                     "leal -" STR(DIST) "(%edi), %ecx\n\t"
                     "testl %ecx, %ecx\n\tjs 1f\n\t"
                     "movl (%eax,%ecx,4), %ecx\n\t"
                     "prefetcht0 4(%ecx)\n"
                     "1:\n\t"
                     "popl %ecx\n\t"
                     "jmp *_twe_up_b_next");
}

static void patch(uintptr_t at, const uint8_t *bytes, unsigned n) {
    DWORD old; VirtualProtect((void *)at, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void *)at, bytes, n);
    VirtualProtect((void *)at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)at, n);
}
static void jmp_at(uintptr_t at, void (*fn)(void), unsigned n) {
    uint8_t j[8] = { 0xE9, 0, 0, 0, 0, 0x90, 0x90, 0x90 };
    int32_t rel = (int32_t)((uintptr_t)fn - (at + 5)); memcpy(j + 1, &rel, 4);
    patch(at, j, n);
}

int twe_updprefetch_install(void) {
    if (twe_exe_kind != TWE_EXE_GAME) { twe_log("UpdatePrefetch: unknown exe, not installed"); return 0; }
    uint8_t h[32]; char hex[65];
    twe_sha256((const void *)LOOP_AT, LOOP_LEN, h); twe_hex(h, 32, hex);
    if (strcmp(hex, loop_sha)) { twe_log("UpdatePrefetch: code differs from " TWE_GAME_SHORT " (already patched?), not installed"); return 0; }
    jmp_at(A_AT, twe_up_stub_a, 5);
    jmp_at(B_AT, twe_up_stub_b, 6);
    twe_log("UpdatePrefetch: installed");
    return 1;
}

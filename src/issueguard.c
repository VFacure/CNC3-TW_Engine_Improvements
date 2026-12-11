/* OrderIssueGuard (Kane's Wrath 1.2 only): makes AiOrdersManager::issue survive an order that is deleted, or
   whose object list shrinks, while issue is still looping over that list.

   AiOrdersManager::issue (KW 0x5B6C3C) loops over the order's object-ID vector (order+4 .. order+8) with a
   pointer (ebx). For each object it cancels the object's older orders (0x5A07B3) and queues the new order
   (0x5A08B6), which can start it at once. If anything inside those calls removes objects from this order
   (SpecialPowerGroupOrder::removeObject, 0x7AF530, erases the ID; when the vector becomes empty it erases the
   order from the manager's map and deletes it), the stock loop goes wrong in two ways:
   - the order was deleted: `add ebx,4 / cmp ebx,[order+8] / jne` reads the freed block; once the block is
     reused, [order+8] never equals ebx and the loop runs off the end of the heap (the crash of 2026-11-15,
     twice: access violation at 0x5B6D0C);
   - the order is alive but its vector shrank so that ebx is already past the new end: ebx never meets the
     end again and the loop runs off the end as well.

   The patch (three byte-gated sites, all inside 0x5B6C3C):
   - loop entry (0x5B6CF6, 10 bytes): same instructions, plus it stores the order's ID (order+0x10) in the
     function's unused local [ebp-8];
   - loop step (0x5B6D7C, 7 bytes) and loop test (0x5B6D83, 5 bytes): before the order is touched again, ask
     the manager for the order by its ID (the engine's own AiOrdersManager::findOrder, 0x59D37A). If the
     manager no longer returns this order, it was deleted: leave the function at once and return 0, the
     value issue returns when it deleted the order itself ("the order is gone": callers then do not use it).
     Otherwise continue while ebx < end (the stock code tests ebx != end).
   When nothing removes objects during the loop, the order is always found and ebx never passes the end, so
   the function executes the same engine calls with the same arguments in the same order and returns the
   same value with the same registers: the guard changes nothing in a healthy game (tests/test_engine_issueguard.c
   proves it on the real engine code, and that the stock code crashes where the guard survives).
   The log gets one line per event (first 32), so a live test also shows when and where it fired. */
#include "twe.h"
#include <string.h>

volatile LONG twe_ig_dead_count, twe_ig_overrun_count;
void twe_issueguard_stats(unsigned long *dead, unsigned long *overrun) { *dead = (unsigned long)twe_ig_dead_count; *overrun = (unsigned long)twe_ig_overrun_count; }

#ifdef TWE_S_IG_FN

__attribute__((used)) uintptr_t twe_ig_body = TWE_S_IG_BODY, twe_ig_empty = TWE_S_IG_EMPTY, twe_ig_loop = TWE_S_IG_LOOP,
    twe_ig_after = TWE_S_IG_AFTER, twe_ig_ret = TWE_S_IG_RET, twe_ig_find = TWE_S_IG_FIND_ORDER, twe_ig_mgr = TWE_S_IG_MGR_GLOBAL;
static const char ig_sha[] = TWE_S_IG_SHA;

static unsigned logic_frame(void) {
    uintptr_t gl = *(volatile uintptr_t *)TWE_S_GAME_LOGIC;
    return gl ? *(volatile unsigned *)(gl + TWE_S_LOGIC_FRAME_OFF) : 0;
}
__attribute__((used)) static void __cdecl ig_dead(uint32_t id, uint32_t last_obj) {
    LONG n = InterlockedIncrement(&twe_ig_dead_count);
    if (n <= 32) twe_log("OrderIssueGuard: order %u was deleted while AiOrdersManager issued it (last object %u, logic frame %u); loop ended safely (event %ld)",
                         id, last_obj, logic_frame(), n);
}
__attribute__((used)) static void __cdecl ig_overrun(uint32_t id) {
    LONG n = InterlockedIncrement(&twe_ig_overrun_count);
    if (n <= 32) twe_log("OrderIssueGuard: order %u lost objects while AiOrdersManager issued it (logic frame %u); loop ended at the new end (event %ld)",
                         id, logic_frame(), n);
}

/* Loop entry: mov ebx,[esi+4]; cmp ebx,[esi+8]; mov byte [ebp+0Fh],0; je EMPTY  (+ [ebp-8] = order ID) */
__attribute__((naked)) void twe_ig_stub_entry(void) {
    __asm__ volatile("pushl %eax\n\t"
                     "movl 0x10(%esi), %eax\n\t"
                     "movl %eax, -8(%ebp)\n\t"
                     "popl %eax\n\t"
                     "movl 4(%esi), %ebx\n\t"
                     "cmpl 8(%esi), %ebx\n\t"
                     "movb $0, 0xF(%ebp)\n\t"
                     "jne 1f\n\t"
                     "jmp *_twe_ig_empty\n"
                     "1:\n\t"
                     "jmp *_twe_ig_body");
}

/* Loop test (also the target of the stock swap-remove path): the order must still be the manager's,
   then loop while ebx < end. eax, ecx, edx are preserved; the flags are dead at every exit. */
__attribute__((naked)) void twe_ig_stub_cmp(void) {
    __asm__ volatile("pushl %%eax\n\tpushl %%ecx\n\tpushl %%edx\n\t"
                     "pushl -8(%%ebp)\n\t"
                     "movl _twe_ig_mgr, %%ecx\n\t"
                     "movl (%%ecx), %%ecx\n\t"
                     "call *_twe_ig_find\n\t"            /* thiscall findOrder(id), ret 4 */
                     "cmpl %%esi, %%eax\n\t"
                     "popl %%edx\n\tpopl %%ecx\n\tpopl %%eax\n\t"
                     "jne 2f\n\t"
                     "cmpl 8(%%esi), %%ebx\n\t"
                     "jae 1f\n\t"
                     "jmp *_twe_ig_loop\n"
                     "1:\n\t"
                     "je 3f\n\t"
                     "pushal\n\tpushl -8(%%ebp)\n\tcall %P0\n\taddl $4, %%esp\n\tpopal\n"
                     "3:\n\t"
                     "jmp *_twe_ig_after\n"
                     "2:\n\t"
                     "pushl -4(%%ebp)\n\tpushl -8(%%ebp)\n\tcall %P1\n\taddl $8, %%esp\n\t"
                     "xorl %%eax, %%eax\n\t"
                     "jmp *_twe_ig_ret"
                     :: "i"(ig_overrun), "i"(ig_dead));
}

/* Loop step: mov byte [ebp+0Fh],1; add ebx,4; then the loop test. */
__attribute__((naked)) void twe_ig_stub_step(void) {
    __asm__ volatile("movb $1, 0xF(%ebp)\n\t"
                     "addl $4, %ebx\n\t"
                     "jmp _twe_ig_stub_cmp");
}

static void jmp_pad(uintptr_t at, void (*fn)(void), unsigned n) {
    uint8_t j[16]; memset(j, 0x90, sizeof j); j[0] = 0xE9;
    int32_t rel = (int32_t)((uintptr_t)fn - (at + 5)); memcpy(j + 1, &rel, 4);
    DWORD old; VirtualProtect((void *)at, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void *)at, j, n);
    VirtualProtect((void *)at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)at, n);
}

int twe_issueguard_install(void) {
    if (twe_exe_kind != TWE_EXE_GAME) { twe_log("OrderIssueGuard: unknown exe, not installed"); return 0; }
    uint8_t h[32]; char hex[65];
    twe_sha256((const void *)TWE_S_IG_FN, TWE_S_IG_LEN, h); twe_hex(h, 32, hex);
    if (strcmp(hex, ig_sha)) { twe_log("OrderIssueGuard: code differs from " TWE_GAME_SHORT " (already patched?), not installed"); return 0; }
    jmp_pad(TWE_S_IG_ENTRY_AT, twe_ig_stub_entry, 10);
    jmp_pad(TWE_S_IG_STEP_AT, twe_ig_stub_step, 7);
    jmp_pad(TWE_S_IG_CMP_AT, twe_ig_stub_cmp, 5);
    twe_log("OrderIssueGuard: installed");
    return 1;
}

#else

int twe_issueguard_install(void) { twe_log("OrderIssueGuard: not available for " TWE_GAME_SHORT); return 0; }

#endif

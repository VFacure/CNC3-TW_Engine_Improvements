/* ResearchClock (Kane's Wrath 1.2 only): the research clock and its dark overlay on a building that has a unit queue
   and a research (UPGRADE) queue, such as the Hand of Nod, the Secret Shrine or a Tiberium Noon crawler.

   Why it is missing (read from cnc3ep1.dat 1.2, Tiberium Noon):
   - A research click goes through Object::doCommandButton (0x71E39A): for an upgrade button it queues the upgrade into
     Object::getProductionUpdate(-1) (0x71E4D5 -> interface slot 8, 0x7193F8), the object's DEFAULT queue, which is the
     queue with the lowest Type. On a building with an INFANTRY/VEHICLE/AIRCRAFT/OTHER_STRUCTURE queue next to its
     UPGRADE queue, the research therefore sits in the unit queue.
   - The command bar draws the clock from the upgrade-progress reader 0x9B4B0C (only caller: UpgradeButton slot 1 via
     0x96D971; both PlayerUpgradeButton and ObjectUpgradeButton inherit it). It asks getProductionUpdate(5), the
     UPGRADE queue, and only when the object has none it asks the default queue. The research is not in the UPGRADE
     queue, so it returns 1.0 ("nothing in progress"): no clock and no dark overlay. Single-queue research buildings
     work because there the default queue is the UPGRADE queue.
   - Making the research queue the default queue in data (Tiberium Noon 0.1.7) crashed skirmishes: the skirmish AI
     builds its units into the default queue (AIPlayer 0x7AAF50). So the fix belongs here, in the reader.

   The patch (one byte-gated site, inside 0x9B4B0C): at 0x9B4B45 (push 5; mov ecx,edi; call getProductionUpdate) the
   reader jumps to twe_rc_stub, which searches the UPGRADE queue exactly like the stock loop and, only when the
   upgrade is not there, searches the default queue as well; then it continues at the stock "found" (0x9B4B8C, eax =
   the entry) or "nothing" (0x9B4B86) code. Same entry test as stock (entry type 2 = upgrade, entry template = the
   button's upgrade), same queue iteration (interface slots 0x64 first / 0x6C next).
   - Whenever the stock reader finds the upgrade, the patched one finds the same entry (UPGRADE queue first), and
     whenever the object has no UPGRADE queue both search the default queue only. The answer differs only where the
     stock answer was wrong (the research is in the default queue of a building that also has an UPGRADE queue).
   - It is a reader: it calls no engine function that changes state (getProductionUpdate and the queue iterators only
     read), it is reached only from the command bar's button update, and it never runs in the game logic. Which queue
     a research or a unit goes into, the AI, and the simulation are untouched; multiplayer and replays cannot desync.
   tests/test_engine_researchclock.c runs the real 0x9B4B0C before and after the patch. */
#include "twe.h"
#include <string.h>

volatile LONG twe_rc_default_hits;
void twe_researchclock_stats(unsigned long *default_hits) { *default_hits = (unsigned long)twe_rc_default_hits; }

#ifdef TWE_S_RC_FN

#define TC __attribute__((thiscall))
typedef void *(TC *rc_getpu_fn)(void *obj, int type);
typedef void *(TC *rc_first_fn)(void *q);
typedef void *(TC *rc_next_fn)(void *q, void *entry);
__attribute__((used)) uintptr_t twe_rc_found = TWE_S_RC_FOUND, twe_rc_none = TWE_S_RC_NONE;
uintptr_t twe_rc_getpu = TWE_S_RC_GETPU;  /* a variable so the test can point it at its fake */
static const char rc_sha[] = TWE_S_RC_SHA;

/* The stock loop of 0x9B4B63..0x9B4B84: first entry, then next, until type 2 with this upgrade template. */
static void *rc_scan(void *q, void *upgrade) {
    if (!q) return NULL;
    void **vt = *(void ***)q;
    for (void *e = ((rc_first_fn)vt[0x64 / 4])(q); e; e = ((rc_next_fn)vt[0x6C / 4])(q, e))
        if (*(int32_t *)((uint8_t *)e + 0x0C) == 2 && *(void **)((uint8_t *)e + 0x14) == upgrade) return e;
    return NULL;
}

__attribute__((used)) static void *__cdecl rc_find(void *obj, void *upgrade) {
    rc_getpu_fn get = (rc_getpu_fn)twe_rc_getpu;
    void *qu = get(obj, 5);                 /* the UPGRADE queue, as stock asks first */
    void *e = rc_scan(qu, upgrade);
    if (e) return e;
    void *qd = get(obj, -1);                /* the default queue, where a research click puts the upgrade */
    if (!qd || qd == qu) return NULL;
    e = rc_scan(qd, upgrade);              /* without an UPGRADE queue this is the stock search; with one, the fix */
    if (e && qu && InterlockedIncrement(&twe_rc_default_hits) == 1)
        twe_log("ResearchClock: research found in a building's unit queue; its clock is shown (first event)");
    return e;
}

/* At 0x9B4B45: edi = the producing object, [ebp+8] = the upgrade template; esi and edi are saved by the function. */
__attribute__((naked)) void twe_rc_stub(void) {
    __asm__ volatile("pushl 8(%%ebp)\n\t"
                     "pushl %%edi\n\t"
                     "call %P0\n\t"
                     "addl $8, %%esp\n\t"
                     "testl %%eax, %%eax\n\t"
                     "jz 1f\n\t"
                     "jmp *_twe_rc_found\n"
                     "1:\n\t"
                     "jmp *_twe_rc_none"
                     :: "i"(rc_find));
}

int twe_researchclock_install(void) {
    if (twe_exe_kind != TWE_EXE_GAME) { twe_log("ResearchClock: unknown exe, not installed"); return 0; }
    uint8_t h[32]; char hex[65];
    twe_sha256((const void *)TWE_S_RC_FN, TWE_S_RC_LEN, h); twe_hex(h, 32, hex);
    if (strcmp(hex, rc_sha)) { twe_log("ResearchClock: code differs from " TWE_GAME_SHORT " (already patched?), not installed"); return 0; }
    uint8_t j[5] = { 0xE9 };
    int32_t rel = (int32_t)((uintptr_t)twe_rc_stub - (TWE_S_RC_PATCH_AT + 5)); memcpy(j + 1, &rel, 4);
    DWORD old; VirtualProtect((void *)TWE_S_RC_PATCH_AT, 5, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void *)TWE_S_RC_PATCH_AT, j, 5);
    VirtualProtect((void *)TWE_S_RC_PATCH_AT, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)TWE_S_RC_PATCH_AT, 5);
    twe_log("ResearchClock: installed");
    return 1;
}

#else

int twe_researchclock_install(void) { twe_log("ResearchClock: not available for " TWE_GAME_SHORT); return 0; }

#endif

/* AISpecialPowerThrottle: the computer players evaluate their units' special powers less often (single player only).
   Late game, AISpecialPowerUpdate (0x6B7A4F, the update module every unit with an AI-usable power carries) is about
   23 % of the main thread: each evaluation asks the AISpecialPower* object whether the power is worth using now
   (0x7CC500 -> the type's evaluator, e.g. AISpecialPowerAoEBuff 0x7D1AB4, which runs one PartitionManager range
   query per candidate object). These evaluators issue nearly all of the range queries the AI makes (the iterate entry
   0x98A782 and the box/filter entry 0x98A904: about 23 % of the main thread together in the 40-minute test battle).
   After an evaluation the module sleeps for the power's own scan interval (vtable slot 4 of the AISpecialPower
   object, seconds from its data converted to logic frames).

   The patch replaces that tail (0x6B7B73: mov ecx,[esi+18h]; mov eax,[ecx]; call [eax+10h]; jmp 0x6B7BA9) with a
   stub that runs the same call and passes the returned sleep through twe_ait_sleep(): in a single-player game
   (twe_sp_only_active()) the sleep is multiplied by [Engine] AISpecialPowerThrottle (default 4, 1..16), so each unit
   evaluates its powers a quarter as often and the evaluators issue a quarter of their range queries. The paths that
   do not evaluate (power not ready, module disabled, sleep forever) are not touched.

   This changes the simulation (the AI uses its powers up to a few seconds later), so it is never active in
   multiplayer or during replay playback: the gate is asked on every call and a 0 answer returns the sleep unchanged.
   Gated on the code it patches: the SHA-256 of the whole update function (0x6B7A4F..0x6B7BAE). The addresses above are
   Tiberium Wars 1.9's; each build's own come from its sites_<game>.h (Kane's Wrath 1.2: 0x6E0700, tail 0x6E0836). */
#include "twe.h"
#include "spgate.h"
#include <string.h>

#ifdef TWE_S_AIT_FN

#define FN_AT    TWE_S_AIT_FN      /* AISpecialPowerUpdate::update */
#define FN_LEN   TWE_S_AIT_FN_LEN
#define SITE_AT  TWE_S_AIT_SITE    /* the evaluation path's sleep tail (10 bytes) */
#define SITE_RET TWE_S_AIT_RET     /* pop edi; pop esi; pop ebx; leave; ret */
#define SLEEP_FOREVER 0x3FFFFFFF

static const char fn_sha[] = TWE_S_AIT_FN_SHA;
static volatile LONG factor = 4;
static volatile LONG64 n_scaled, n_passed;
int (*twe_ait_gate)(void) = twe_sp_only_active;   /* tests replace it */
__attribute__((used)) uintptr_t twe_ait_ret = SITE_RET;

__attribute__((used)) int __cdecl twe_ait_sleep(int frames) {
    int k = (int)factor;
    if (k <= 1 || frames <= 0 || frames >= SLEEP_FOREVER / k || !twe_ait_gate()) { n_passed++; return frames; }
    LONG64 n = ++n_scaled;
    if (n == 1 || (n >= 1024 && !(n & (n - 1))))   /* 1, 1024, 2048, 4096, ...: proof in the log that it acts */
        twe_log("AISpecialPowerThrottle: %lld evaluations delayed (%lld passed through)", n, (LONG64)n_passed);
    return frames * k;
}

/* esi = the module's update interface (this+0x14). Same instructions as the original tail, then the scaling.
   ecx and edx are dead after the call (the function returns at SITE_RET); ebx, esi, edi are callee-saved. */
__attribute__((naked)) void twe_ait_stub(void) {
    __asm__ volatile("movl 0x18(%esi), %ecx\n\t"
                     "movl (%ecx), %eax\n\t"
                     "call *0x10(%eax)\n\t"
                     "pushl %eax\n\t"
                     "call _twe_ait_sleep\n\t"
                     "addl $4, %esp\n\t"
                     "jmp *_twe_ait_ret");
}

void twe_ait_stats(unsigned long long *scaled, unsigned long long *passed) {
    *scaled = (unsigned long long)n_scaled; *passed = (unsigned long long)n_passed;
}

int twe_aithrottle_install(int k) {
    if (twe_exe_kind != TWE_EXE_GAME) { twe_log("AISpecialPowerThrottle: unknown exe, not installed"); return 0; }
    if (k < 1) k = 1;
    if (k > 16) k = 16;
    uint8_t h[32]; char hex[65];
    twe_sha256((const void *)FN_AT, FN_LEN, h); twe_hex(h, 32, hex);
    if (strcmp(hex, fn_sha)) { twe_log("AISpecialPowerThrottle: code differs from " TWE_GAME_SHORT " (already patched?), not installed"); return 0; }
    factor = k;
    uint8_t j[10] = { 0xE9, 0, 0, 0, 0, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC };
    int32_t rel = (int32_t)((uintptr_t)twe_ait_stub - (SITE_AT + 5)); memcpy(j + 1, &rel, 4);
    DWORD old; VirtualProtect((void *)SITE_AT, sizeof j, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void *)SITE_AT, j, sizeof j);
    VirtualProtect((void *)SITE_AT, sizeof j, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)SITE_AT, sizeof j);
    twe_log("AISpecialPowerThrottle: installed, factor %d (single player only)", k);
    return 1;
}

#else
int twe_aithrottle_install(int k) { (void)k; twe_log("AISpecialPowerThrottle: not available for " TWE_GAME_SHORT); return 0; }
void twe_ait_stats(unsigned long long *scaled, unsigned long long *passed) { *scaled = *passed = 0; }
#endif

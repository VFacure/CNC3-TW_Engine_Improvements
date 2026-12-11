/* RenderOncePerTick (experimental, OFF by default; TWEngine.ini [Engine] RenderOncePerTick=1).
   The engine splits each logic tick into 6 phases and spreads them over render frames:
   GameEngine slot 37 (0x62EA46, called once per render frame by 0x61C965 with the next phase) runs
   phases p .. bound-1, where the bound comes from ratio = [0xB89854] / [0xB89850] = 30 / 15 = 2, so a
   tick always costs two rendered frames, also when the simulation cannot keep up (8 Brutal AIs: the
   game runs at about half speed and half of the frame time is rendering).
   With this switch, when ticks have been taking longer than their nominal period (1/[0xB89850] s) for a
   few ticks in a row, the ratio used at the start of a tick (phase 1) is 1: all six phases run in one
   render frame, so each tick pays for one rendered frame instead of two. The same phases run in the
   same order; only the number of rendered frames between them changes. To keep the game from running
   faster than normal speed, a tick in this mode never starts earlier than one nominal period after the
   previous one (the engine's own limiter paces render frames, not ticks). The mode is left as soon as
   ticks have spare time again.
   Risks (why it is OFF): fewer rendered frames while the simulation is behind; anything the engine does
   per rendered frame (client animation steps, input sampling) happens half as often in that time; and
   because vanilla always renders exactly two frames per tick, it cannot be proven that no client-side
   code feeds the simulation, so it must not be used in online games: it acts only when the game mode is
   campaign or skirmish, and never in LAN or internet games. */
#include "twe.h"
#include <string.h>

#define SITE      TWE_S_RS_SITE   /* mov eax,[render fps]; xor edx,edx; div dword [logic fps] (13 bytes) */
#define SITE_LEN  13u
#define RESUME    TWE_S_RS_RESUME   /* mov ecx, eax */
#define RENDER_FPS TWE_S_RS_RENDER_FPS
#define LOGIC_FPS  TWE_S_RS_LOGIC_FPS
#define THE_GAME_LOGIC TWE_S_GAME_LOGIC
#define GAME_MODE_OFF  TWE_S_RS_GAME_MODE_OFF   /* GameLogic game mode (TW +0x11C, KW +0x120): 1 LAN and 5 internet
                                   (GameLogic::isInMultiplayerGame, TW 0x456A65 / KW 0x4563E5; on TW, 5 also gates the
                                   FESL/GameSpy disconnect handler 0x68C35E).
                                   0 and 2 are taken as campaign and skirmish (SAGE's enum; inferred). */
static const uint8_t site_bytes[SITE_LEN] = TWE_S_RS_SITE_BYTES;

__attribute__((used)) uintptr_t twe_rs_resume = RESUME;

/* Decision state (main thread only). Times in QPC ticks. */
static LONGLONG qpf, prev_start;
static int once, slow_run, spare_run;
static unsigned long long n_once, n_normal;
enum { ENTER_AFTER = 3, LEAVE_AFTER = 3 };

/* Pure decision, separated for the test: dt = time since the previous tick start, period = nominal tick
   length; returns the ratio for this tick and how long to wait before starting it. */
uint32_t twe_rs_decide(LONGLONG dt, LONGLONG period, uint32_t ratio, LONGLONG *wait) {
    *wait = 0;
    if (ratio <= 1) return ratio;
    if (!once) {
        if (dt > period + period / 10) { if (++slow_run >= ENTER_AFTER) { once = 1; spare_run = 0; } } else slow_run = 0;
    } else {
        if (dt < period) {
            *wait = period - dt;                                   /* never faster than normal speed */
            if (*wait > period * 3 / 10) { if (++spare_run >= LEAVE_AFTER) { once = 0; slow_run = 0; } } else spare_run = 0;
        } else spare_run = 0;
    }
    return once ? 1 : ratio;
}

__attribute__((used)) uint32_t __cdecl twe_rs_ratio(int phase) {
    uint32_t lf = *(volatile uint32_t *)LOGIC_FPS, rf = *(volatile uint32_t *)RENDER_FPS;
    uint32_t ratio = lf ? rf / lf : rf;
    if (phase != 1 || !lf) return ratio;
    uintptr_t gl = *(volatile uintptr_t *)THE_GAME_LOGIC;
    uint32_t mode = gl ? *(volatile uint32_t *)(gl + GAME_MODE_OFF) : 0xFFFFFFFFu;
    if (mode != 0 && mode != 2) { once = slow_run = spare_run = 0; prev_start = 0; n_normal++; return ratio; }   /* only campaign/skirmish */
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    LONGLONG period = qpf / lf, dt = prev_start ? now.QuadPart - prev_start : period, wait;
    uint32_t r = twe_rs_decide(dt, period, ratio, &wait);
    if (wait > 0) {                                                  /* sleep most of it, spin the rest */
        LONGLONG until = now.QuadPart + wait;
        DWORD ms = (DWORD)(wait * 1000 / qpf);
        if (ms > 2) Sleep(ms - 2);
        do QueryPerformanceCounter(&now); while (now.QuadPart < until);
    }
    prev_start = now.QuadPart;
    if (r == 1) n_once++; else n_normal++;
    return r;
}

/* Replaces the 13-byte ratio computation; edi = the phase argument of 0x62EA46. eax = ratio, edx = 0
   (the remainder of 30/15; dead in the original, kept anyway). */
__attribute__((naked)) static void ratio_stub(void) {
    __asm__ volatile("pushl %ecx\n\t"
                     "pushl %edi\n\t"
                     "call _twe_rs_ratio\n\t"
                     "addl $4, %esp\n\t"
                     "popl %ecx\n\t"
                     "xorl %edx, %edx\n\t"
                     "jmp *_twe_rs_resume");
}

int twe_renderskip_install(void) {
    if (twe_exe_kind != TWE_EXE_GAME) { twe_log("RenderOncePerTick: unknown exe, not installed"); return 0; }
    if (memcmp((const void *)SITE, site_bytes, SITE_LEN)) { twe_log("RenderOncePerTick: code differs from " TWE_GAME_SHORT ", not installed"); return 0; }
    LARGE_INTEGER f; QueryPerformanceFrequency(&f); qpf = f.QuadPart;
    uint8_t j[5] = { 0xE9, 0, 0, 0, 0 };
    int32_t rel = (int32_t)((uintptr_t)ratio_stub - (SITE + 5)); memcpy(j + 1, &rel, 4);
    DWORD old; VirtualProtect((void *)SITE, 5, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void *)SITE, j, 5);
    VirtualProtect((void *)SITE, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)SITE, 5);
    twe_log("RenderOncePerTick: installed (experimental; not for online games)");
    return 1;
}
void twe_renderskip_stats(unsigned long long *once_ticks, unsigned long long *normal_ticks) { *once_ticks = n_once; *normal_ticks = n_normal; }

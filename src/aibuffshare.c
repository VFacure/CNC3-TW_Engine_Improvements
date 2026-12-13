/* AIBuffScanShare: a computer player's units share the AoE-buff evaluator's "nothing to do" answer (single player only).
   AISpecialPowerAoEBuff's evaluator (0x7D1AB4, vtable slot 11 of the class, called from AISpecialPowerUpdate through
   0x7CC500) walks the AI player's list of candidate objects and runs one PartitionManager range query around each,
   looking for a place where the buff is worth casting. Its answer depends only on the evaluating unit's controlling
   player (the unit is used for nothing else), on the power's template data (this+4) and on the game state; when it
   finds a place it stores the target in the power object and returns 1, otherwise it returns 0 and writes nothing.
   Almost every evaluation returns 0, and every unit of that player with the same power repeats the same scan.

   The patch replaces the class's vtable slot with a wrapper: in a single-player game a 0 answer is remembered per
   (player, template) for [Engine] AIBuffScanShare logic frames (default 15, one second at normal speed), and during
   that time the same player's other units with that power get 0 without scanning. A 1 answer is never cached (the
   unit then casts, which changes the state). Effect on the game: a player may notice a new buff opportunity up to the
   window later. In multiplayer, replay playback and on any other thread the wrapper calls the evaluator unchanged.
   Gated on the vtable slot holding 0x7D1AB4 and the SHA-256 of the whole evaluator (0x7D1AB4..0x7D1C1E). The addresses
   above are Tiberium Wars 1.9's; each build's own come from its sites_<game>.h (Kane's Wrath 1.2: 0x7FC780, vtable 0xAA67B0). */
#include "twe.h"
#include "spgate.h"
#include <string.h>

#ifdef TWE_S_ABS_VTBL

typedef uint8_t (__fastcall *EvalFn)(void *self, void *edx, void *unit);
typedef void *(__fastcall *PlayerFn)(void *obj, void *edx);
EvalFn twe_abs_orig = (EvalFn)TWE_S_ABS_FN;   /* the evaluator (tests replace it) */
static const PlayerFn get_player = (PlayerFn)TWE_S_ABS_PLAYER_FN;
static const char fn_sha[] = TWE_S_ABS_FN_SHA;

#define NE 512u
typedef struct { void *player; void *data; uint32_t until; void *logic; } Entry;
static Entry tab[NE];
static uint32_t window = 15;
static unsigned long long n_hit, n_miss, n_pass;
int (*twe_abs_gate)(void) = twe_sp_only_active;   /* tests replace it */

static inline uint32_t current_tid(void) { uint32_t t; __asm__("movl %%fs:0x24, %0" : "=r"(t)); return t; }

uint8_t __fastcall twe_abs_eval(void *self, void *edx, void *unit) {
    uint8_t *gl = *(uint8_t *volatile *)TWE_S_GAME_LOGIC;
    if (!gl || !unit || current_tid() != twe_main_tid || !twe_abs_gate()) { n_pass++; return twe_abs_orig(self, edx, unit); }
    uint32_t frame = *(volatile uint32_t *)(gl + TWE_S_LOGIC_FRAME_OFF);
    void *player = get_player(unit, 0);
    void *data = *(void **)((uint8_t *)self + 4);
    uint32_t h = ((uint32_t)(uintptr_t)player * 0x9E3779B1u ^ (uint32_t)(uintptr_t)data * 0x85EBCA77u) >> 23 & (NE - 1);
    Entry *e = &tab[h];
    /* until - frame < window also rejects entries from a later frame (a new game restarts the counter). */
    if (e->player == player && e->data == data && e->logic == gl && e->until - frame - 1 < window) {
        unsigned long long n = ++n_hit;
        if (n == 1 || (n >= 1024 && !(n & (n - 1)))) twe_log("AIBuffScanShare: %llu scans shared, %llu run", n, n_miss);
        return 0;
    }
    uint8_t r = twe_abs_orig(self, edx, unit);
    n_miss++;
    if (!r) { e->player = player; e->data = data; e->logic = gl; e->until = frame + window; }
    else if (e->player == player && e->data == data) e->player = 0;
    return r;
}

void twe_abs_stats(unsigned long long *hit, unsigned long long *miss, unsigned long long *pass) { *hit = n_hit; *miss = n_miss; *pass = n_pass; }

int twe_aibuffshare_install(int frames) {
    if (twe_exe_kind != TWE_EXE_GAME) { twe_log("AIBuffScanShare: unknown exe, not installed"); return 0; }
    if (frames < 1) frames = 1;
    if (frames > 150) frames = 150;
    uintptr_t *slot = (uintptr_t *)(TWE_S_ABS_VTBL + 11 * 4);   /* slot 11: the evaluator */
    uint8_t h[32]; char hex[65];
    twe_sha256((const void *)TWE_S_ABS_FN, TWE_S_ABS_FN_LEN, h); twe_hex(h, 32, hex);
    if (*slot != TWE_S_ABS_FN || strcmp(hex, fn_sha)) { twe_log("AIBuffScanShare: code differs from " TWE_GAME_SHORT " (already patched?), not installed"); return 0; }
    window = (uint32_t)frames;
    memset(tab, 0, sizeof tab);
    uintptr_t repl = (uintptr_t)twe_abs_eval;
    DWORD old; VirtualProtect(slot, 4, PAGE_READWRITE, &old);
    *slot = repl;
    VirtualProtect(slot, 4, old, &old);
    twe_log("AIBuffScanShare: installed, %d frames (single player only)", frames);
    return 1;
}

#else
int twe_aibuffshare_install(int frames) { (void)frames; twe_log("AIBuffScanShare: not available for " TWE_GAME_SHORT); return 0; }
void twe_abs_stats(unsigned long long *hit, unsigned long long *miss, unsigned long long *pass) { *hit = *miss = *pass = 0; }
#endif

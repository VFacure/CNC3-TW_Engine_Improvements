/* RelationCache (toggle [Engine] RelationCache, default on; NOT bit-exact: acts only when the single-player gate
   says so, src/spgate.h).

   Player::getRelationship(const Team *) (0x5762E9) answers "how does this player regard that team": a lookup of the
   team's id in the player's team-override map (Player+0x134), else the team's controlling player (0x56A305) looked up
   in the player-override map (Player+0x130, 0x57221A), else neutral (1). Both maps are the engine's int->int hash
   map (sub_45AE8D: key % buckets, then a chain walk), so every call pays a division and two cache misses. The
   partition queries ask it for every candidate object: about 4 % of the main thread in the late-game battle.

   The cache remembers the answer per (player, team id) for the current logic frame only (stamp = the frame
   counter; a new frame, or a new game, empties it implicitly). Within one frame the answer can differ from the
   engine's only if a relationship or a team's owner changes in the middle of that frame: the change is then seen
   from the next frame (1/15 s later). Main thread only (other threads call the engine as before). The single-player
   gate is read once per logic frame, so a switch to multiplayer or playback (which starts a new game) is seen at once.
   Gate: the build's code layout plus the exact bytes of 0x5762E9, 0x57221A and 0x56A305 (TW 1.9 addresses), except
   the four call displacements, which a relink moves (TW 1.10): those calls must reach the two functions above and,
   from both, the same map lookup. */
#include "twe.h"
#include "spgate.h"
#include "MinHook.h"
#include <string.h>

#ifdef TWE_S_RC2_FN
static const uint8_t fn_bytes[69] = {
    0x56,0x8b,0x74,0x24,0x08,0x85,0xf6,0x57,0x8b,0xf9,0x74,0x31,0x8b,0x87,0x34,0x01,0x00,0x00,0x83,0x78,0x14,0x00,0x74,0x14,
    0xff,0x76,0x08,0x8d,0x48,0x04,0xe8,0x81,0x4b,0xee,0xff,0x85,0xc0,0x74,0x05,0x8b,0x40,0x08,0xeb,0x14,0x8b,0xce,0xe8,0xe9,
    0x3f,0xff,0xff,0x50,0x8b,0xcf,0xe8,0xf6,0xbe,0xff,0xff,0xeb,0x03,0x33,0xc0,0x40,0x5f,0x5e,0xc2,0x04,0x00 };
static const uint8_t player_bytes[50] = {
    0x8b,0x54,0x24,0x04,0x85,0xd2,0x74,0x24,0x8b,0x81,0x30,0x01,0x00,0x00,0x85,0xc0,0x74,0x1a,0x83,0x78,0x14,0x00,0x74,0x14,
    0xff,0x72,0x48,0x8d,0x48,0x04,0xe8,0x50,0x8c,0xee,0xff,0x85,0xc0,0x74,0x05,0x8b,0x40,0x08,0xeb,0x03,0x33,0xc0,0x40,0xc2,
    0x04,0x00 };
static const uint8_t owner_bytes[12] = { 0x8b,0x41,0x04,0x85,0xc0,0x75,0x01,0xc3,0x8b,0x40,0x08,0xc3 };

/* The code at at equals bytes except the rel32 fields of the calls at the listed offsets (the E8 byte), whose
   targets go to out[] in the same order. */
static int same_code(uintptr_t at, const uint8_t *bytes, unsigned n, const unsigned *calls, unsigned nc, uintptr_t *out) {
    const uint8_t *p = (const uint8_t *)at;
    for (unsigned i = 0; i < n; i++) {
        int masked = 0;
        for (unsigned c = 0; c < nc; c++) if (i > calls[c] && i <= calls[c] + 4) masked = 1;
        if (!masked && p[i] != bytes[i]) return 0;
    }
    for (unsigned c = 0; c < nc; c++) {
        if (p[calls[c]] != 0xE8) return 0;
        int32_t rel; memcpy(&rel, p + calls[c] + 1, 4); out[c] = at + calls[c] + 5 + (uintptr_t)rel;
    }
    return 1;
}

typedef int (__fastcall *RelFn)(void *player, void *edx, void *team);
static RelFn orig_rel;

#define NE 2048u
typedef struct { void *player; uint32_t team_id; uint32_t stamp; int value; } Entry;
static Entry tab[NE];
static uint32_t stamp = 1, last_frame = 0xFFFFFFFFu;
static void *last_logic;
static unsigned long long n_hit, n_miss, n_pass;

static int sp_ok;                      /* the single-player gate's answer, taken once per logic frame */
static inline uint32_t current_tid(void) { uint32_t t; __asm__("movl %%fs:0x24, %0" : "=r"(t)); return t; }   /* TEB ClientId.UniqueThread */

/* Called about 1.6 million times a second in the late-game battle: the hit path is a few loads and compares. */
static int __fastcall rel_hook(void *player, void *edx, void *team) {
    uint8_t *gl = *(uint8_t *volatile *)TWE_S_GAME_LOGIC;
    if (!team || !gl || current_tid() != twe_main_tid) { n_pass++; return orig_rel(player, edx, team); }
    uint32_t frame = *(volatile uint32_t *)(gl + TWE_S_LOGIC_FRAME_OFF);
    if (frame != last_frame || gl != last_logic) {
        last_frame = frame; last_logic = gl; sp_ok = twe_sp_only_active();
        if (++stamp == 0) { memset(tab, 0, sizeof tab); stamp = 1; }
    }
    if (!sp_ok) { n_pass++; return orig_rel(player, edx, team); }
    uint32_t id = *(const uint32_t *)((const uint8_t *)team + 8);
    uint32_t h = ((uint32_t)(uintptr_t)player * 0x9E3779B1u ^ id * 0x85EBCA77u) >> 21 & (NE - 1);
    Entry *e = &tab[h];
    if (e->stamp == stamp && e->player == player && e->team_id == id) { n_hit++; return e->value; }
    int v = orig_rel(player, edx, team);
    e->player = player; e->team_id = id; e->stamp = stamp; e->value = v; n_miss++;
    return v;
}

int twe_relcache_install(void) {
    if (twe_exe_kind != TWE_EXE_GAME) { twe_log("RelationCache: unknown exe, not installed"); return 0; }
    static const unsigned fn_calls[] = { 30, 46, 54 }, player_calls[] = { 30 };
    uintptr_t ft[3], pt[1];
    if (!same_code(TWE_S_RC2_FN, fn_bytes, sizeof fn_bytes, fn_calls, 3, ft) ||
        !same_code(TWE_S_RC2_PLAYER_FN, player_bytes, sizeof player_bytes, player_calls, 1, pt) ||
        memcmp((const void *)TWE_S_RC2_OWNER_FN, owner_bytes, sizeof owner_bytes) ||
        ft[1] != TWE_S_RC2_OWNER_FN || ft[2] != TWE_S_RC2_PLAYER_FN || ft[0] != pt[0]) { twe_log("RelationCache: code differs, not installed"); return 0; }
    MH_STATUS s = MH_CreateHook((void *)TWE_S_RC2_FN, (void *)rel_hook, (void **)&orig_rel);
    if (s == MH_OK) s = MH_EnableHook((void *)TWE_S_RC2_FN);
    if (s != MH_OK) { twe_log("RelationCache: hook failed: %s", MH_StatusToString(s)); return 0; }
    twe_log("RelationCache: installed (single-player games only; a mid-frame relationship change is seen next frame)");
    return 1;
}
void twe_relcache_stats(unsigned long long *hit, unsigned long long *miss, unsigned long long *pass) { *hit = n_hit; *miss = n_miss; *pass = n_pass; }
#else
int twe_relcache_install(void) { twe_log("RelationCache: not available for this game"); return 0; }
void twe_relcache_stats(unsigned long long *hit, unsigned long long *miss, unsigned long long *pass) { *hit = *miss = *pass = 0; }
#endif

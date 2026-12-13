/* RelationCache (src/relcache.c) on the engine image: the byte gate, then Player::getRelationship(Team) called in
   place through the hook with fake Player/Team objects and the engine's own int->int hash maps: the engine's
   answers, the per-frame cache (a change shows from the next frame), and pass-through outside single-player. */
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "engine_image.h"
#include "twe.h"
#include "MinHook.h"

#ifdef TWE_GAME_KW
#include <stdio.h>
void twe_log(const char *fmt, ...) { (void)fmt; }
DWORD twe_main_tid;
int main(void) { printf("SKIP RelationCache exists only in the Tiberium Wars build\n"); return 0; }
#else

void twe_log(const char *fmt, ...) { va_list a; va_start(a, fmt); vprintf(fmt, a); va_end(a); printf("\n"); }
DWORD twe_main_tid;
int twe_relcache_install(void);
void twe_relcache_stats(unsigned long long *hit, unsigned long long *miss, unsigned long long *pass);

static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

/* The engine's hash map as sub_45AE8D reads it: buckets vector at +8/+0xC (begin/end), count at +0x14;
   node = { next, key, value }. */
typedef struct Node { struct Node *next; uint32_t key; int value; } Node;
typedef struct { uint32_t pad0, pad1; Node **begin, **end; uint32_t pad4, count; } Map;
static Node *buckets130[7], *buckets134[7];
static Map map130 = { 0, 0, buckets130, buckets130 + 7, 0, 0 }, map134 = { 0, 0, buckets134, buckets134 + 7, 0, 0 };
static void put(Map *m, Node *n) { n->next = m->begin[n->key % 7]; m->begin[n->key % 7] = n; m->count++; }

typedef int (__fastcall *RelFn)(void *player, void *edx, void *team);

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    int rc = ei_child(); if (rc >= 0) return rc;
    const char *path = ei_default_path();
    uint8_t *img = ei_load(path);
    if (!img) { FILE *f = fopen(path, "rb"); if (f) { fclose(f); return 1; } return 0; }
    twe_main_tid = GetCurrentThreadId();
    MH_Initialize();

    twe_exe_kind = TWE_EXE_UNKNOWN;
    CHECK(twe_relcache_install() == 0, "refused on an unknown executable");
    twe_exe_kind = TWE_EXE_GAME;
    uint8_t keep = *(uint8_t *)(TWE_S_RC2_PLAYER_FN + 20); *(uint8_t *)(TWE_S_RC2_PLAYER_FN + 20) ^= 1;
    CHECK(twe_relcache_install() == 0, "refused when one byte of the player lookup differs");
    *(uint8_t *)(TWE_S_RC2_PLAYER_FN + 20) = keep;
    CHECK(twe_relcache_install() == 1, "installed on the " TWE_GAME_SHORT " image");

    /* single-player skirmish, frame 100 */
    static uint8_t gl[0x200], rec[0x100];
    *(uintptr_t *)TWE_S_GAME_LOGIC = (uintptr_t)gl; *(uintptr_t *)TWE_S_SP_RECORDER = (uintptr_t)rec;
    *(uint32_t *)(gl + TWE_S_RS_GAME_MODE_OFF) = 2; *(uint32_t *)(rec + TWE_S_SP_REC_MODE_OFF) = 2;
    *(uint32_t *)(gl + TWE_S_LOGIC_FRAME_OFF) = 100;

    static uint8_t player[0x200], owner[0x100], proto[0x20], team[0x20], team2[0x20];
    *(Map **)(player + 0x130) = &map130; *(Map **)(player + 0x134) = &map134;
    *(uint32_t *)(owner + 0x48) = 3;                                   /* the other player's index */
    *(uint8_t **)(proto + 8) = owner; *(uint8_t **)(team + 4) = proto; *(uint32_t *)(team + 8) = 1001;
    *(uint8_t **)(team2 + 4) = proto; *(uint32_t *)(team2 + 8) = 1002;
    static Node pnode = { NULL, 3, 2 }, tnode = { NULL, 1002, 0 };
    put(&map130, &pnode); put(&map134, &tnode);
    RelFn rel = (RelFn)TWE_S_RC2_FN;

    CHECK(rel(player, NULL, team) == 2, "team without an override: the owner's relationship (allies, 2)");
    CHECK(rel(player, NULL, team2) == 0, "team override (enemies, 0)");
    CHECK(rel(player, NULL, NULL) == 1, "no team: neutral (1)");
    unsigned long long h, m, p; twe_relcache_stats(&h, &m, &p);
    CHECK(rel(player, NULL, team) == 2, "asked again: same answer");
    unsigned long long h2, m2, p2; twe_relcache_stats(&h2, &m2, &p2);
    CHECK(h2 == h + 1 && m2 == m, "answered from the cache (hits %llu, misses %llu)", h2, m2);
    pnode.value = 0;
    CHECK(rel(player, NULL, team) == 2, "a mid-frame change is not seen in the same frame (non-exact by design)");
    *(uint32_t *)(gl + TWE_S_LOGIC_FRAME_OFF) = 101;
    CHECK(rel(player, NULL, team) == 0, "seen from the next frame");
    *(uint32_t *)(gl + TWE_S_RS_GAME_MODE_OFF) = 1;                    /* LAN (a new game: the frame changes) */
    *(uint32_t *)(gl + TWE_S_LOGIC_FRAME_OFF) = 5;
    pnode.value = 2;
    CHECK(rel(player, NULL, team) == 2, "LAN game: the engine answers directly (change seen at once)");
    *(uint32_t *)(gl + TWE_S_RS_GAME_MODE_OFF) = 2; *(uint32_t *)(rec + TWE_S_SP_REC_MODE_OFF) = 1;
    *(uint32_t *)(gl + TWE_S_LOGIC_FRAME_OFF) = 6;
    pnode.value = 0;
    CHECK(rel(player, NULL, team) == 0, "replay playback: the engine answers directly");
    pnode.value = 2;
    CHECK(rel(player, NULL, team) == 2, "replay playback: a change is seen at once (no caching)");
    printf(failures ? "FAILED (%d)\n" : "ALL PASSED\n", failures);
    return failures != 0;
}
#endif

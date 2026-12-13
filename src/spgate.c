/* The single-player gate: is this a single-player game being played, not multiplayer and not a replay?

   Game mode: GameLogic+0x11C. GameLogic::isInMultiplayerGame (0x456A65) returns mode == 1 || mode == 5
   (LAN and online); skirmish and campaign are 0 and 2 (SAGE's enum; checked live, docs/SP_GATE.md). Any other
   value is treated as unsure (0).
   Replay: TheRecorder (0xC11180) +0x18 is the recorder mode. Playback start (0x6363BA) stores 1 there; other
   paths store 2 (none) or 0 (recording). The phase driver itself tests it (0x62EAD8: mov eax, [rec]; test; je; cmp [eax+0x18], 1).
   Anything but 0 or 2 there counts as playback (unsure -> 0).
   Gate: the build's code layout (TWE_EXE_GAME) and the exact bytes of the three places the meaning comes from;
   checked once. The addresses above are Tiberium Wars 1.9's; each build's own (and the bytes) come from its
   sites_<game>.h (Kane's Wrath 1.2: game mode at +0x120, recorder 0xC0D25C, the same values). A build without
   these sites answers 0. */
#include "twe.h"
#include "spgate.h"
#include <string.h>

int twe_sp_decide(int have_logic, uint32_t mode, int have_rec, uint32_t rec_mode) {
    if (!have_logic || !have_rec) return 0;                 /* no game yet, or unsure */
    if (mode != 0 && mode != 2) return 0;                   /* 1 LAN, 5 online, anything else unsure */
    if (rec_mode != 0 && rec_mode != 2) return 0;           /* 1 playback, anything else unsure */
    return 1;
}

#ifdef TWE_S_SP_RECORDER
static const uint8_t mp_fn[14]   = TWE_S_SP_MP_FN_BYTES;        /* isInMultiplayerGame: mov eax,[ecx+mode]; cmp 1; je; cmp 5 */
static const uint8_t play_set[12] = TWE_S_SP_PLAY_SET_BYTES;    /* playback start: mov eax,[rec]; mov [eax+18h],1 */
static const uint8_t play_test[13] = TWE_S_SP_PLAY_TEST_BYTES;  /* phase driver: mov eax,[rec]; test; je; cmp [eax+18h],1 */
static volatile LONG gate = -1;        /* -1 not checked, 0 refused, 1 ok */
static volatile LONG last = -1;         /* last logged state: answer | mode << 1 | recorder mode << 9 */

static int gate_ok(void) {
    LONG g = gate;
    if (g >= 0) return g;
    g = twe_exe_kind == TWE_EXE_GAME && !memcmp((const void *)TWE_S_RS_MP_FN, mp_fn, sizeof mp_fn) &&
        !memcmp((const void *)TWE_S_SP_PLAY_SET, play_set, sizeof play_set) &&
        !memcmp((const void *)TWE_S_SP_PLAY_TEST, play_test, sizeof play_test);
    if (InterlockedCompareExchange(&gate, g, -1) == -1)
        twe_log("spgate: %s", g ? "single-player gate armed (game mode, recorder mode)" : "code differs: non-exact features stay off");
    return gate;
}

int twe_sp_only_active(void) {
    if (!gate_ok()) return 0;
    uint8_t *gl = *(uint8_t *volatile *)TWE_S_GAME_LOGIC;
    uint8_t *rec = *(uint8_t *volatile *)TWE_S_SP_RECORDER;
    uint32_t mode = gl ? *(volatile uint32_t *)(gl + TWE_S_RS_GAME_MODE_OFF) : 0xFFFFFFFFu;
    uint32_t rm = rec ? *(volatile uint32_t *)(rec + TWE_S_SP_REC_MODE_OFF) : 0xFFFFFFFFu;
    int r = twe_sp_decide(gl != NULL, mode, rec != NULL, rm);
    LONG st = r | (LONG)(mode & 0xFF) << 1 | (LONG)(rm & 0xFF) << 9 | (gl ? 0 : 1 << 17) | (rec ? 0 : 1 << 18);
    if (last != st && InterlockedExchange(&last, st) != st)     /* plain read first: no locked instruction per call */
        twe_log("spgate: non-exact features %s (game mode %d, recorder mode %d)", r ? "ON: single-player game" : "OFF", (int)mode, (int)rm);
    return r;
}
#else
int twe_sp_only_active(void) { return 0; }
#endif

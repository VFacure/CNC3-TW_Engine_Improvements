/* The single-player gate (src/spgate.c): the decision table, the byte gate on the engine image, and the gate
   reading TheGameLogic / TheRecorder (fake objects planted in the mapped image's globals). */
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "engine_image.h"
#include "twe.h"
#include "spgate.h"

#ifndef TWE_S_SP_RECORDER
#include <stdio.h>
void twe_log(const char *fmt, ...) { (void)fmt; }
DWORD twe_main_tid;
int main(void) { printf("SKIP The single-player gate: no sites for " TWE_GAME_SHORT "\n"); return 0; }
#else

static int nlog; static char lastlog[256];
void twe_log(const char *fmt, ...) { va_list a; va_start(a, fmt); vsnprintf(lastlog, sizeof lastlog, fmt, a); va_end(a); nlog++; }
DWORD twe_main_tid;

static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    int rc = ei_child(); if (rc >= 0) return rc;
    /* decision table */
    CHECK(twe_sp_decide(1, 2, 1, 0) == 1 && twe_sp_decide(1, 0, 1, 0) == 1 && twe_sp_decide(1, 2, 1, 2) == 1, "skirmish/campaign, recording or idle recorder: on");
    CHECK(twe_sp_decide(1, 1, 1, 0) == 0 && twe_sp_decide(1, 5, 1, 0) == 0, "LAN (1) and online (5): off");
    CHECK(twe_sp_decide(1, 2, 1, 1) == 0, "replay playback (recorder mode 1): off");
    CHECK(twe_sp_decide(0, 2, 1, 0) == 0 && twe_sp_decide(1, 2, 0, 0) == 0, "no GameLogic or no recorder: off");
    CHECK(twe_sp_decide(1, 3, 1, 0) == 0 && twe_sp_decide(1, 2, 1, 7) == 0 && twe_sp_decide(1, 0xFFFFFFFFu, 1, 0) == 0, "unknown modes: off");

    const char *path = ei_default_path();
    uint8_t *img = ei_load(path);
    if (!img) { FILE *f = fopen(path, "rb"); if (f) { fclose(f); return 1; } printf(failures ? "FAILED\n" : "ALL PASSED (no engine image)\n"); return failures != 0; }
    twe_main_tid = GetCurrentThreadId();

    twe_exe_kind = TWE_EXE_GAME;
    *(uintptr_t *)TWE_S_GAME_LOGIC = 0; *(uintptr_t *)TWE_S_SP_RECORDER = 0;
    CHECK(twe_sp_only_active() == 0, "before a game exists: off");
    CHECK(strstr(lastlog, "OFF") != NULL, "decision logged (%s)", lastlog);
    static uint8_t gl[0x200], rec[0x3000];
    *(uintptr_t *)TWE_S_GAME_LOGIC = (uintptr_t)gl; *(uintptr_t *)TWE_S_SP_RECORDER = (uintptr_t)rec;
    *(uint32_t *)(gl + TWE_S_RS_GAME_MODE_OFF) = 2; *(uint32_t *)(rec + TWE_S_SP_REC_MODE_OFF) = 0;
    int n0 = nlog;
    CHECK(twe_sp_only_active() == 1, "skirmish being recorded: on");
    CHECK(nlog == n0 + 1 && strstr(lastlog, "ON"), "change logged once (%s)", lastlog);
    twe_sp_only_active(); CHECK(nlog == n0 + 1, "no log while unchanged");
    *(uint32_t *)(rec + TWE_S_SP_REC_MODE_OFF) = 1;
    CHECK(twe_sp_only_active() == 0, "replay playback: off");
    *(uint32_t *)(rec + TWE_S_SP_REC_MODE_OFF) = 2; *(uint32_t *)(gl + TWE_S_RS_GAME_MODE_OFF) = 1;
    CHECK(twe_sp_only_active() == 0, "LAN game: off");
    *(uint32_t *)(gl + TWE_S_RS_GAME_MODE_OFF) = 5;
    CHECK(twe_sp_only_active() == 0, "online game: off");
    *(uint32_t *)(gl + TWE_S_RS_GAME_MODE_OFF) = 0;
    CHECK(twe_sp_only_active() == 1, "campaign: on");
    printf(failures ? "FAILED (%d)\n" : "ALL PASSED\n", failures);
    return failures != 0;
}
#endif

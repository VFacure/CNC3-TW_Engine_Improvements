/* Smoke test of the engine-image host: map cnc3game.dat at 0x400000, run the engine's own FPU-mode
   routine (0x987F55: _fpreset, then x87 precision 24-bit and round-to-nearest) in place and check the
   resulting x87 control word. Skips (exit 0) when the sandbox copy of the engine is absent. */
#include <stdio.h>
#include <string.h>
#include "engine_image.h"
#include "twe.h"
#include "oom_sites.h"
#include "lua_sites.h"

void twe_log(const char *fmt, ...) { (void)fmt; }   /* src/renderlock.c is linked into every engine test */
DWORD twe_main_tid;
static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static unsigned short x87_cw(void) { unsigned short cw; __asm__ volatile("fnstcw %0" : "=m"(cw)); return cw; }
static void set_x87_cw(unsigned short cw) { __asm__ volatile("fldcw %0" :: "m"(cw)); }

int main(void) {
    int rc = ei_child(); if (rc >= 0) return rc;
    const char *path = ei_default_path();
    uint8_t *img = ei_load(path);
    if (!img) { FILE *f = fopen(path, "rb"); if (f) { fclose(f); return 1; } return 0; }
    CHECK(img == (uint8_t *)0x400000, "engine mapped at 0x400000 (%u imports bound, %u trapped)", ei_bound, ei_trapped);
    static const uint8_t expect[] = TWE_S_SET_FP_MODE_HEAD;   /* call [_fpreset] */
    CHECK(!memcmp(img + (TWE_S_SET_FP_MODE - 0x400000), expect, sizeof expect), "SetFPMode bytes at %08x match the " TWE_GAME_SHORT " image", TWE_S_SET_FP_MODE);
    set_x87_cw(0x037F);                               /* default: 64-bit precision, round nearest */
    void (*set_fp_mode)(void) = (void (*)(void))(uintptr_t)TWE_S_SET_FP_MODE;
    set_fp_mode();
    unsigned short cw = x87_cw();
    CHECK((cw & 0x0300) == 0x0000, "precision control = 24-bit after the engine routine (cw=%04x)", cw);
    CHECK((cw & 0x0C00) == 0x0000, "rounding = nearest (cw=%04x)", cw);
    set_x87_cw(0x037F);
    CHECK(twe_oom_sites_ok(), "out-of-memory report: registration, setter and allocator call bytes match the " TWE_GAME_SHORT " image");
    CHECK(twe_lua_sites_ok(), "plugin script API: Lua C API and script-engine init bytes match the " TWE_GAME_SHORT " image");
    printf(failures ? "FAILED (%d)\n" : "ALL PASSED\n", failures);
    return failures != 0;
}

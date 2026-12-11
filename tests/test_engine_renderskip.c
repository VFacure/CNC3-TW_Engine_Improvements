/* RenderOncePerTick (src/renderskip.c): byte gate and patch on the engine image, the patched site run in
   place (eax = ratio, edx = 0, other registers kept), and the enter/pace/leave decision on synthetic
   tick times. */
#include <stdio.h>
#include <string.h>
#include "engine_image.h"
#include "twe.h"

void twe_log(const char *fmt, ...) { (void)fmt; }
DWORD twe_main_tid;
int twe_renderskip_install(void);
uint32_t twe_rs_decide(LONGLONG dt, LONGLONG period, uint32_t ratio, LONGLONG *wait);
extern uintptr_t twe_rs_resume;

static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

__attribute__((used)) uint32_t g_out[6];
__attribute__((naked)) static void capture(void) {
    __asm__ volatile("movl %eax, _g_out\n\tmovl %edx, _g_out+4\n\tmovl %ecx, _g_out+8\n\tmovl %ebx, _g_out+12\n\tmovl %esi, _g_out+16\n\tmovl %edi, _g_out+20\n\tret");
}
__attribute__((used)) uintptr_t g_site_at = TWE_S_RS_SITE;
/* Runs the site with edi = phase and sentinels in the other registers. */
__attribute__((naked)) static void run_site(int phase) {
    __asm__ volatile("pushl %ebx\n\tpushl %esi\n\tpushl %edi\n\t"
                     "movl 16(%esp), %edi\n\tmovl $0x1234, %ecx\n\tmovl $0x5678, %ebx\n\tmovl $0x9ABC, %esi\n\tmovl $77, %edx\n\t"
                     "movl _g_site_at, %eax\n\tcall *%eax\n\t"
                     "popl %edi\n\tpopl %esi\n\tpopl %ebx\n\tret");
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    int rc = ei_child(); if (rc >= 0) return rc;
    const char *path = ei_default_path();
    uint8_t *img = ei_load(path);
    if (!img) { FILE *f = fopen(path, "rb"); if (f) { fclose(f); return 1; } return 0; }
    twe_main_tid = GetCurrentThreadId();
    CHECK(*(uint32_t *)TWE_S_RS_RENDER_FPS == 30 && *(uint32_t *)TWE_S_RS_LOGIC_FPS == 15, "image: 30 render / 15 logic frames per second");

    twe_exe_kind = TWE_EXE_UNKNOWN;
    CHECK(twe_renderskip_install() == 0, "refused on an unknown executable");
    twe_exe_kind = TWE_EXE_GAME;
    CHECK(twe_renderskip_install() == 1, "installed on the " TWE_GAME_SHORT " image");
    CHECK(*(uint8_t *)TWE_S_RS_SITE == 0xE9, "site jumps to the stub");
    CHECK(twe_renderskip_install() == 0, "second install refused (bytes changed)");

    twe_rs_resume = (uintptr_t)capture;
    static uint8_t fake_logic[0x200];
    *(uintptr_t *)TWE_S_GAME_LOGIC = (uintptr_t)fake_logic;
    *(uint32_t *)(fake_logic + TWE_S_RS_GAME_MODE_OFF) = 2;                      /* skirmish */
    run_site(4);
    CHECK(g_out[0] == 2 && g_out[1] == 0 && g_out[2] == 0x1234 && g_out[3] == 0x5678 && g_out[4] == 0x9ABC && g_out[5] == 4,
          "mid-tick phase: eax=2 edx=0, ecx ebx esi edi kept (%u %u %x)", g_out[0], g_out[1], g_out[2]);
    run_site(1);
    CHECK(g_out[0] == 2 && g_out[5] == 1, "first tick start: normal ratio 2");
    /* Force the slow path: three tick starts far apart in skirmish -> ratio 1; in a LAN/internet game never. */
    Sleep(120); run_site(1); Sleep(120); run_site(1); Sleep(120); run_site(1); Sleep(120); run_site(1);
    CHECK(g_out[0] == 1, "skirmish, ticks of 120 ms: one render per tick (%u)", g_out[0]);
    *(uint32_t *)(fake_logic + TWE_S_RS_GAME_MODE_OFF) = 5;
    int all2 = 1; for (int i = 0; i < 4; i++) { Sleep(120); run_site(1); all2 &= g_out[0] == 2; }
    CHECK(all2, "internet game (mode 5): always 2 renders per tick");
    *(uint32_t *)(fake_logic + TWE_S_RS_GAME_MODE_OFF) = 1;
    all2 = 1; for (int i = 0; i < 4; i++) { Sleep(120); run_site(1); all2 &= g_out[0] == 2; }
    CHECK(all2, "LAN game (mode 1): always 2 renders per tick");
    *(uintptr_t *)TWE_S_GAME_LOGIC = 0;
    run_site(1); CHECK(g_out[0] == 2, "no GameLogic: 2 renders per tick");

    /* Decision on synthetic times: period 100. */
    LONGLONG w; uint32_t r; int ok = 1;
    for (int i = 0; i < 5; i++) { r = twe_rs_decide(100, 100, 2, &w); ok &= r == 2 && w == 0; }
    CHECK(ok, "on time: stays at 2 renders per tick, no wait");
    r = twe_rs_decide(115, 100, 2, &w); ok = r == 2;
    r = twe_rs_decide(115, 100, 2, &w); ok &= r == 2;
    r = twe_rs_decide(100, 100, 2, &w); ok &= r == 2;            /* streak broken */
    r = twe_rs_decide(115, 100, 2, &w); ok &= r == 2;
    r = twe_rs_decide(115, 100, 2, &w); ok &= r == 2;
    r = twe_rs_decide(115, 100, 2, &w); ok &= r == 1;            /* third slow tick in a row */
    CHECK(ok, "enters one render per tick after 3 slow ticks in a row");
    r = twe_rs_decide(130, 100, 2, &w); CHECK(r == 1 && w == 0, "still behind: one render per tick, no wait");
    r = twe_rs_decide(90, 100, 2, &w); CHECK(r == 1 && w == 10, "slightly early: waits to keep normal speed (wait %lld)", w);
    r = twe_rs_decide(50, 100, 2, &w); ok = r == 1 && w == 50;
    r = twe_rs_decide(60, 100, 2, &w); ok &= r == 1 && w == 40;
    r = twe_rs_decide(60, 100, 2, &w); ok &= r == 2 && w == 40;  /* third tick with > 30 % spare */
    CHECK(ok, "leaves after 3 ticks with more than 30 %% spare, still pacing the last one");
    r = twe_rs_decide(50, 100, 2, &w); CHECK(r == 2 && w == 0, "normal mode: no pacing (the engine's limiter does it)");
    r = twe_rs_decide(500, 100, 1, &w); CHECK(r == 1 && w == 0, "ratio already 1: untouched");
    printf(failures ? "FAILED (%d)\n" : "ALL PASSED\n", failures);
    return failures != 0;
}

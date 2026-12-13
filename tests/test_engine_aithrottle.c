/* AISpecialPowerThrottle (src/aithrottle.c) on the real engine code.
   The patched tail of AISpecialPowerUpdate::update (0x6B7B73 .. the epilogue at 0x6B7BA9) is run on its own: the
   harness builds the function's frame (push ebp; mov ebp,esp; sub esp,10h; push ebx/esi/edi), points esi at a fake
   update module whose AISpecialPower object returns a chosen sleep from its vtable slot 4, and jumps to the site; the
   engine's own epilogue returns to the harness. First on the original bytes, then with the patch installed and the
   single-player gate forced off and on: off must give the original sleep for every input, on must multiply ordinary
   sleeps by the factor and leave 0, negative, "forever" and overflowing sleeps alone. Registers ebx/esi/edi and the
   stack must come back balanced (the harness checks esp and the callee-saved values it planted). */
#include <stdio.h>
#include <string.h>
#include "engine_image.h"
#include "twe.h"

#ifdef TWE_GAME_KW
#include <stdio.h>
void twe_log(const char *fmt, ...) { (void)fmt; }
DWORD twe_main_tid;
int main(void) { printf("SKIP AISpecialPowerThrottle exists only in the Tiberium Wars build\n"); return 0; }
#else

void twe_log(const char *fmt, ...) { (void)fmt; }
DWORD twe_main_tid;
int twe_aithrottle_install(int factor);
void twe_ait_stats(unsigned long long *scaled, unsigned long long *passed);
extern int (*twe_ait_gate)(void);

static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

__attribute__((used)) uint32_t g_esi, g_frames, g_self, g_after[4], g_esp_before, g_esp_after;
__attribute__((used)) uintptr_t g_entry = TWE_S_AIT_SITE;

/* thiscall vtable slot 4: records ecx, returns g_frames. */
__attribute__((naked)) static void fake_sleep(void) {
    __asm__ volatile("movl %ecx, _g_self\n\tmovl _g_frames, %eax\n\tret");
}
/* Builds the update function's frame, plants known callee-saved values and enters the tail. */
__attribute__((naked)) static int run_tail(void) {
    __asm__ volatile("movl %esp, _g_esp_before\n\t"
                     "pushl %ebx\n\tpushl %esi\n\tpushl %edi\n\t"
                     "call 1f\n\t"
                     "movl %ebx, _g_after\n\tmovl %esi, _g_after+4\n\tmovl %edi, _g_after+8\n\t"
                     "popl %edi\n\tpopl %esi\n\tpopl %ebx\n\t"
                     "movl %esp, _g_esp_after\n\t"
                     "ret\n"
                     "1:\n\t"
                     "pushl %ebp\n\tmovl %esp, %ebp\n\tsubl $0x10, %esp\n\t"
                     "pushl $0x13579BDF\n\tpushl _g_esi\n\tpushl $0x2468ACE0\n\t"   /* the frame's ebx, esi, edi */
                     "movl $0x13579BDF, %ebx\n\tmovl _g_esi, %esi\n\tmovl $0x2468ACE0, %edi\n\t"
                     "jmp *_g_entry");
}

static void *fake_vtbl[8];
static struct { uint32_t pad[6]; void *obj; } fake_iface;   /* esi points here: [esi+18h] = the power object */
static struct { void **vtbl; } fake_power;
static int gate_value;
static int fake_gate(void) { return gate_value; }

static int call(uint32_t frames) {
    g_frames = frames; g_self = 0;
    int r = run_tail();
    return r;
}

int main(void) {
    int rc = ei_child(); if (rc >= 0) return rc;
    const char *path = ei_default_path();
    uint8_t *img = ei_load(path);
    if (!img) { FILE *f = fopen(path, "rb"); if (f) { fclose(f); return 1; } printf("SKIP no engine image\n"); return 0; }
    twe_main_tid = GetCurrentThreadId();
    fake_vtbl[4] = (void *)fake_sleep;
    fake_power.vtbl = fake_vtbl;
    fake_iface.obj = &fake_power;
    g_esi = (uint32_t)(uintptr_t)&fake_iface;

    static const uint32_t in[] = { 1, 2, 3, 15, 30, 75, 150, 900, 0, 0xFFFFFFFFu, 0x80000000u, 0x3FFFFFFFu, 0x0FFFFFFFu, 0x10000000u, 0x0FFFFFFEu };
    enum { N = sizeof in / sizeof *in };
    int orig[N], bad = 0;
    for (int i = 0; i < N; i++) {
        orig[i] = call(in[i]);
        if (g_self != (uint32_t)(uintptr_t)&fake_power || g_after[0] != 0x13579BDF || g_after[1] != g_esi || g_after[2] != 0x2468ACE0 || g_esp_after != g_esp_before) bad++;
    }
    CHECK(!bad, "original tail: power object passed in ecx, callee-saved registers and stack restored (%d inputs)", N);
    bad = 0; for (int i = 0; i < N; i++) if (orig[i] != (int)in[i]) bad++;
    CHECK(!bad, "original tail returns the power's sleep unchanged");

    twe_exe_kind = TWE_EXE_UNKNOWN;
    CHECK(twe_aithrottle_install(4) == 0, "refused on an unknown exe");
    twe_exe_kind = TWE_EXE_GAME;
    twe_ait_gate = fake_gate;
    CHECK(twe_aithrottle_install(4) == 1, "install on the " TWE_GAME_SHORT " image");
    CHECK(twe_aithrottle_install(4) == 0, "second install refused (function hash changed)");
    CHECK(*(uint8_t *)TWE_S_AIT_SITE == 0xE9, "site patched");

    gate_value = 0; bad = 0;
    for (int i = 0; i < N; i++) {
        int r = call(in[i]);
        if (r != orig[i] || g_self != (uint32_t)(uintptr_t)&fake_power || g_after[0] != 0x13579BDF || g_after[1] != g_esi || g_after[2] != 0x2468ACE0 || g_esp_after != g_esp_before) bad++;
    }
    CHECK(!bad, "gate off (multiplayer, replay, no game): every sleep identical to the original, registers and stack restored");

    gate_value = 1; bad = 0;
    for (int i = 0; i < N; i++) {
        int f = (int)in[i], want = (f > 0 && f < 0x3FFFFFFF / 4) ? f * 4 : f;
        int r = call(in[i]);
        if (r != want || g_after[0] != 0x13579BDF || g_after[1] != g_esi || g_after[2] != 0x2468ACE0 || g_esp_after != g_esp_before) { bad++; printf("  in %u: got %d want %d\n", in[i], r, want); }
    }
    CHECK(!bad, "gate on (single player): ordinary sleeps x4; 0, negative, forever and overflowing sleeps unchanged");
    CHECK(call(30) == 120 && call(0x3FFFFFFF) == 0x3FFFFFFF, "examples: 30 frames -> 120; forever stays forever");

    unsigned long long sc, ps; twe_ait_stats(&sc, &ps);
    CHECK(sc > 0 && ps > 0, "counters: %llu scaled, %llu passed through", sc, ps);
    printf(failures ? "FAILED (%d)\n" : "ALL PASSED\n", failures);
    return failures != 0;
}
#endif

/* AIBuffScanShare (src/aibuffshare.c) on the engine image.
   The evaluator itself needs a running game, so the test replaces it with a counting fake (twe_abs_orig) and keeps
   everything else real: the install check on the engine's vtable slot and evaluator bytes, the call through the
   patched slot with the engine's thiscall convention (ecx = power, one stack argument, callee pops it), and the
   engine's own Object -> controlling player getter (0x6A00A6 -> 0x56A305) on fake objects. Checks: gate off and other
   threads always run the evaluator; with the gate on a 0 answer is shared per (player, template) for exactly the
   window and never across players, templates or a new game; a 1 answer is never shared. */
#include <stdio.h>
#include <string.h>
#include "engine_image.h"
#include "twe.h"

#ifndef TWE_S_ABS_VTBL
#include <stdio.h>
void twe_log(const char *fmt, ...) { (void)fmt; }
DWORD twe_main_tid;
int main(void) { printf("SKIP AIBuffScanShare: no sites for " TWE_GAME_SHORT "\n"); return 0; }
#else

void twe_log(const char *fmt, ...) { (void)fmt; }
DWORD twe_main_tid;
int twe_aibuffshare_install(int frames);
void twe_abs_stats(unsigned long long *hit, unsigned long long *miss, unsigned long long *pass);
extern int (*twe_abs_gate)(void);
typedef uint8_t (__fastcall *EvalFn)(void *self, void *edx, void *unit);
extern EvalFn twe_abs_orig;

static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static int gate_value, calls, answer;
static void *last_self, *last_unit;
static int fake_gate(void) { return gate_value; }
static uint8_t __fastcall fake_eval(void *self, void *edx, void *unit) { (void)edx; calls++; last_self = self; last_unit = unit; return (uint8_t)answer; }

/* Fake objects shaped for the player getter (TW 0x6A00A6): unit+team offset (0x33C TW, 0x348 KW) -> team; team+4 -> owner
   record; record+8 -> player. */
typedef struct { uint8_t pad[TWE_S_ABS_UNIT_TEAM_OFF]; void *team; } Unit;
typedef struct { uint32_t a, b; void *player; } Rec;
typedef struct { uint32_t a; Rec *rec; } Team;
static Unit units[4]; static Team teams[2]; static Rec recs[2]; static int players[2];
typedef struct { void *vtbl; void *data; } Power;
static Power pw[2]; static int datas[2];
static uint8_t logic[0x100], logic2[0x100];

__attribute__((used)) uint32_t g_self, g_unit, g_slot, g_esp0, g_esp1;
/* thiscall through the patched slot; returns al. Records esp to prove the callee popped its argument. */
__attribute__((naked)) static uint32_t call_slot(void) {
    __asm__ volatile("pushl %ebx\n\tpushl %esi\n\tpushl %edi\n\t"
                     "movl %esp, _g_esp0\n\t"
                     "movl _g_self, %ecx\n\tpushl _g_unit\n\tmovl _g_slot, %eax\n\tcall *(%eax)\n\t"
                     "movl %esp, _g_esp1\n\t"
                     "movzbl %al, %eax\n\t"
                     "popl %edi\n\tpopl %esi\n\tpopl %ebx\n\tret");
}
static int ev(int p, int u) { g_self = (uint32_t)(uintptr_t)&pw[p]; g_unit = (uint32_t)(uintptr_t)&units[u]; return (int)call_slot(); }
static void set_frame(uint8_t *gl, uint32_t f) { *(uint32_t *)(gl + TWE_S_LOGIC_FRAME_OFF) = f; *(uint8_t **)TWE_S_GAME_LOGIC = gl; }
static DWORD WINAPI other_thread(void *p) { (void)p; return (DWORD)ev(0, 1); }

int main(void) {
    int rc = ei_child(); if (rc >= 0) return rc;
    const char *path = ei_default_path();
    uint8_t *img = ei_load(path);
    if (!img) { FILE *f = fopen(path, "rb"); if (f) { fclose(f); return 1; } printf("SKIP no engine image\n"); return 0; }
    twe_main_tid = GetCurrentThreadId();
    for (int i = 0; i < 2; i++) { recs[i].player = &players[i]; teams[i].rec = &recs[i]; pw[i].data = &datas[i]; }
    units[0].team = &teams[0]; units[1].team = &teams[0]; units[2].team = &teams[1]; units[3].team = &teams[0];
    g_slot = TWE_S_ABS_VTBL + 11 * 4;

    twe_exe_kind = TWE_EXE_UNKNOWN;
    CHECK(twe_aibuffshare_install(15) == 0, "refused on an unknown exe");
    twe_exe_kind = TWE_EXE_GAME;
    CHECK(twe_aibuffshare_install(15) == 1, "install on the " TWE_GAME_SHORT " image");
    CHECK(*(uintptr_t *)g_slot != TWE_S_ABS_FN, "vtable slot 11 replaced");
    CHECK(twe_aibuffshare_install(15) == 0, "second install refused (slot no longer holds the evaluator)");
    twe_abs_gate = fake_gate; twe_abs_orig = fake_eval;

    set_frame(logic, 1000); answer = 0;
    gate_value = 0; calls = 0;
    for (int i = 0; i < 5; i++) ev(0, i & 1);
    CHECK(calls == 5 && g_esp0 == g_esp1, "gate off: every evaluation runs (5 of 5), thiscall argument popped");
    CHECK(last_self == &pw[0] && last_unit == &units[0], "the evaluator gets the same power and unit");

    gate_value = 1; calls = 0;
    int r0 = ev(0, 0), r1 = ev(0, 1), r2 = ev(0, 3);
    CHECK(calls == 1 && r0 == 0 && r1 == 0 && r2 == 0, "gate on: a 0 answer is shared by the same player's units (1 scan for 3)");
    calls = 0; ev(0, 2);
    CHECK(calls == 1, "another player scans for itself");
    calls = 0; ev(1, 0);
    CHECK(calls == 1, "another template scans for itself");
    calls = 0; set_frame(logic, 1014); ev(0, 1);
    CHECK(calls == 0, "still shared 14 frames later");
    set_frame(logic, 1015); ev(0, 1);
    CHECK(calls == 1, "scans again after 15 frames");
    calls = 0; set_frame(logic, 900); ev(0, 1);
    CHECK(calls == 1, "a frame counter that went back (new game) scans");
    calls = 0; set_frame(logic2, 1016); ev(0, 1);
    CHECK(calls == 1, "a different GameLogic (new game) scans");

    set_frame(logic, 2000); answer = 1; calls = 0;
    int a = ev(0, 0), b = ev(0, 1);
    CHECK(calls == 2 && a == 1 && b == 1, "a 1 answer (cast) is never shared");
    answer = 0; ev(0, 0); answer = 1; calls = 0; set_frame(logic, 2001);
    CHECK(ev(0, 1) == 0 && calls == 0, "a 0 answer after a cast is shared again");

    calls = 0; HANDLE th = CreateThread(NULL, 0, other_thread, NULL, 0, NULL);
    WaitForSingleObject(th, INFINITE); CloseHandle(th);
    CHECK(calls == 1, "another thread always runs the evaluator");

    unsigned long long h, m, p; twe_abs_stats(&h, &m, &p);
    CHECK(h > 0 && m > 0 && p > 0, "counters: %llu shared, %llu run, %llu passed through", h, m, p);
    printf(failures ? "FAILED (%d)\n" : "ALL PASSED\n", failures);
    return failures != 0;
}
#endif

/* UpdatePrefetch (src/updprefetch.c), instruction-level differential test on the real engine code.
   The patched sites sit inside GameLogic::update, which cannot run in the host, so each patched
   sequence is run on its own: the harness loads every register, jumps to the site, and a capture jump
   placed at the resume point records every register. Run first on the engine's original bytes, then with
   the patch installed: eax ebx ecx edx esi edi ebp esp and all memory must be identical (flags are dead at
   the resume points: the next instruction is `test`). Inputs: vectors of 0..80 slots holding real,
   NULL and garbage module pointers, every valid index. Also a synthetic cold-cache timing of the
   scheduler's access pattern with and without the prefetch. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine_image.h"
#include "twe.h"

void twe_log(const char *fmt, ...) { (void)fmt; }
DWORD twe_main_tid;
int twe_updprefetch_install(void);

static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

__attribute__((used)) uint32_t g_in[7], g_out[8], g_saved_esp; __attribute__((used)) uintptr_t g_entry;
__attribute__((naked)) static void run_site(void) {
    __asm__ volatile("pushl %ebp\n\tpushl %ebx\n\tpushl %esi\n\tpushl %edi\n\t"
                     "movl %esp, _g_saved_esp\n\t"
                     "movl _g_in, %eax\n\tmovl _g_in+4, %ebx\n\tmovl _g_in+8, %ecx\n\tmovl _g_in+12, %edx\n\t"
                     "movl _g_in+16, %esi\n\tmovl _g_in+20, %edi\n\tmovl _g_in+24, %ebp\n\t"
                     "jmp *_g_entry");
}
__attribute__((naked)) static void capture(void) {
    __asm__ volatile("movl %eax, _g_out\n\tmovl %ebx, _g_out+4\n\tmovl %ecx, _g_out+8\n\tmovl %edx, _g_out+12\n\t"
                     "movl %esi, _g_out+16\n\tmovl %edi, _g_out+20\n\tmovl %ebp, _g_out+24\n\tmovl %esp, _g_out+28\n\t"
                     "movl _g_saved_esp, %esp\n\t"
                     "popl %edi\n\tpopl %esi\n\tpopl %ebx\n\tpopl %ebp\n\tret");
}

static uint8_t saved_a[5], saved_b[5];
static void put(uintptr_t at, const uint8_t *b, unsigned n) {
    DWORD old; VirtualProtect((void *)at, n, PAGE_EXECUTE_READWRITE, &old); memcpy((void *)at, b, n); VirtualProtect((void *)at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)at, n);
}
static void captures_on(void) {
    uint8_t j[5] = { 0xE9 }; int32_t rel;
    rel = (int32_t)((uintptr_t)capture - (TWE_S_UP_A_NEXT + 5)); memcpy(j + 1, &rel, 4); put(TWE_S_UP_A_NEXT, j, 5);
    rel = (int32_t)((uintptr_t)capture - (TWE_S_UP_B_NEXT + 5)); memcpy(j + 1, &rel, 4); put(TWE_S_UP_B_NEXT, j, 5);
}
static void captures_off(void) { put(TWE_S_UP_A_NEXT, saved_a, 5); put(TWE_S_UP_B_NEXT, saved_b, 5); }

static unsigned rng;
static uint32_t rnd(void) { rng = rng * 1103515245u + 12345u; uint32_t a = rng >> 16; rng = rng * 1103515245u + 12345u; return a << 16 | (rng >> 16); }

/* Arena: the vector header, the slot array, a fake stack frame and 64 module blocks. */
typedef struct { uint32_t vec[3]; uint32_t slots[96]; uint32_t frame[16]; uint8_t mods[64][32]; } Arena;
static Arena *ar;
typedef struct { uint32_t out[8]; uint32_t mem_hash; } Res;
static uint32_t fnv(const uint8_t *p, size_t n) { uint32_t h = 2166136261u; for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u; return h; }

static int ncase;
static Res res_ref[40000];
static int run_all(int check) {
    int bad = 0; ncase = 0;
    rng = 2024;
    for (int count = 0; count <= 80; count++) {
        for (int site = 0; site < 2; site++) {
            for (int idx = 0; idx < count || (count == 0 && idx == 0); idx++) {
                if (count == 0 && site == 0) break;
                memset(ar, 0xCC, sizeof *ar);
                for (int k = 0; k < 96; k++) {
                    uint32_t r = rnd() % 10;
                    ar->slots[k] = r < 6 ? (uint32_t)(uintptr_t)ar->mods[rnd() % 64] : r < 8 ? 0 : r == 8 ? 0xDEADBEEFu : 0xFFFFFFF0u;
                }
                ar->vec[0] = (uint32_t)(uintptr_t)ar->slots; ar->vec[1] = (uint32_t)(uintptr_t)(ar->slots + count); ar->vec[2] = ar->vec[1];
                uint32_t *ebp = &ar->frame[8];
                ebp[-3] = (uint32_t)idx;                                    /* [ebp-0Ch] = index (forward loop) */
                g_in[0] = rnd(); g_in[1] = rnd(); g_in[2] = rnd(); g_in[3] = rnd();
                g_in[4] = (uint32_t)(uintptr_t)ar->vec;                    /* esi */
                g_in[5] = site ? (uint32_t)(idx + 1) : rnd();              /* edi = index + 1 (backward loop) */
                g_in[6] = (uint32_t)(uintptr_t)ebp;
                g_entry = site ? TWE_S_UP_B_AT : TWE_S_UP_A_AT;
                run_site();
                Res r; memcpy(r.out, g_out, sizeof g_out); r.mem_hash = fnv((const uint8_t *)ar, sizeof *ar);
                if (r.out[7] != g_saved_esp) bad++;                         /* stack balanced at the resume point */
                if (check) { if (memcmp(&r, &res_ref[ncase], sizeof r)) { if (bad++ < 3) printf("  mismatch site %c count %d index %d\n", site ? 'B' : 'A', count, idx); } }
                else res_ref[ncase] = r;
                ncase++;
            }
        }
    }
    return bad;
}

/* Synthetic cold-cache timing of the scheduler's pattern: N module pointers into a 256 MB arena, load
   module+4 and compare with the frame (most asleep), with and without a prefetch DIST slots ahead. */
static double time_pattern(int pf) {
    enum { N = 400000 };
    static uint32_t *slots; static uint8_t *heap;
    if (!slots) {
        slots = malloc(N * 4); heap = VirtualAlloc(NULL, 256u << 20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        rng = 77; for (int i = 0; i < N; i++) { uint32_t off = (rnd() % ((256u << 20) / 64 - 1)) * 64; slots[i] = (uint32_t)(uintptr_t)(heap + off); ((uint32_t *)(heap + off))[1] = rnd() % 100; }
    }
    static uint8_t flush[64 << 20]; memset(flush, 1, sizeof flush);       /* evict the caches */
    LARGE_INTEGER f, t0, t1; QueryPerformanceFrequency(&f);
    volatile uint32_t awake = 0; uint32_t frame = 5;
    QueryPerformanceCounter(&t0);
    for (int i = 0; i < N; i++) {
        if (pf && i + 16 < N) __builtin_prefetch((const void *)(uintptr_t)(slots[i + 16] + 4));
        const uint32_t *m = (const uint32_t *)(uintptr_t)slots[i];
        if (m && m[1] <= frame) {                     /* an awake module: a dependent chain fills the out-of-order window */
            uint32_t x = m[1] + (uint32_t)i;
            for (int k = 0; k < 150; k++) x = x * 2654435761u + (x >> 7);
            awake += x;
        }
    }
    QueryPerformanceCounter(&t1);
    return (double)(t1.QuadPart - t0.QuadPart) * 1e9 / (double)f.QuadPart / N;
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    int rc = ei_child(); if (rc >= 0) return rc;
    const char *path = ei_default_path();
    uint8_t *img = ei_load(path);
    if (!img) { FILE *f = fopen(path, "rb"); if (f) { fclose(f); return 1; } return 0; }
    twe_main_tid = GetCurrentThreadId();
    ar = VirtualAlloc(NULL, sizeof *ar, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    memcpy(saved_a, (void *)TWE_S_UP_A_NEXT, 5); memcpy(saved_b, (void *)TWE_S_UP_B_NEXT, 5);

    captures_on();
    int bad0 = run_all(0);
    CHECK(!bad0, "original sites ran to the resume point with a balanced stack (%d cases)", ncase);
    captures_off();

    twe_exe_kind = TWE_EXE_GAME;
    CHECK(twe_updprefetch_install() == 1, "install on the " TWE_GAME_SHORT " image");
    CHECK(twe_updprefetch_install() == 0, "second install refused");
    CHECK(*(uint8_t *)TWE_S_UP_A_AT == 0xE9 && *(uint8_t *)TWE_S_UP_B_AT == 0xE9 && *(uint8_t *)(TWE_S_UP_B_AT + 5) == 0x90, "both sites patched");

    captures_on();
    int bad = run_all(1);
    CHECK(!bad, "%d cases (vectors of 0-80 slots, real/NULL/garbage pointers, every index): registers, stack and memory identical", ncase);
    captures_off();

    /* Timing is information, not a pass condition: the expected gain (~13 %) is within machine noise. */
    double t0 = 1e9, t1 = 1e9;
    for (int k = 0; k < 3; k++) { double a = time_pattern(0), b = time_pattern(1); if (a < t0) t0 = a; if (b < t1) t1 = b; }
    printf("INFO scheduler access pattern, cold cache, best of 3, ns per module: without prefetch %.1f, with %.1f\n", t0, t1);
    printf(failures ? "FAILED (%d)\n" : "ALL PASSED\n", failures);
    return failures != 0;
}

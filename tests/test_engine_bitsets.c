/* FastBitFlags (src/bitsets.c), differential test on the real engine code.
   Runs each original flag-set function of the game (TW 1.9 or KW 1.2) in place (engine-image host), records the full eax and
   every byte it writes, then installs the replacements and repeats on the same inputs. Inputs: random
   sparse/dense masks, every single-bit position of the 672-bit and 160-bit (KW: 192-bit) sets, identical and
   overlapping operands (every byte offset for the in-place AND). Also checks that the replacements keep
   every register except eax (ebx, esi, edi, ebp, ecx, edx, xmm0-xmm2), and times the hot table test. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine_image.h"
#include "twe.h"

void twe_log(const char *fmt, ...) { (void)fmt; }
DWORD twe_main_tid;
int twe_bitsets_nsites(void);
void twe_bitsets_site_sha(int i, char out[65]);

static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

enum { ANY21, NONZERO21, AND21, CONTAINS21, MATCH21, MATCH5, NF };
static const uintptr_t fn_at[NF] = { TWE_S_BF_ANY21, TWE_S_BF_NONZERO21, TWE_S_BF_AND21, TWE_S_BF_CONTAINS21, TWE_S_BF_MATCH21, TWE_S_BF_MATCHS };
static const char *const fn_name[NF] = { "any21", "nonzero21", "and21", "contains21", "match21", TWE_S_BF_SMALL_N == 5 ? "match5" : "match6" };
enum { SMALL_N = TWE_S_BF_SMALL_N, SMALL_FO = TWE_S_BF_SMALL_FORBID };   /* TW: 5 dwords, forbidden +0x1C; KW: 6, +0x20 */

/* Calls fn with ecx = a and (if has_arg) one stack argument b, with sentinels in every other register;
   returns eax and stores the registers seen after the call. */
__attribute__((used)) uint32_t g_fn, g_regs[6]; __attribute__((used)) uint8_t g_xin[48], g_xout[48];
__attribute__((naked)) static uint32_t regcall(uint32_t fn, void *a, void *b, int has_arg) {
    __asm__ volatile("pushl %ebp\n\tpushl %ebx\n\tpushl %esi\n\tpushl %edi\n\t"
                     "movl 20(%esp), %eax\n\tmovl %eax, _g_fn\n\t"
                     "movl 24(%esp), %ecx\n\tmovl 28(%esp), %edx\n\tmovl 32(%esp), %ebx\n\t"
                     "movdqu _g_xin, %xmm0\n\tmovdqu _g_xin+16, %xmm1\n\tmovdqu _g_xin+32, %xmm2\n\t"
                     "testl %ebx, %ebx\n\tjz 1f\n\tpushl %edx\n"
                     "1:\n\t"
                     "movl $0x11111111, %ebx\n\tmovl $0x22222222, %esi\n\tmovl $0x33333333, %edi\n\tmovl $0x44444444, %ebp\n\tmovl $0x55555555, %edx\n\t"
                     "call *_g_fn\n\t"
                     "movl %ebx, _g_regs\n\tmovl %esi, _g_regs+4\n\tmovl %edi, _g_regs+8\n\tmovl %ebp, _g_regs+12\n\tmovl %edx, _g_regs+16\n\tmovl %ecx, _g_regs+20\n\t"
                     "movdqu %xmm0, _g_xout\n\tmovdqu %xmm1, _g_xout+16\n\tmovdqu %xmm2, _g_xout+32\n\t"
                     "popl %edi\n\tpopl %esi\n\tpopl %ebx\n\tpopl %ebp\n\tret");
}

static unsigned rng;
static uint32_t rnd(void) { rng = rng * 1103515245u + 12345u; uint32_t a = rng >> 16; rng = rng * 1103515245u + 12345u; return a << 16 | (rng >> 16); }
static uint32_t rword(void) {
    switch (rnd() % 6) { case 0: case 1: return 0; case 2: return 0xFFFFFFFFu; case 3: return 1u << (rnd() % 32); default: return rnd(); }
}

/* One case = a buffer holding the operands; the function's eax and the buffer after the call are recorded. */
enum { BUF = 512 };
typedef struct { int f; int aoff, boff; uint8_t in[BUF]; } Case;
typedef struct { uint32_t eax; uint8_t out[BUF]; } Res;
static Case *cases; static int ncases, capc;
static Case *add(int f, int aoff, int boff) {
    if (ncases == capc) { capc = capc ? capc * 2 : 4096; cases = realloc(cases, capc * sizeof *cases); }
    Case *c = &cases[ncases++]; c->f = f; c->aoff = aoff; c->boff = boff;
    for (int i = 0; i < BUF; i += 4) { uint32_t w = rnd(); memcpy(c->in + i, &w, 4); }   /* garbage around the operands */
    return c;
}
static void fill(uint8_t *p, int dwords) { for (int i = 0; i < dwords; i++) { uint32_t w = rword(); memcpy(p + 4 * i, &w, 4); } }

static void build_cases(void) {
    rng = 12345;
    for (int f = 0; f < NF; f++) {
        int n = (f == MATCH5) ? SMALL_N : 21;
        for (int r = 0; r < 4000; r++) {
            Case *c = add(f, 64, 256);
            if (f == MATCH21 || f == MATCH5) {
                /* T at aoff (0xB0 bytes), M at boff. Often make M related to T's required/forbidden sets. */
                uint8_t *t = c->in + c->aoff, *m = c->in + c->boff;
                int fo = f == MATCH21 ? 0x5C : SMALL_FO;
                fill(t + 8, n); fill(t + fo, n); fill(m, n);
                if (r % 3 == 0) for (int i = 0; i < n; i++) { uint32_t R, F, M; memcpy(&R, t + 8 + 4 * i, 4); memcpy(&F, t + fo + 4 * i, 4);
                    M = (R | (rnd() & rnd())) & ~F; if (r % 9 == 0 && rnd() % 10 == 0) M ^= 1u << (rnd() % 32); memcpy(m + 4 * i, &M, 4); }
            } else {
                uint8_t *a = c->in + c->aoff, *b = c->in + c->boff;
                fill(a, n); fill(b, n);
                if (r % 3 == 0 && f == CONTAINS21) for (int i = 0; i < n; i++) { uint32_t A, B; memcpy(&A, a + 4 * i, 4); B = A & rnd(); if (r % 9 == 0 && rnd() % 8 == 0) B |= 1u << (rnd() % 32); memcpy(b + 4 * i, &B, 4); }
                if (r % 3 == 0 && f == ANY21) for (int i = 0; i < n; i++) { uint32_t A, B; memcpy(&A, a + 4 * i, 4); B = ~A; if (r % 9 == 0 && rnd() % 8 == 0) B |= 1u << (rnd() % 32); memcpy(b + 4 * i, &B, 4); }
                if (r % 5 == 0 && f == NONZERO21) memset(a, 0, 84);
                if (r % 7 == 0 && f == NONZERO21) { memset(a, 0, 84); a[rnd() % 84] = (uint8_t)(1u << (rnd() % 8)); }
            }
        }
        /* Every single-bit position. */
        for (int bit = 0; bit < 32 * n; bit++) {
            Case *c = add(f, 64, 256);
            uint8_t *a = c->in + c->aoff, *b = c->in + c->boff;
            if (f == MATCH21 || f == MATCH5) {
                int fo = f == MATCH21 ? 0x5C : SMALL_FO;
                memset(a + 8, 0, 4 * n); memset(a + fo, 0, 4 * n); memset(b, 0, 4 * n);
                if (bit & 1) a[fo + bit / 8] |= (uint8_t)(1u << (bit % 8)); else a[8 + bit / 8] |= (uint8_t)(1u << (bit % 8));
                if (bit % 3) b[bit / 8] |= (uint8_t)(1u << (bit % 8));
            } else {
                memset(a, 0, 4 * n); memset(b, 0, 4 * n);
                if (f == CONTAINS21) { memset(a, 0xFF, 84); memset(b, 0xFF, 84); a[bit / 8] &= (uint8_t)~(1u << (bit % 8)); }
                else { a[bit / 8] |= (uint8_t)(1u << (bit % 8)); b[bit / 8] |= (uint8_t)(1u << ((bit + (bit % 3 == 0)) % 8)); }
            }
        }
    }
    /* Identical and overlapping operands, every byte offset (and21 also every distance up to 90 bytes). */
    for (int f = 0; f < NF; f++) {
        if (f == NONZERO21) continue;
        for (int d = -90; d <= 90; d++) {
            Case *c = add(f, 200, 200 + d);
            fill(c->in + 100, 80);
        }
    }
}

static Res *run_all(void) {
    Res *res = malloc(ncases * sizeof *res);
    static uint8_t buf[BUF] __attribute__((aligned(16)));
    for (int i = 0; i < ncases; i++) {
        Case *c = &cases[i];
        memcpy(buf, c->in, BUF);
        res[i].eax = regcall(fn_at[c->f], buf + c->aoff, buf + c->boff, c->f != NONZERO21);
        memcpy(res[i].out, buf, BUF);
    }
    return res;
}

/* The condition-table scan as in 0x60E5E3: 200 entries of 0xB0 bytes, two masks. */
static double time_scan(void) {
    enum { NE = 200 };
    static uint8_t tab[NE * 0xB0], m1[84], m2[84];
    rng = 999;
    for (int e = 0; e < NE; e++) { fill(tab + e * 0xB0 + 8, 21); fill(tab + e * 0xB0 + 0x5C, 21); }
    fill(m1, 21); fill(m2, 21);
    typedef uint32_t (__attribute__((thiscall)) *M21)(void *t, void *m);
    M21 fn = (M21)(uintptr_t)TWE_S_BF_MATCH21;
    LARGE_INTEGER f, t0, t1; QueryPerformanceFrequency(&f);
    volatile uint32_t sink = 0;
    QueryPerformanceCounter(&t0);
    for (int r = 0; r < 2000; r++)
        for (int e = 0; e < NE; e++) { sink += fn(tab + e * 0xB0, m1) & 0xFF; sink += fn(tab + e * 0xB0, m2) & 0xFF; }
    QueryPerformanceCounter(&t1);
    return (double)(t1.QuadPart - t0.QuadPart) * 1e9 / (double)f.QuadPart / (2000.0 * NE * 2);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    int rc = ei_child(); if (rc >= 0) return rc;
    const char *path = ei_default_path();
    uint8_t *img = ei_load(path);
    if (!img) { FILE *f = fopen(path, "rb"); if (f) { fclose(f); return 1; } return 0; }
    twe_main_tid = GetCurrentThreadId();
    for (int i = 0; i < 48; i++) g_xin[i] = (uint8_t)(0xA0 + i);

    build_cases();
    Res *ref = run_all();
    double t_orig = time_scan();

    twe_exe_kind = TWE_EXE_GAME;
    CHECK(twe_bitsets_install() == 1, "install on the " TWE_GAME_SHORT " image (%d functions)", twe_bitsets_nsites());
    CHECK(twe_bitsets_install() == 0, "second install refused");

    Res *got = run_all();
    int bad[NF] = { 0 }, cnt[NF] = { 0 }, regbad[NF] = { 0 };
    static uint8_t buf[BUF];
    for (int i = 0; i < ncases; i++) {
        Case *c = &cases[i]; cnt[c->f]++;
        if (ref[i].eax != got[i].eax || memcmp(ref[i].out, got[i].out, BUF)) {
            if (bad[c->f]++ < 3) printf("  mismatch %s case %d (a+%d b+%d): eax %08x vs %08x\n", fn_name[c->f], i, c->aoff, c->boff, ref[i].eax, got[i].eax);
        }
        /* Register preservation of the replacement. */
        memcpy(buf, c->in, BUF);
        regcall(fn_at[c->f], buf + c->aoff, buf + c->boff, c->f != NONZERO21);
        if (g_regs[0] != 0x11111111 || g_regs[1] != 0x22222222 || g_regs[2] != 0x33333333 || g_regs[3] != 0x44444444 ||
            g_regs[4] != 0x55555555 || g_regs[5] != (uint32_t)(uintptr_t)(buf + c->aoff) || memcmp(g_xin, g_xout, 48)) regbad[c->f]++;
    }
    for (int f = 0; f < NF; f++) {
        CHECK(!bad[f], "%-10s %5d cases: eax and memory identical to the engine's function", fn_name[f], cnt[f]);
        CHECK(!regbad[f], "%-10s keeps ebx esi edi ebp ecx edx xmm0-2", fn_name[f]);
    }
    double t_new = time_scan();
    printf("INFO condition-table test match21 (warm cache), ns per call: original %.1f, replacement %.1f\n", t_orig, t_new);
    CHECK(t_new < t_orig, "replacement is faster");
    printf(failures ? "FAILED (%d)\n" : "ALL PASSED\n", failures);
    return failures != 0;
}

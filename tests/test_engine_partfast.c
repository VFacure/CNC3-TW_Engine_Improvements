/* PartitionQueryFast (src/partfast.c), tests on the engine image.
   1. The heap routines of the closest-object search's priority queue (push_heap 0x98E6BF, pop_heap 0x98E6F3, and
      through them _Push_heap 0x98E5C2 and _Adjust_heap 0x98E60B): long random sequences of pushes and pops on
      queues of 24-byte entries with few distinct keys (many ties) run on the engine's routines, then on the
      replacements; the whole queue (all 24 bytes of every entry) must be identical after every operation.
   2. The two loop stubs (closest search 0x98EF93, all-objects scan 0x98F3E3) run once per node of synthetic lists
      (cut short, restarted, lists of 0..300 nodes); every general register, the flags-independent results of the
      displaced instructions (the float pushed by the closest search, ecx/eax loaded by the scan) and esp must be
      exactly what the original instructions give. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine_image.h"
#include "twe.h"

#ifndef TWE_S_PF_PUSHUP
#include <stdio.h>
void twe_log(const char *fmt, ...) { (void)fmt; }
DWORD twe_main_tid;
int main(void) { printf("SKIP PartitionQueryFast: no sites for " TWE_GAME_SHORT "\n"); return 0; }
#else

void twe_log(const char *fmt, ...) { (void)fmt; }
DWORD twe_main_tid;
int twe_partfast_install(void);
void twe_partfast_stats(unsigned long long *closest_steps, unsigned long long *scan_steps);

static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

typedef struct { int32_t key; uint32_t v[5]; } Item;
typedef void (__cdecl *PushHeap)(Item *first, Item *last, int pred);
typedef void (__cdecl *PopHeap)(Item *first, Item *last, Item *dest, Item val, int pred);
#define PUSH_HEAP ((PushHeap)TWE_S_PF_PUSHHEAP)
#define POP_HEAP  ((PopHeap)TWE_S_PF_POPHEAP)

static unsigned rng;
static unsigned rnd(void) { rng = rng * 1103515245u + 12345u; return rng >> 8; }

/* One sequence: returns a running hash of the whole queue after every operation, and the popped entries. */
enum { CAP = 4096 };
static uint64_t run_heap(unsigned seed, unsigned ops, int keyspan, uint32_t *popped_hash) {
    static Item q[CAP + 1];
    unsigned n = 0; uint64_t h = 1469598103934665603ull; uint32_t ph = 0;
    rng = seed;
    for (unsigned i = 0; i < ops; i++) {
        int push = n == 0 || (n < CAP && rnd() % 100 < 55);
        if (push) {
            Item it = { (int32_t)(rnd() % keyspan) - keyspan / 2, { rnd(), rnd(), i, rnd(), seed } };
            q[n++] = it;
            PUSH_HEAP(q, q + n, 0);
        } else {
            Item top;
            Item last = q[n - 1];
            POP_HEAP(q, q + n - 1, &q[n - 1], last, 0);   /* as the search does: the top goes to the end */
            top = q[n - 1]; n--;
            ph = ph * 31u + (uint32_t)top.key * 7u + top.v[2];
        }
        const uint8_t *b = (const uint8_t *)q;
        for (unsigned k = 0; k < n * sizeof(Item); k++) h = (h ^ b[k]) * 1099511628211ull;
        h = (h ^ n) * 1099511628211ull;
    }
    *popped_hash = ph;
    return h;
}

/* Stub harness: registers before the stub, the stub runs, and the resume address points at `capture`, which
   records every register and the top of the stack, then restores the harness's own state. */
typedef struct { uint32_t eax, ecx, edx, ebx, esp, ebp, esi, edi, top; } Regs;
__attribute__((used)) static Regs in_r, out_r;
__attribute__((used)) static uint32_t h_save_esp, h_target;
__attribute__((naked)) static void capture(void) {
    __asm__ volatile(
        "movl %eax, _out_r\n\tmovl %ecx, _out_r+4\n\tmovl %edx, _out_r+8\n\tmovl %ebx, _out_r+12\n\t"
        "movl %esp, _out_r+16\n\tmovl %ebp, _out_r+20\n\tmovl %esi, _out_r+24\n\tmovl %edi, _out_r+28\n\t"
        "movl (%esp), %eax\n\tmovl %eax, _out_r+32\n\t"
        "movl _h_save_esp, %esp\n\tpopal\n\tret");
}
__attribute__((naked)) static void run_stub(void) {     /* loads in_r (except esp), jumps to h_target */
    __asm__ volatile(
        "pushal\n\tmovl %esp, _h_save_esp\n\t"
        "movl _in_r, %eax\n\tmovl _in_r+4, %ecx\n\tmovl _in_r+8, %edx\n\tmovl _in_r+12, %ebx\n\t"
        "movl _in_r+20, %ebp\n\tmovl _in_r+24, %esi\n\tmovl _in_r+28, %edi\n\t"
        "subl $64, %esp\n\tmovl %esp, _in_r+16\n\t"
        "jmp *_h_target");
}
extern uintptr_t twe_pf_cl_resume, twe_pf_as_resume;
static uintptr_t jmp_target(uintptr_t at) { return at + 5 + *(int32_t *)(at + 1); }

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    int rc = ei_child(); if (rc >= 0) return rc;
    const char *path = ei_default_path();
    uint8_t *img = ei_load(path);
    if (!img) { FILE *fp = fopen(path, "rb"); if (fp) { fclose(fp); return 1; } return 0; }
    twe_main_tid = GetCurrentThreadId();

    static const struct { unsigned seed, ops; int keyspan; } hs[] = { { 1, 20000, 3 }, { 2, 20000, 50 }, { 3, 60000, 100000 }, { 4, 5000, 1 }, { 5, 40000, 9 } };
    enum { NH = sizeof hs / sizeof *hs };
    uint64_t ref[NH]; uint32_t refp[NH];
    LARGE_INTEGER f, t0, t1; QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    for (int i = 0; i < NH; i++) ref[i] = run_heap(hs[i].seed, hs[i].ops, hs[i].keyspan, &refp[i]);
    QueryPerformanceCounter(&t1); double ms_orig = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart;

    twe_exe_kind = TWE_EXE_GAME;
    CHECK(twe_partfast_install() == 1, "install on the " TWE_GAME_SHORT " image");
    CHECK(twe_partfast_install() == 0, "second install refused (code already patched)");

    QueryPerformanceCounter(&t0);
    for (int i = 0; i < NH; i++) {
        uint32_t p; uint64_t h = run_heap(hs[i].seed, hs[i].ops, hs[i].keyspan, &p);
        CHECK(h == ref[i] && p == refp[i], "heap sequence %d (%u operations, %d distinct keys): queue identical after every operation, same pops", i, hs[i].ops, hs[i].keyspan);
    }
    QueryPerformanceCounter(&t1); double ms_new = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart;
    printf("     heap sequences (including the hashing): original %.1f ms, replacements %.1f ms\n", ms_orig, ms_new);

    /* Lists: node {+4 entry, +0x0C next (scan), +0x14 next (search)}; entry {+0 vtbl, +4 position}. */
    enum { NN = 300 };
    uint8_t *mem = VirtualAlloc(NULL, NN * 256 * 3, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    uint8_t *nodes = mem, *ents = mem + NN * 256, *pos = mem + NN * 512;
    for (unsigned i = 0; i < NN; i++) {
        uint8_t *nd = nodes + i * 256, *en = ents + i * 256;
        *(uintptr_t *)(nd + 4) = (uintptr_t)en;
        *(uintptr_t *)(nd + 0x0C) = i + 1 < NN ? (uintptr_t)(nodes + (i + 1) * 256) : 0;
        *(uintptr_t *)(nd + 0x14) = i + 1 < NN ? (uintptr_t)(nodes + (i + 1) * 256) : 0;
        *(uint32_t *)en = 0xA5A50000u + i;
        *(uintptr_t *)(en + 4) = (uintptr_t)(pos + i * 256);
    }
    static float frame[16]; frame[3] = 3.25f;            /* [ebp+0xC] */
    uintptr_t cl = jmp_target(TWE_S_PF_CL_AT), as = jmp_target(TWE_S_PF_AS_AT);
    CHECK(twe_pf_cl_resume == TWE_S_PF_CL_NEXT && twe_pf_as_resume == TWE_S_PF_AS_NEXT, "stubs resume after the displaced instructions");
    twe_pf_cl_resume = (uintptr_t)capture; twe_pf_as_resume = (uintptr_t)capture;
    unsigned bad_cl = 0, bad_as = 0, calls = 0;
    rng = 9;
    for (int round = 0; round < 200; round++) {
        unsigned start = rnd() % NN, len = rnd() % 40;
        for (unsigned k = 0; k < len && start + k < NN; k++, calls++) {
            uintptr_t node = (uintptr_t)(nodes + (start + k) * 256);
            in_r = (Regs){ rnd(), rnd(), rnd(), rnd(), 0, (uint32_t)(uintptr_t)frame, (uint32_t)node, rnd(), 0 };
            Regs want = in_r;
            h_target = cl; run_stub();
            float tf; memcpy(&tf, &out_r.top, 4);
            if (out_r.eax != want.eax || out_r.ecx != want.ecx || out_r.edx != want.edx || out_r.ebx != want.ebx || out_r.ebp != want.ebp ||
                out_r.esi != want.esi || out_r.edi != want.edi || out_r.esp != in_r.esp - 4 || tf != 3.25f) bad_cl++;
            in_r = (Regs){ rnd(), rnd(), rnd(), rnd(), 0, rnd(), (uint32_t)node, rnd(), 0 };
            want = in_r;
            h_target = as; run_stub();
            uintptr_t en = *(uintptr_t *)(node + 4);
            if (out_r.ecx != en || out_r.eax != *(uint32_t *)en || out_r.edx != want.edx || out_r.ebx != want.ebx || out_r.ebp != want.ebp ||
                out_r.esi != want.esi || out_r.edi != want.edi || out_r.esp != in_r.esp) bad_as++;
        }
    }
    CHECK(bad_cl == 0, "closest-search stub: %u calls, registers, esp and the pushed float exactly as the original instructions", calls);
    CHECK(bad_as == 0, "all-objects scan stub: %u calls, ecx = node->entry, eax = entry->vtbl, other registers kept", calls);
    unsigned long long sc, ss; twe_partfast_stats(&sc, &ss);
    CHECK(sc == calls && ss == calls, "the prefetch helpers ran on every call (%llu, %llu)", sc, ss);
    printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures != 0;
}
#endif

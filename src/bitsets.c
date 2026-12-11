/* FastBitFlags: SSE2 versions of the engine's flag-set primitives.
   The engine stores KindOf / condition flags as 672-bit sets (21 dwords) and a few as 160-bit sets
   (5 dwords). Its set tests are out-of-line loops, and the two "matches(required, forbidden)" tests
   copy the mask to the stack with `rep movsd` and compare with `repe cmpsd` (microcoded, slow). In the
   8-AI captures these seven functions are about 6 % of the main thread, most of it in the condition
   table scan 0x60E5E3 (an array of 0xB0-byte entries tested against two masks per call).

   Every replacement is a pure function of the same inputs and returns the exact same eax the original
   leaves (including the upper bits, which the originals fill with pointer arithmetic left-overs), so a
   caller cannot tell the difference even if it looked at the full register. Each replacement preserves
   every register except eax and flags (the originals also clobber ecx and edx), and saves and restores
   the XMM registers it uses (the engine uses SSE). Integer SSE2 instructions do not read or write MXCSR
   or the x87 state. The 21-dword in-place AND falls back to the original's sequential order when its
   operands partially overlap.

   Sites (TW 1.9), all __thiscall, gated on the exact bytes of each original function:
     0x5452EA any21(A, B)        A & B != 0         eax = ((B-A) & ~0xFF) | r
     0x4B079F nonzero21(A)       A != 0             eax = r
     0x4B07B3 and21(A, B)        A &= B             eax = B-A
     0x4B0776 contains21(A, B)   B & ~A == 0        eax = r ? ((B+84) & ~0xFF) | 1 : (B+4i) & ~0xFF, i = first failing dword
     0x5DF9E1 match21(T, M)      T+0x5C forbidden, T+8 required (21 dwords):
                                 any21(T+0x5C, M) ? (M-(T+0x5C)) & ~0xFF : contains21(M, T+8)
     0x5DFA28 match5(T, M)       same with 5 dwords, forbidden at T+0x1C, required at T+8 */
#include "twe.h"
#include <string.h>

/* Frame used by every stub: [esp] = saved xmm0..xmm2 (48 bytes), then edx, ecx, return address, args. */
#define ENTER  "pushl %ecx\n\tpushl %edx\n\tsubl $48, %esp\n\t" \
               "movdqu %xmm0, (%esp)\n\tmovdqu %xmm1, 16(%esp)\n\tmovdqu %xmm2, 32(%esp)\n\t"
#define LEAVE  "movdqu (%esp), %xmm0\n\tmovdqu 16(%esp), %xmm1\n\tmovdqu 32(%esp), %xmm2\n\t" \
               "addl $48, %esp\n\tpopl %edx\n\tpopl %ecx\n\t"
#define ARG1   "60(%esp)"   /* first stack argument after ENTER */

/* xmm0 |= (ecx[k] op edx[k]) for one 16-byte block. AND: pand; ANDN: (~ecx) & edx. */
#define AND_BLK(k)  "movdqu " #k "(%ecx), %xmm1\n\tmovdqu " #k "(%edx), %xmm2\n\tpand %xmm2, %xmm1\n\tpor %xmm1, %xmm0\n\t"
#define ANDN_BLK(k) "movdqu " #k "(%ecx), %xmm1\n\tmovdqu " #k "(%edx), %xmm2\n\tpandn %xmm2, %xmm1\n\tpor %xmm1, %xmm0\n\t"
/* ZF=1 when xmm0 is all zero (clobbers xmm1, eax). */
#define XMM0_ZERO   "pxor %xmm1, %xmm1\n\tpcmpeqb %xmm0, %xmm1\n\tpmovmskb %xmm1, %eax\n\tcmpl $0xFFFF, %eax\n\t"

/* any of (ecx & edx) over 21 dwords -> ZF=0 when some bit is common. Clobbers eax, xmm0-2. */
#define ANY21 "pxor %xmm0, %xmm0\n\t" AND_BLK(0) AND_BLK(16) AND_BLK(32) AND_BLK(48) AND_BLK(64) \
              "movl 80(%ecx), %eax\n\tandl 80(%edx), %eax\n\tmovd %eax, %xmm1\n\tpor %xmm1, %xmm0\n\t" XMM0_ZERO
/* any of (~ecx & edx) over 21 dwords -> ZF=1 when edx is contained in ecx. */
#define MISS21 "pxor %xmm0, %xmm0\n\t" ANDN_BLK(0) ANDN_BLK(16) ANDN_BLK(32) ANDN_BLK(48) ANDN_BLK(64) \
               "movl 80(%ecx), %eax\n\tnotl %eax\n\tandl 80(%edx), %eax\n\tmovd %eax, %xmm1\n\tpor %xmm1, %xmm0\n\t" XMM0_ZERO

/* 0x5452EA: ecx = A, arg = B. */
__attribute__((naked)) static void fast_any21(void) {
    __asm__ volatile(ENTER "movl " ARG1 ", %edx\n\t" ANY21
                     "setne %al\n\tmovzbl %al, %eax\n\t"
                     "movl %edx, %ecx\n\tsubl 52(%esp), %ecx\n\t"          /* B - A (A = saved ecx) */
                     "andl $0xFFFFFF00, %ecx\n\torl %ecx, %eax\n\t"
                     LEAVE "ret $4");
}

/* 0x4B079F: ecx = A. */
__attribute__((naked)) static void fast_nonzero21(void) {
    __asm__ volatile(ENTER
                     "movdqu (%ecx), %xmm0\n\tmovdqu 16(%ecx), %xmm1\n\tpor %xmm1, %xmm0\n\t"
                     "movdqu 32(%ecx), %xmm1\n\tpor %xmm1, %xmm0\n\tmovdqu 48(%ecx), %xmm1\n\tpor %xmm1, %xmm0\n\t"
                     "movdqu 64(%ecx), %xmm1\n\tpor %xmm1, %xmm0\n\tmovd 80(%ecx), %xmm1\n\tpor %xmm1, %xmm0\n\t"
                     XMM0_ZERO "setne %al\n\tmovzbl %al, %eax\n\t"
                     LEAVE "ret");
}

/* 0x4B07B3: ecx = A, arg = B; A &= B. Partially overlapping operands keep the original's
   dword-by-dword order (a later dword may read a value written by an earlier one). */
__attribute__((naked)) static void fast_and21(void) {
    __asm__ volatile(ENTER "movl " ARG1 ", %edx\n\t"
                     "movl %edx, %eax\n\tsubl %ecx, %eax\n\t"              /* eax = B - A (the original's result) */
                     "jz 2f\n\t"
                     "cmpl $-84, %eax\n\tjle 1f\n\tcmpl $84, %eax\n\tjl 3f\n"
                     "1:\n\t"
                     "movdqu (%ecx), %xmm0\n\tmovdqu (%edx), %xmm1\n\tpand %xmm1, %xmm0\n\t"
                     "movdqu 16(%ecx), %xmm1\n\tmovdqu 16(%edx), %xmm2\n\tpand %xmm2, %xmm1\n\t"
                     "movdqu %xmm0, (%ecx)\n\tmovdqu %xmm1, 16(%ecx)\n\t"
                     "movdqu 32(%ecx), %xmm0\n\tmovdqu 32(%edx), %xmm1\n\tpand %xmm1, %xmm0\n\t"
                     "movdqu 48(%ecx), %xmm1\n\tmovdqu 48(%edx), %xmm2\n\tpand %xmm2, %xmm1\n\t"
                     "movdqu %xmm0, 32(%ecx)\n\tmovdqu %xmm1, 48(%ecx)\n\t"
                     "movdqu 64(%ecx), %xmm0\n\tmovdqu 64(%edx), %xmm1\n\tpand %xmm1, %xmm0\n\tmovdqu %xmm0, 64(%ecx)\n\t"
                     "movl 80(%edx), %edx\n\tandl %edx, 80(%ecx)\n\t"
                     "jmp 2f\n"
                     "3:\n\t"                                                 /* overlap: sequential, as the original */
                     "pushl %esi\n\tpushl $21\n"
                     "4:\n\t"
                     "movl (%eax,%ecx), %esi\n\tandl %esi, (%ecx)\n\taddl $4, %ecx\n\tdecl (%esp)\n\tjnz 4b\n\t"
                     "addl $4, %esp\n\tpopl %esi\n"
                     "2:\n\t"
                     LEAVE "ret $4");
}

/* 0x4B0776: ecx = A, arg = B; true when every bit of B is set in A. */
__attribute__((naked)) static void fast_contains21(void) {
    __asm__ volatile(ENTER "movl " ARG1 ", %edx\n\t" MISS21
                     "jne 1f\n\t"
                     "leal 84(%edx), %eax\n\tandl $0xFFFFFF00, %eax\n\torl $1, %eax\n\t"
                     "jmp 2f\n"
                     "1:\n\t"                                                 /* find the first failing dword */
                     "pushl %esi\n\tmovl %edx, %eax\n"
                     "3:\n\t"
                     "movl (%ecx), %esi\n\tnotl %esi\n\tandl (%eax), %esi\n\tjnz 4f\n\t"
                     "addl $4, %ecx\n\taddl $4, %eax\n\tjmp 3b\n"
                     "4:\n\t"
                     "popl %esi\n\tandl $0xFFFFFF00, %eax\n"
                     "2:\n\t"
                     LEAVE "ret $4");
}

/* 0x5DF9E1: ecx = T, arg = M. */
__attribute__((naked)) static void fast_match21(void) {
    __asm__ volatile(ENTER
                     "addl $0x5C, %ecx\n\tmovl " ARG1 ", %edx\n\t" ANY21     /* forbidden & M */
                     "je 1f\n\t"
                     "movl %edx, %eax\n\tsubl %ecx, %eax\n\tandl $0xFFFFFF00, %eax\n\t"
                     "jmp 2f\n"
                     "1:\n\t"
                     "movl %edx, %ecx\n\tmovl 52(%esp), %edx\n\taddl $8, %edx\n\t" MISS21   /* required & ~M */
                     "sete %al\n\tmovzbl %al, %eax\n"
                     "2:\n\t"
                     LEAVE "ret $4");
}

/* TW 0x5DFA28 match5 / KW 0x60ACB2 match6: ecx = T, arg = M; 5 (TW) or 6 (KW) dwords, i.e. one block
   plus one or two dwords; forbidden at T+8+4n, required at T+8. TAIL_AND: xmm0 |= tail of (ecx & edx);
   TAIL_ANDN (ecx = R, edx = M): xmm0 |= tail of (R & ~M). */
#if TWE_S_BF_SMALL_N == 5
#  define MATCHS_NAME  "match5"
#  define SMALL_FORBID "0x1C"
#  define TAIL_AND  "movl 16(%ecx), %eax\n\tandl 16(%edx), %eax\n\tmovd %eax, %xmm1\n\tpor %xmm1, %xmm0\n\t"
#  define TAIL_ANDN "movl 16(%edx), %eax\n\tnotl %eax\n\tandl 16(%ecx), %eax\n\tmovd %eax, %xmm1\n\tpor %xmm1, %xmm0\n\t"
#elif TWE_S_BF_SMALL_N == 6
#  define MATCHS_NAME  "match6"
#  define SMALL_FORBID "0x20"
#  define TAIL_AND  "movq 16(%ecx), %xmm1\n\tmovq 16(%edx), %xmm2\n\tpand %xmm2, %xmm1\n\tpor %xmm1, %xmm0\n\t"
#  define TAIL_ANDN "movq 16(%edx), %xmm1\n\tmovq 16(%ecx), %xmm2\n\tpandn %xmm2, %xmm1\n\tpor %xmm1, %xmm0\n\t"
#else
#  error "unsupported small flag-set size"
#endif
_Static_assert(TWE_S_BF_SMALL_FORBID == 8 + 4 * TWE_S_BF_SMALL_N, "forbidden mask follows the required one");
__attribute__((naked)) static void fast_match5(void) {
    __asm__ volatile(ENTER
                     "addl $" SMALL_FORBID ", %ecx\n\tmovl " ARG1 ", %edx\n\t"
                     "movdqu (%ecx), %xmm0\n\tmovdqu (%edx), %xmm1\n\tpand %xmm1, %xmm0\n\t"
                     TAIL_AND XMM0_ZERO
                     "je 1f\n\t"
                     "movl %edx, %eax\n\tsubl %ecx, %eax\n\tandl $0xFFFFFF00, %eax\n\t"
                     "jmp 2f\n"
                     "1:\n\t"
                     "movl 52(%esp), %ecx\n\taddl $8, %ecx\n\t"               /* required R; ecx <- R, edx = M */
                     "movdqu (%edx), %xmm0\n\tmovdqu (%ecx), %xmm1\n\tpandn %xmm1, %xmm0\n\t"   /* R & ~M */
                     TAIL_ANDN
                     XMM0_ZERO "sete %al\n\tmovzbl %al, %eax\n"
                     "2:\n\t"
                     LEAVE "ret $4");
}

typedef struct { uintptr_t at; unsigned len; const char *sha; void (*fn)(void); const char *name; } Site;
static const Site sites[] = {
    { TWE_S_BF_ANY21, TWE_S_BF_ANY21_LEN, TWE_S_BF_ANY21_SHA, fast_any21, "any21" },
    { TWE_S_BF_NONZERO21, TWE_S_BF_NONZERO21_LEN, TWE_S_BF_NONZERO21_SHA, fast_nonzero21, "nonzero21" },
    { TWE_S_BF_AND21, TWE_S_BF_AND21_LEN, TWE_S_BF_AND21_SHA, fast_and21, "and21" },
    { TWE_S_BF_CONTAINS21, TWE_S_BF_CONTAINS21_LEN, TWE_S_BF_CONTAINS21_SHA, fast_contains21, "contains21" },
    { TWE_S_BF_MATCH21, TWE_S_BF_MATCH21_LEN, TWE_S_BF_MATCH21_SHA, fast_match21, "match21" },
    { TWE_S_BF_MATCHS, TWE_S_BF_MATCHS_LEN, TWE_S_BF_MATCHS_SHA, fast_match5, MATCHS_NAME },
};
enum { NSITES = sizeof sites / sizeof *sites };

static void patch(uintptr_t at, const uint8_t *bytes, unsigned n) {
    DWORD old; VirtualProtect((void *)at, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void *)at, bytes, n);
    VirtualProtect((void *)at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)at, n);
}

/* Debug/test aid: hash of every site's original bytes (the table above holds the expected values). */
void twe_bitsets_site_sha(int i, char out[65]) {
    uint8_t h[32]; twe_sha256((const void *)sites[i].at, sites[i].len, h); twe_hex(h, 32, out);
}
int twe_bitsets_nsites(void) { return NSITES; }

int twe_bitsets_install(void) {
    if (twe_exe_kind != TWE_EXE_GAME) { twe_log("FastBitFlags: unknown exe, not installed"); return 0; }
    for (int i = 0; i < NSITES; i++) {
        char hex[65]; twe_bitsets_site_sha(i, hex);
        if (strcmp(hex, sites[i].sha)) { twe_log("FastBitFlags: %s at %08x differs from " TWE_GAME_SHORT " (already patched?), not installed", sites[i].name, (unsigned)sites[i].at); return 0; }
    }
    for (int i = 0; i < NSITES; i++) {
        uint8_t j[5] = { 0xE9, 0, 0, 0, 0 };
        int32_t rel = (int32_t)((uintptr_t)sites[i].fn - (sites[i].at + 5)); memcpy(j + 1, &rel, 4);
        patch(sites[i].at, j, 5);
    }
    twe_log("FastBitFlags: installed (%d functions)", NSITES);
    return 1;
}

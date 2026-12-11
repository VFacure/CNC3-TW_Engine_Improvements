/* File-I/O counters for the profiler ([Profiler] FileIO=1). The game's import slots of its file APIs
   (kernel32 CreateFileA/W, ReadFile, SetFilePointer; msvcr80 fopen, fread, fseek) point at forwarders that
   call the original with the same arguments, return its result and keep its last-error value; they only
   add calls, bytes and time (QueryPerformanceCounter) to counters, split by main thread / other threads.
   A read-size histogram tells whether loads issue many small reads (where a read-ahead cache would help).
   The profiler report diffs the counters over the capture ([file_io], [file_read_sizes]). */
#include "twe.h"
#include <stdio.h>
#include <string.h>

enum { A_CREATEA, A_CREATEW, A_READFILE, A_SETPTR, A_FOPEN, A_FREAD, A_FSEEK, NAPI };
static const char *const api_name[NAPI] = { "CreateFileA", "CreateFileW", "ReadFile", "SetFilePointer", "fopen", "fread", "fseek" };
static const unsigned hist_lim[TWE_FIO_NHIST - 1] = { 64, 512, 4096, 65536, 1048576 };
/* [api][thread 0 main, 1 other][0 calls, 1 bytes, 2 ticks], then [thread][histogram bucket] */
static volatile LONGLONG ctr[NAPI][2][3];
static volatile LONGLONG hist[2][TWE_FIO_NHIST];
static int installed;

typedef HANDLE (WINAPI *CreateFileA_t)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef HANDLE (WINAPI *CreateFileW_t)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef BOOL (WINAPI *ReadFile_t)(HANDLE, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
typedef DWORD (WINAPI *SetFilePointer_t)(HANDLE, LONG, PLONG, DWORD);
typedef void *(__cdecl *fopen_t)(const char *, const char *);
typedef size_t (__cdecl *fread_t)(void *, size_t, size_t, void *);
typedef int (__cdecl *fseek_t)(void *, long, int);
static CreateFileA_t o_createa; static CreateFileW_t o_createw; static ReadFile_t o_readfile;
static SetFilePointer_t o_setptr; static fopen_t o_fopen; static fread_t o_fread; static fseek_t o_fseek;

static inline LONGLONG qpc(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static void account(int api, LONGLONG t0, unsigned long long bytes, int sized) {
    DWORD e = GetLastError();
    LONGLONG dt = qpc() - t0;
    int th = GetCurrentThreadId() == twe_main_tid ? 0 : 1;
    InterlockedIncrement64(&ctr[api][th][0]);
    if (bytes) InterlockedExchangeAdd64(&ctr[api][th][1], (LONGLONG)bytes);
    InterlockedExchangeAdd64(&ctr[api][th][2], dt);
    if (sized) {
        int b = 0; while (b < TWE_FIO_NHIST - 1 && bytes > hist_lim[b]) b++;
        InterlockedIncrement64(&hist[th][b]);
    }
    SetLastError(e);
}

/* The last file names opened (for crash reports): a ring written without locks (diagnostic only; an entry
   being overwritten by another thread at the moment of a crash can be torn). The tail of long paths is kept. */
enum { RECENT = 16, RECENT_LEN = 160 };
static char recent[RECENT][RECENT_LEN];
static volatile LONG recent_n;
static void remember(const char *a, const WCHAR *w, int ok) {
    DWORD e = GetLastError();
    char *d = recent[(InterlockedIncrement(&recent_n) - 1) % RECENT];
    char tmp[520]; tmp[0] = 0;
    if (a) { lstrcpynA(tmp, a, sizeof tmp); }
    else if (w) { if (!WideCharToMultiByte(CP_ACP, 0, w, -1, tmp, sizeof tmp, NULL, NULL)) tmp[0] = 0; tmp[sizeof tmp - 1] = 0; }
    size_t l = strlen(tmp); const char *src = l > RECENT_LEN - 12 ? tmp + l - (RECENT_LEN - 12) : tmp;
    snprintf(d, RECENT_LEN, "%s%s%s", GetCurrentThreadId() == twe_main_tid ? "" : "[other thread] ", src, ok ? "" : "  (failed)");
    SetLastError(e);
}
/* Newest last; returns the number of lines written into out (each ending in \r\n). */
int twe_fileio_recent(char *out, int cap) {
    LONG n = recent_n; int k = 0, len = 0;
    for (LONG i = n > RECENT ? n - RECENT : 0; i < n && len < cap - 1; i++, k++) {
        int m = snprintf(out + len, cap - len, "  %s\r\n", recent[i % RECENT]);
        if (m < 0) break;
        len += m; if (len > cap - 1) len = cap - 1;
    }
    out[len] = 0; return k;
}

static HANDLE WINAPI h_createa(LPCSTR n, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t) {
    LONGLONG t0 = qpc(); HANDLE r = o_createa(n, a, s, sa, c, f, t); remember(n, NULL, r != INVALID_HANDLE_VALUE); account(A_CREATEA, t0, 0, 0); return r;
}
static HANDLE WINAPI h_createw(LPCWSTR n, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t) {
    LONGLONG t0 = qpc(); HANDLE r = o_createw(n, a, s, sa, c, f, t); remember(NULL, n, r != INVALID_HANDLE_VALUE); account(A_CREATEW, t0, 0, 0); return r;
}
static BOOL WINAPI h_readfile(HANDLE h, LPVOID b, DWORD n, LPDWORD got, LPOVERLAPPED ov) {
    LONGLONG t0 = qpc(); BOOL r = o_readfile(h, b, n, got, ov);
    account(A_READFILE, t0, r && got && !ov ? *got : 0, 1); return r;
}
static DWORD WINAPI h_setptr(HANDLE h, LONG d, PLONG hi, DWORD m) {
    LONGLONG t0 = qpc(); DWORD r = o_setptr(h, d, hi, m); account(A_SETPTR, t0, 0, 0); return r;
}
static void *__cdecl h_fopen(const char *n, const char *m) {
    LONGLONG t0 = qpc(); void *r = o_fopen(n, m); remember(n, NULL, r != NULL); account(A_FOPEN, t0, 0, 0); return r;
}
static size_t __cdecl h_fread(void *b, size_t sz, size_t cnt, void *f) {
    LONGLONG t0 = qpc(); size_t r = o_fread(b, sz, cnt, f); account(A_FREAD, t0, (unsigned long long)r * sz, 1); return r;
}
static int __cdecl h_fseek(void *f, long o, int w) {
    LONGLONG t0 = qpc(); int r = o_fseek(f, o, w); account(A_FSEEK, t0, 0, 0); return r;
}

static int slots_hooked;
int twe_fileio_install_for(HMODULE game) {
    if (installed) { twe_log("FileIO counters: %d import slots hooked (already, with CrashReport)", slots_hooked); return 0; }
    int n = 0;
    /* Originals are taken from the slots themselves, so another hook already in place stays in the chain. */
    n += twe_patch_iat(game, "CreateFileA", (void *)h_createa, (void **)&o_createa);
    n += twe_patch_iat(game, "CreateFileW", (void *)h_createw, (void **)&o_createw);
    n += twe_patch_iat(game, "ReadFile", (void *)h_readfile, (void **)&o_readfile);
    n += twe_patch_iat(game, "SetFilePointer", (void *)h_setptr, (void **)&o_setptr);
    n += twe_patch_iat(game, "fopen", (void *)h_fopen, (void **)&o_fopen);
    n += twe_patch_iat(game, "fread", (void *)h_fread, (void **)&o_fread);
    n += twe_patch_iat(game, "fseek", (void *)h_fseek, (void **)&o_fseek);
    installed = 1; slots_hooked = n;
    twe_log("FileIO counters: %d import slots hooked", n);
    return n;
}
int twe_fileio_install(void) { return twe_fileio_install_for(GetModuleHandleW(NULL)); }

int twe_fileio_snapshot(unsigned long long c[TWE_FIO_NCTR]) {
    if (!installed) return 0;
    int k = 0;
    for (int a = 0; a < NAPI; a++) for (int t = 0; t < 2; t++) for (int i = 0; i < 3; i++) c[k++] = (unsigned long long)ctr[a][t][i];
    for (int t = 0; t < 2; t++) for (int b = 0; b < TWE_FIO_NHIST; b++) c[k++] = (unsigned long long)hist[t][b];
    return NAPI;
}
const char *twe_fileio_name(int api) { return api >= 0 && api < NAPI ? api_name[api] : "?"; }

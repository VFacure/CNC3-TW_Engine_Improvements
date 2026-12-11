/* CrashReport (src/crashreport.c). The test runs itself as a child process that installs the reporter,
   registers its own "game" filter through its import table (as the game does), and then crashes.
   The parent checks: the child still ends with the crash's exception code; the game filter still ran
   (chained) and saw the same exception; the report names the exception, the faulting address and the
   crashing function; the minidump is a valid MDMP file; SetUnhandledExceptionFilter keeps Windows'
   return-value contract; SetUnhandledExceptionFilter(NULL) (what the C runtime does before abort or a
   stack-buffer-overrun report) still produces a report and the original "no filter" outcome; old
   reports are pruned to Keep; with the reporter off, nothing is written. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "twe.h"

WCHAR twe_dir[MAX_PATH]; DWORD twe_main_tid; char twe_improvements[256] = "test";
void twe_log(const char *fmt, ...) {
    char b[1024]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof b, fmt, a); va_end(a); fprintf(stderr, "log: %s\n", b);
}
int twe_ini_int(const WCHAR *s, const WCHAR *k, int d) { (void)s; (void)k; return d; }

static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static WCHAR dir[MAX_PATH];
static void marker(const char *text) {
    WCHAR p[MAX_PATH]; _snwprintf(p, MAX_PATH, L"%lsgame_filter.txt", dir);
    HANDLE h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); DWORD w;
    WriteFile(h, text, (DWORD)strlen(text), &w, NULL); CloseHandle(h);
}
static LONG WINAPI game_filter(EXCEPTION_POINTERS *ep) {
    char b[64]; snprintf(b, sizeof b, "%08lx", ep->ExceptionRecord->ExceptionCode); marker(b);
    return EXCEPTION_EXECUTE_HANDLER;
}
static LONG WINAPI other_filter(EXCEPTION_POINTERS *ep) { (void)ep; return EXCEPTION_EXECUTE_HANDLER; }

static struct { char pad[0x4AC]; void *cb; void *user; } fake_mgr;
static void *fake_mgr_ptr = &fake_mgr;
static uintptr_t oom_args[4]; static int oom_calls;
static char __cdecl fake_oom_cb(void *mgr, unsigned size, unsigned size64, void *user) {
    oom_args[0] = (uintptr_t)mgr; oom_args[1] = size; oom_args[2] = size64; oom_args[3] = (uintptr_t)user; oom_calls++;
    return 0x5A;
}

__attribute__((noinline)) void crash_here_deep(volatile int *p) { *p = 0x1234; }
static void (*volatile deep_ptr)(volatile int *) = crash_here_deep;   /* no constant-propagated clone */
__attribute__((noinline)) void crash_here(void) { deep_ptr((volatile int *)0x10); __asm__ volatile(""); }
static DWORD WINAPI thread_crash(void *p) { (void)p; crash_here(); return 0; }

static int child(const char *mode) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    LPTOP_LEVEL_EXCEPTION_FILTER before = SetUnhandledExceptionFilter(other_filter);
    if (strcmp(mode, "off")) {
        if (twe_crash_install_for(GetModuleHandleW(NULL), dir, strcmp(mode, "nodump") ? 0 : -1, 10)) return 90;
    }
    /* Contract: the first call after install returns what was registered before install. */
    LPTOP_LEVEL_EXCEPTION_FILTER prev = SetUnhandledExceptionFilter(game_filter);
    if (prev != other_filter) return 91;
    if (SetUnhandledExceptionFilter(game_filter) != game_filter) return 92;
    (void)before;
    if (!strcmp(mode, "null")) {
        if (SetUnhandledExceptionFilter(NULL) != game_filter) return 93;
    }
    if (!strcmp(mode, "thread")) {
        HANDLE t = CreateThread(NULL, 0, thread_crash, NULL, 0, NULL);
        WaitForSingleObject(t, INFINITE);
        return 94;
    }
    crash_here();
    return 95;
}

static DWORD run_child(const char *mode) {
    WCHAR exe[MAX_PATH], cmd[1024]; GetModuleFileNameW(NULL, exe, MAX_PATH);
    _snwprintf(cmd, 1024, L"\"%ls\" child %hs", exe, mode);
    STARTUPINFOW si; memset(&si, 0, sizeof si); si.cb = sizeof si; PROCESS_INFORMATION pi;
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) return 0xFFFFFFFF;
    WaitForSingleObject(pi.hProcess, 120000);
    DWORD code = 0; GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    return code;
}

static void clear_dir(void) {
    WCHAR pat[MAX_PATH]; _snwprintf(pat, MAX_PATH, L"%ls*", dir);
    WIN32_FIND_DATAW fd; HANDLE f = FindFirstFileW(pat, &fd);
    if (f == INVALID_HANDLE_VALUE) return;
    do { if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) { WCHAR p[MAX_PATH]; _snwprintf(p, MAX_PATH, L"%ls%ls", dir, fd.cFileName); DeleteFileW(p); } }
    while (FindNextFileW(f, &fd));
    FindClose(f);
}
static int count(const WCHAR *pattern, WCHAR *last) {
    WCHAR pat[MAX_PATH]; _snwprintf(pat, MAX_PATH, L"%ls%ls", dir, pattern);
    WIN32_FIND_DATAW fd; HANDLE f = FindFirstFileW(pat, &fd); int n = 0;
    if (f == INVALID_HANDLE_VALUE) return 0;
    do { n++; if (last && wcscmp(fd.cFileName, last) > 0) wcscpy(last, fd.cFileName); } while (FindNextFileW(f, &fd));
    FindClose(f); return n;
}
static char *slurp(const WCHAR *name, DWORD *len) {
    WCHAR p[MAX_PATH]; _snwprintf(p, MAX_PATH, L"%ls%ls", dir, name);
    HANDLE h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) { *len = 0; return NULL; }
    DWORD n = GetFileSize(h, NULL), r = 0; char *b = calloc(1, n + 1); ReadFile(h, b, n, &r, NULL); CloseHandle(h);
    *len = r; return b;
}
static void touch(const WCHAR *name) {
    WCHAR p[MAX_PATH]; _snwprintf(p, MAX_PATH, L"%ls%ls", dir, name);
    CloseHandle(CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
}

/* Checks one crash run; returns the report text (caller frees). */
static char *check_report(const char *label, int want_dump) {
    WCHAR last[MAX_PATH] = L"";
    int n = count(TWE_PRODUCT_W L"_crash_*.txt", last);
    CHECK(n == 1, "%s: one report written (%d)", label, n);
    DWORD len; char *r = n ? slurp(last, &len) : NULL;
    if (!r) return NULL;
    CHECK(strstr(r, "exception: 0xc0000005 (access violation)") != NULL, "%s: report names the exception", label);
    CHECK(strstr(r, "writing address 0x00000010") != NULL, "%s: report gives the faulting data address", label);
    char want[64]; snprintf(want, sizeof want, "0x%08lx", (unsigned long)(uintptr_t)crash_here_deep);
    char *at = strstr(r, " at ");
    unsigned long eip = at ? strtoul(at + 4, NULL, 16) : 0;
    CHECK(eip >= (uintptr_t)crash_here_deep && eip < (uintptr_t)crash_here_deep + 32, "%s: faulting address is inside the crashing function (%08lx vs %s)", label, eip, want);
    char *stk = strstr(r, "call stack");
    unsigned long lo = (unsigned long)(uintptr_t)crash_here, found = 0;
    for (char *q = stk; q && (q = strstr(q, " 0x")); q++) { unsigned long a = strtoul(q + 1, NULL, 16); if (a > lo && a < lo + 48) found = a; }
    CHECK(found != 0, "%s: stack section contains the caller's return address", label);
    CHECK(strstr(r, "test_crashreport.exe") != NULL && strstr(r, "modules:") != NULL, "%s: report lists modules", label);
    char *md = strstr(r, "minidump: ");
    CHECK(md && !strncmp(md + 10, want_dump ? "written" : "off", want_dump ? 7 : 3), "%s: minidump state %s", label, want_dump ? "written" : "off");
    if (want_dump) {
        size_t l = wcslen(last); wcscpy(last + l - 4, L".dmp");
        DWORD dl; char *d = slurp(last, &dl);
        CHECK(d && dl > 1024 && !memcmp(d, "MDMP", 4), "%s: minidump file is a valid MDMP (%lu bytes)", label, dl);
        free(d);
    } else CHECK(count(TWE_PRODUCT_W L"_crash_*.dmp", NULL) == 0, "%s: no minidump file", label);
    return r;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    GetFullPathNameW(L"crashtest\\", MAX_PATH, dir, NULL);
    if (argc > 2 && !strcmp(argv[1], "child")) return child(argv[2]);
    CreateDirectoryW(dir, NULL);

    clear_dir();
    DWORD code = run_child("main");
    CHECK(code == 0xC0000005, "main thread: process still ends with the crash's code (%08lx)", code);
    DWORD ml; char *m = slurp(L"game_filter.txt", &ml);
    CHECK(m && !strcmp(m, "c0000005"), "main thread: the game's filter still ran, after the report, with the same exception");
    free(m);
    char *r = check_report("main thread", 1);
    CHECK(r && strstr(r, "the game's main thread") == NULL, "main thread: thread label (test host has no engine main thread id)");
    free(r);

    clear_dir();
    code = run_child("thread");
    CHECK(code == 0xC0000005, "second thread: process ends with the crash's code (%08lx)", code);
    m = slurp(L"game_filter.txt", &ml); CHECK(m && !strcmp(m, "c0000005"), "second thread: game filter chained"); free(m);
    free(check_report("second thread", 1));

    clear_dir();
    code = run_child("null");
    CHECK(code == 0xC0000005, "filter cleared to NULL: same outcome as without a filter (%08lx)", code);
    CHECK(count(L"game_filter.txt", NULL) == 0, "filter cleared to NULL: the game's (removed) filter did not run");
    free(check_report("filter cleared", 1));

    clear_dir();
    code = run_child("nodump");
    CHECK(code == 0xC0000005, "MiniDump=0: crash code kept (%08lx)", code);
    free(check_report("MiniDump=0", 0));

    clear_dir();
    code = run_child("off");
    CHECK(code == 0xC0000005, "reporter off: crash code (%08lx)", code);
    CHECK(count(TWE_PRODUCT_W L"_crash_*", NULL) == 0, "reporter off: nothing written");
    m = slurp(L"game_filter.txt", &ml); CHECK(m && !strcmp(m, "c0000005"), "reporter off: game filter ran"); free(m);

    clear_dir();
    for (int i = 0; i < 12; i++) {
        WCHAR n[64]; _snwprintf(n, 64, TWE_PRODUCT_W L"_crash_2020010%d_0000%02d_1.txt", i % 10, i); touch(n);
        _snwprintf(n, 64, TWE_PRODUCT_W L"_crash_2020010%d_0000%02d_1.dmp", i % 10, i); touch(n);
    }
    code = run_child("main");
    WCHAR last[MAX_PATH] = L"";
    int n = count(TWE_PRODUCT_W L"_crash_*.txt", last);
    CHECK(n == 10, "Keep=10: 12 old reports pruned to 9 plus the new one (%d)", n);
    CHECK(wcsncmp(last, TWE_PRODUCT_W L"_crash_2020", 19) != 0, "Keep=10: the newest report is the new crash");
    CHECK(count(TWE_PRODUCT_W L"_crash_*.dmp", NULL) == 10, "Keep=10: dumps pruned with their reports");
    CHECK(count(TWE_PRODUCT_W L"_crash_20200100_000000_1.txt", NULL) == 0 && count(TWE_PRODUCT_W L"_crash_20200109_000009_1.txt", NULL) == 1, "Keep=10: the oldest go first");

    /* Out-of-memory report: a fake memory manager with the callback field at +0x4AC, as on TW 1.9. */
    clear_dir();
    CHECK(twe_oom_install_for((uintptr_t)&fake_mgr_ptr, 0x4AC, (uintptr_t)fake_oom_cb) == 0, "oom: refused before the reporter is set up");
    CHECK(twe_crash_install_for(GetModuleHandleW(NULL), dir, -1, 0) == 0, "oom: reporter set up in this process");
    fake_mgr.cb = (void *)other_filter;
    CHECK(twe_oom_install_for((uintptr_t)&fake_mgr_ptr, 0x4AC, (uintptr_t)fake_oom_cb) == 0 && fake_mgr.cb == (void *)other_filter, "oom: refused when the callback is not the expected one (unchanged)");
    fake_mgr.cb = (void *)fake_oom_cb;
    CHECK(twe_oom_install_for((uintptr_t)&fake_mgr_ptr, 0x4AC, (uintptr_t)fake_oom_cb) == 1 && fake_mgr.cb != (void *)fake_oom_cb, "oom: callback pointer swapped");
    typedef char (__cdecl *OomCb)(void *, unsigned, unsigned, void *);
    char rv = ((OomCb)fake_mgr.cb)(&fake_mgr, 123456789u, 123456789u + 64, (void *)0x77);
    CHECK(rv == 0x5A && oom_args[0] == (uintptr_t)&fake_mgr && oom_args[1] == 123456789u && oom_args[2] == 123456789u + 64 && oom_args[3] == 0x77 && oom_calls == 1,
          "oom: the game's callback ran once with the same arguments and its result is returned");
    WCHAR olast[MAX_PATH] = L"";
    CHECK(count(TWE_PRODUCT_W L"_crash_*_oom1.txt", olast) == 1, "oom: report written");
    DWORD ol; char *orep = olast[0] ? slurp(olast, &ol) : NULL;
    CHECK(orep && strstr(orep, "failed request: 123456789 bytes") && strstr(orep, "largest free block: ") && strstr(orep, "address space: ")
          && strstr(orep, "process: private ") && strstr(orep, "system: physical memory "), "oom: report has the request, address-space map summary, process and system memory");
    char *ls = orep ? strstr(orep, "largest free block: ") : NULL;
    CHECK(ls && atof(ls + 20) > 1.0, "oom: largest free block is plausible (%.2f MB)", ls ? atof(ls + 20) : 0.0);
    free(orep);
    for (int i = 0; i < 4; i++) ((OomCb)fake_mgr.cb)(&fake_mgr, 1000u + i, 1064u + i, NULL);
    CHECK(oom_calls == 5 && count(TWE_PRODUCT_W L"_crash_*_oom*.txt", NULL) == 3, "oom: every call reaches the game's callback, at most 3 reports (%d)", count(TWE_PRODUCT_W L"_crash_*_oom*.txt", NULL));

    clear_dir();
    printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures != 0;
}

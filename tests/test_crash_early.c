/* CrashReport from DllMain: a child process loads build\d3d9.dll (TWEngine) with [CrashReport] Enabled=1,
   registers its own filter afterwards (as the game's WinMain does), and crashes before any Direct3D call.
   The report must exist, the child's filter must still run, and the exit code must be the crash's.
   Run from build\ (creates build\test_early\). */
#include <windows.h>
#include "game.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static WCHAR run[MAX_PATH];
static LONG WINAPI game_filter(EXCEPTION_POINTERS *ep) {
    WCHAR p[MAX_PATH]; wsprintfW(p, L"%s\\game_filter.txt", run);
    HANDLE h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); DWORD w;
    char b[16]; wsprintfA(b, "%08lx", ep->ExceptionRecord->ExceptionCode); WriteFile(h, b, 8, &w, NULL); CloseHandle(h);
    return EXCEPTION_EXECUTE_HANDLER;
}
static int count(const WCHAR *pattern, WCHAR *found) {
    WCHAR pat[MAX_PATH]; wsprintfW(pat, L"%s\\%s", run, pattern);
    WIN32_FIND_DATAW fd; HANDLE f = FindFirstFileW(pat, &fd); int n = 0;
    if (f == INVALID_HANDLE_VALUE) return 0;
    do { n++; if (found) wcscpy(found, fd.cFileName); } while (FindNextFileW(f, &fd));
    FindClose(f); return n;
}
static char *slurp(const WCHAR *name) {
    WCHAR p[MAX_PATH]; wsprintfW(p, L"%s\\%s", run, name);
    HANDLE h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD n = GetFileSize(h, NULL), r = 0; char *b = calloc(1, n + 1); ReadFile(h, b, n, &r, NULL); CloseHandle(h); return b;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    GetFullPathNameW(L"test_early", MAX_PATH, run, NULL);
    if (argc > 1 && !strcmp(argv[1], "child")) {
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
        WCHAR dll[MAX_PATH]; wsprintfW(dll, L"%s\\d3d9.dll", run);
        if (!LoadLibraryW(dll)) return 90;
        SetUnhandledExceptionFilter(game_filter);
        HANDLE h = CreateFileA("Data\\INI\\recent_marker_test.ini", GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);   /* fails */
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        *(volatile int *)0x20 = 1;   /* crash before any Direct3DCreate9 */
        return 91;
    }
    CreateDirectoryW(run, NULL);
    WCHAR p[MAX_PATH];
    const WCHAR *old[] = { TWE_PRODUCT_W L"_crash_*", L"game_filter.txt", TWE_PRODUCT_W L".log" };
    for (int i = 0; i < 3; i++) {
        WCHAR f[MAX_PATH]; while (count(old[i], f)) { wsprintfW(p, L"%s\\%s", run, f); if (!DeleteFileW(p)) break; }
    }
    wsprintfW(p, L"%s\\d3d9.dll", run); CHECK(CopyFileW(L"d3d9.dll", p, FALSE), "copy build d3d9.dll");
    wsprintfW(p, L"%s\\" TWE_PRODUCT_W L".ini", run);
    const char *cfg = "[CrashReport]\r\nEnabled=1\r\nMiniDump=1\r\n";
    HANDLE f = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); DWORD w; WriteFile(f, cfg, (DWORD)strlen(cfg), &w, NULL); CloseHandle(f);

    WCHAR exe[MAX_PATH], cmd[1024]; GetModuleFileNameW(NULL, exe, MAX_PATH); wsprintfW(cmd, L"\"%s\" child", exe);
    STARTUPINFOW si; memset(&si, 0, sizeof si); si.cb = sizeof si; PROCESS_INFORMATION pi;
    CHECK(CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi), "child started");
    WaitForSingleObject(pi.hProcess, 120000); DWORD code = 0; GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    CHECK(code == 0xC0000005, "child ends with the crash's code (%08lx)", code);
    char *g = slurp(L"game_filter.txt");
    CHECK(g && !strcmp(g, "c0000005"), "the filter registered after " TWE_PRODUCT " loaded still ran"); free(g);
    WCHAR rep[MAX_PATH] = L"";
    CHECK(count(TWE_PRODUCT_W L"_crash_*.txt", rep) == 1, "report written for a crash before any Direct3D call");
    char *r = rep[0] ? slurp(rep) : NULL;
    CHECK(r && strstr(r, "exception: 0xc0000005 (access violation)") && strstr(r, "writing address 0x00000020"), "report names the exception and address");
    CHECK(r && strstr(r, "minidump: written"), "minidump written (dbghelp loaded by the reporter thread)");
    CHECK(r && strstr(r, "last files the game opened") && strstr(r, "Data\\INI\\recent_marker_test.ini  (failed)"), "report lists the last file opened (and that it failed)");
    CHECK(count(TWE_PRODUCT_W L"_crash_*.dmp", NULL) == 1, "minidump file present");
    free(r);
    printf(failures ? "FAILED (%d)\n" : "ALL PASSED\n", failures);
    return failures != 0;
}

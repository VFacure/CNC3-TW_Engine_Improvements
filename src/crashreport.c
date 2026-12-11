/* E9 CrashReport (toggle [Engine] CrashReport): when the game is already crashing (an exception that no
   code handled reaches the top-level filter), write TWEngine_crash_<time>_<pid>.txt and a minidump beside
   TWEngine, then hand the exception to the filter the game registered, exactly as without TWEngine.

   How it stays out of the way:
   - Our filter is registered once; the game's own calls to SetUnhandledExceptionFilter (through the
     game's import table) only change the "next" filter we chain to, with the same return values Windows
     gives, so the game's crash handling is unchanged (including SetUnhandledExceptionFilter(NULL)).
   - The report is written by a thread created at start-up that sleeps until a crash: nothing runs, loads
     or allocates while the game is healthy. dbghelp is loaded at start-up, so a crash inside the loader
     lock cannot deadlock the dump. The crashing thread waits at most a bounded time for the report.
   - Only one crash is reported; a second exception (or a fault in the reporter) goes straight to the
     game's filter. */
#include "twe.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <tlhelp32.h>
#include <psapi.h>
#include "oom_sites.h"

#pragma pack(push, 4)
typedef struct { DWORD ThreadId; EXCEPTION_POINTERS *ExceptionPointers; BOOL ClientPointers; } MdExc;
#pragma pack(pop)
typedef BOOL (WINAPI *MiniDumpWriteDump_t)(HANDLE, DWORD, HANDLE, int, MdExc *, void *, void *);

static LPTOP_LEVEL_EXCEPTION_FILTER volatile g_next;
static HANDLE ev_go, ev_done;
static EXCEPTION_POINTERS *g_ep;
static DWORD g_tid;
static LONG g_busy;
static MiniDumpWriteDump_t mdwd;
static int dump_type;           /* -1 = no dump */
static DWORD wait_ms;
static WCHAR out_dir[MAX_PATH];
static int iat_patched;

/* ---------- report text (static buffers: the heap may be what is broken) ---------- */
static char rep[48 * 1024];
static int rlen;
static void ap(const char *fmt, ...) {
    if (rlen >= (int)sizeof rep - 1) return;
    va_list a; va_start(a, fmt); int n = vsnprintf(rep + rlen, sizeof rep - rlen, fmt, a); va_end(a);
    if (n < 0) return;
    rlen += n; if (rlen > (int)sizeof rep - 1) rlen = sizeof rep - 1;
}

static int readable(const void *p, size_t n) {
    const char *b = (const char *)p;
    for (int k = 0; k < 2; k++) {
        MEMORY_BASIC_INFORMATION m;
        const char *q = k ? b + n - 1 : b;
        if (!VirtualQuery(q, &m, sizeof m) || m.State != MEM_COMMIT) return 0;
        if (m.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return 0;
        if (!(m.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                           PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return 0;
    }
    return 1;
}
static int executable(uintptr_t a) {
    MEMORY_BASIC_INFORMATION m;
    if (!VirtualQuery((void *)a, &m, sizeof m) || m.State != MEM_COMMIT) return 0;
    return (m.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY | PAGE_EXECUTE)) != 0;
}

typedef struct { uintptr_t base; DWORD size; char name[48]; } Mod;
static Mod mods[512];
static int nmods;
static void load_modules(void) {
    nmods = 0;
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, GetCurrentProcessId());
    if (s == INVALID_HANDLE_VALUE) return;
    MODULEENTRY32W me; me.dwSize = sizeof me;
    for (BOOL ok = Module32FirstW(s, &me); ok && nmods < (int)(sizeof mods / sizeof *mods); ok = Module32NextW(s, &me)) {
        Mod *m = &mods[nmods++];
        m->base = (uintptr_t)me.modBaseAddr; m->size = me.modBaseSize;
        WideCharToMultiByte(CP_ACP, 0, me.szModule, -1, m->name, sizeof m->name, NULL, NULL);
        m->name[sizeof m->name - 1] = 0;
    }
    CloseHandle(s);
}
static const Mod *mod_of(uintptr_t a) {
    for (int i = 0; i < nmods; i++) if (a - mods[i].base < mods[i].size) return &mods[i];
    return NULL;
}
static void ap_addr(uintptr_t a) {
    const Mod *m = mod_of(a);
    if (m) ap("0x%08lx = %s+0x%lx", (unsigned long)a, m->name, (unsigned long)(a - m->base));
    else ap("0x%08lx", (unsigned long)a);
}
/* A return address is preceded by a call: E8 rel32, or FF /2 with 0-5 bytes of ModRM/SIB/displacement. */
static int after_call(uintptr_t a) {
    if (!mod_of(a) || !executable(a) || !readable((void *)(a - 7), 7)) return 0;
    const uint8_t *p = (const uint8_t *)a;
    if (p[-5] == 0xE8) return 1;
    for (int k = 2; k <= 7; k++) if (p[-k] == 0xFF && (p[-k + 1] & 0x38) == 0x10) return 1;
    return 0;
}

static const char *code_name(DWORD c) {
    switch (c) {
    case EXCEPTION_ACCESS_VIOLATION: return "access violation";
    case EXCEPTION_STACK_OVERFLOW: return "stack overflow";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "integer divide by zero";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "illegal instruction";
    case EXCEPTION_PRIV_INSTRUCTION: return "privileged instruction";
    case EXCEPTION_IN_PAGE_ERROR: return "in-page error";
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "array bounds exceeded";
    case EXCEPTION_FLT_DIVIDE_BY_ZERO: case EXCEPTION_FLT_INVALID_OPERATION: case EXCEPTION_FLT_OVERFLOW:
    case EXCEPTION_FLT_UNDERFLOW: case EXCEPTION_FLT_STACK_CHECK: case EXCEPTION_FLT_DENORMAL_OPERAND:
    case EXCEPTION_FLT_INEXACT_RESULT: return "floating-point exception";
    case EXCEPTION_BREAKPOINT: return "breakpoint";
    case 0xE06D7363: return "C++ exception (uncaught)";
    case 0xC0000409: return "stack buffer overrun (security check)";
    case 0xC0000374: return "heap corruption";
    default: return "other";
    }
}

static HANDLE open_out(const WCHAR *stem, const WCHAR *ext, WCHAR *path) {
    _snwprintf(path, MAX_PATH, L"%ls%ls%ls", out_dir, stem, ext); path[MAX_PATH - 1] = 0;
    HANDLE h = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) return h;
    WCHAR tmp[MAX_PATH]; DWORD n = GetTempPathW(MAX_PATH, tmp);   /* game folder not writable */
    if (!n || n >= MAX_PATH) return INVALID_HANDLE_VALUE;
    _snwprintf(path, MAX_PATH, L"%ls%ls%ls", tmp, stem, ext); path[MAX_PATH - 1] = 0;
    return CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
}

static void ap_recent_files(void) {
    static char buf[16 * 200];
    if (twe_fileio_recent(buf, sizeof buf) > 0) { ap("\r\nlast files the game opened (newest last):\r\n"); ap("%s", buf); }
}

static void write_report(EXCEPTION_POINTERS *ep, DWORD tid) {
    SYSTEMTIME t; GetLocalTime(&t);
    WCHAR stem[64]; _snwprintf(stem, 64, TWE_PRODUCT_W L"_crash_%04u%02u%02u_%02u%02u%02u_%lu", t.wYear, t.wMonth, t.wDay,
                               t.wHour, t.wMinute, t.wSecond, GetCurrentProcessId());
    stem[63] = 0;
    load_modules();
    const EXCEPTION_RECORD *er = ep->ExceptionRecord;
    const CONTEXT *c = ep->ContextRecord;
    rlen = 0;
    ap(TWE_PRODUCT " %s crash report\r\n", TWE_VERSION);
    ap("time: %04u-%02u-%02u %02u:%02u:%02u.%03u\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    ap("exe: kind %d, sha256 (LAA cleared) %s\r\n", twe_exe_kind, twe_exe_sha_canon[0] ? twe_exe_sha_canon : "(unknown)");
    ap(TWE_PRODUCT " switches: %s\r\n", twe_improvements);
    ap("thread: %lu (%s)\r\n", tid, tid == twe_main_tid ? "the game's main thread" : "another thread");
    if (twe_addr.the_game_logic && readable((void *)twe_addr.the_game_logic, 4)) {
        uintptr_t gl = *(uintptr_t *)twe_addr.the_game_logic;
        if (gl && readable((void *)(gl + twe_addr.logic_frame_offset), 4))
            ap("logic frame: %lu\r\n", (unsigned long)*(DWORD *)(gl + twe_addr.logic_frame_offset));
    }
    ap("\r\nexception: 0x%08lx (%s), flags 0x%lx, at ", er->ExceptionCode, code_name(er->ExceptionCode), er->ExceptionFlags);
    ap_addr((uintptr_t)er->ExceptionAddress); ap("\r\n");
    if ((er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION || er->ExceptionCode == EXCEPTION_IN_PAGE_ERROR) && er->NumberParameters >= 2) {
        ULONG_PTR op = er->ExceptionInformation[0];
        ap("  %s address 0x%08lx\r\n", op == 0 ? "reading" : op == 1 ? "writing" : op == 8 ? "executing" : "accessing",
           (unsigned long)er->ExceptionInformation[1]);
    }
    if ((c->ContextFlags & CONTEXT_INTEGER) == CONTEXT_INTEGER)
        ap("registers: eax=%08lx ebx=%08lx ecx=%08lx edx=%08lx esi=%08lx edi=%08lx\r\n",
           c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi);
    if ((c->ContextFlags & CONTEXT_CONTROL) == CONTEXT_CONTROL)
        ap("           eip=%08lx esp=%08lx ebp=%08lx efl=%08lx\r\n", c->Eip, c->Esp, c->Ebp, c->EFlags);
    if ((c->ContextFlags & CONTEXT_FLOATING_POINT) == CONTEXT_FLOATING_POINT)
        ap("           x87 control=%04lx status=%04lx\r\n", c->FloatSave.ControlWord & 0xFFFF, c->FloatSave.StatusWord & 0xFFFF);

    uintptr_t eip = c->Eip;
    if (readable((void *)(eip - 16), 32)) {
        ap("code bytes at eip-16:");
        for (int i = 0; i < 32; i++) ap(i == 16 ? " [%02x]" : " %02x", ((const uint8_t *)(eip - 16))[i]);
        ap("\r\n");
    }

    ap("\r\ncall stack (frame-pointer chain):\r\n  "); ap_addr(eip); ap("\r\n");
    uintptr_t fp = c->Ebp;
    for (int i = 0; i < 48 && fp && !(fp & 3) && readable((void *)fp, 8); i++) {
        uintptr_t next = ((uintptr_t *)fp)[0], ret = ((uintptr_t *)fp)[1];
        if (!mod_of(ret)) break;
        ap("  "); ap_addr(ret); ap("\r\n");
        if (next <= fp) break;
        fp = next;
    }
    ap("\r\nreturn addresses found on the stack (scan from esp; may include stale entries):\r\n");
    uintptr_t sp = c->Esp & ~(uintptr_t)3;
    int shown = 0;
    for (int i = 0; i < 4096 && shown < 64; i++) {
        uintptr_t a = sp + 4 * (uintptr_t)i;
        if (!readable((void *)a, 4)) break;
        uintptr_t v = *(uintptr_t *)a;
        if (after_call(v)) { ap("  esp+%04x: ", 4 * i); ap_addr(v); ap("\r\n"); shown++; }
    }
    ap_recent_files();
    ap("\r\nmodules:\r\n");
    for (int i = 0; i < nmods; i++) ap("  %08lx %08lx %s\r\n", (unsigned long)mods[i].base, mods[i].size, mods[i].name);

    WCHAR txt[MAX_PATH], dmp[MAX_PATH];
    HANDLE h = open_out(stem, L".txt", txt);
    DWORD w;
    if (h != INVALID_HANDLE_VALUE) { WriteFile(h, rep, (DWORD)rlen, &w, NULL); FlushFileBuffers(h); }
    const char *dump_state = "off";
    if (dump_type >= 0) {
        dump_state = "dbghelp unavailable";
        if (mdwd) {
            HANDLE d = open_out(stem, L".dmp", dmp);
            dump_state = "could not create the file";
            if (d != INVALID_HANDLE_VALUE) {
                MdExc mx = { tid, ep, FALSE };
                BOOL ok = mdwd(GetCurrentProcess(), GetCurrentProcessId(), d, dump_type, &mx, NULL, NULL);
                CloseHandle(d);
                dump_state = ok ? "written" : "failed";
            }
        }
    }
    if (h != INVALID_HANDLE_VALUE) {
        char tail[160];
        int n = snprintf(tail, sizeof tail, "\r\nminidump: %s\r\n", dump_state);
        if (n > 0) WriteFile(h, tail, (DWORD)n, &w, NULL);
        CloseHandle(h);
    }
}

static DWORD WINAPI worker_main(void *p) {
    (void)p;
    /* dbghelp is loaded here, not by the installer: the installer may run inside DllMain (loader lock),
       and this thread only starts running once the loader lock is free. Loaded before any crash can be
       handed over (a crash signalled earlier is picked up right after). */
    if (dump_type >= 0) {
        HMODULE dh = GetModuleHandleW(L"dbghelp.dll");
        if (!dh) {
            WCHAR sp[MAX_PATH]; UINT n = GetSystemDirectoryW(sp, MAX_PATH);
            if (n && n < MAX_PATH - 16) { wcscat(sp, L"\\dbghelp.dll"); dh = LoadLibraryW(sp); }
        }
        mdwd = dh ? (MiniDumpWriteDump_t)(void *)GetProcAddress(dh, "MiniDumpWriteDump") : NULL;
        if (!mdwd) twe_log("CrashReport: dbghelp.dll not available, reports without minidump");
    }
    WaitForSingleObject(ev_go, INFINITE);
    write_report(g_ep, g_tid);
    SetEvent(ev_done);
    return 0;
}

static LONG WINAPI crash_filter(EXCEPTION_POINTERS *ep) {
    if (InterlockedCompareExchange(&g_busy, 1, 0) == 0) {
        DWORD e = GetLastError();
        g_ep = ep; g_tid = GetCurrentThreadId();
        SetEvent(ev_go);
        WaitForSingleObject(ev_done, wait_ms);
        SetLastError(e);
    }
    LPTOP_LEVEL_EXCEPTION_FILTER n = g_next;
    return n ? n(ep) : EXCEPTION_CONTINUE_SEARCH;
}

/* The game's SetUnhandledExceptionFilter: same contract as Windows (returns the previous filter), but
   the filter becomes the one we chain to, so ours stays first. */
static LPTOP_LEVEL_EXCEPTION_FILTER WINAPI hook_set(LPTOP_LEVEL_EXCEPTION_FILTER f) {
    return (LPTOP_LEVEL_EXCEPTION_FILTER)InterlockedExchangePointer((PVOID volatile *)&g_next, (PVOID)f);
}

/* Keeps the newest `keep` reports (and their dumps) in dir; names sort by time. */
static void prune(const WCHAR *dir, int keep) {
    static WCHAR names[64][64];   /* the 64 oldest reports; later start-ups remove any further excess */
    int n = 0, total = 0;
    WCHAR pat[MAX_PATH]; _snwprintf(pat, MAX_PATH, L"%ls" TWE_PRODUCT_W L"_crash_*.txt", dir); pat[MAX_PATH - 1] = 0;
    WIN32_FIND_DATAW fd; HANDLE f = FindFirstFileW(pat, &fd);
    if (f == INVALID_HANDLE_VALUE) return;
    do {
        if (wcslen(fd.cFileName) >= 64) continue;
        total++;
        if (n < 64) { wcscpy(names[n++], fd.cFileName); continue; }
        int hi = 0; for (int i = 1; i < 64; i++) if (wcscmp(names[i], names[hi]) > 0) hi = i;
        if (wcscmp(fd.cFileName, names[hi]) < 0) wcscpy(names[hi], fd.cFileName);
    } while (FindNextFileW(f, &fd));
    FindClose(f);
    for (int i = 1; i < n; i++) for (int j = i; j > 0 && wcscmp(names[j - 1], names[j]) > 0; j--) {
        WCHAR tmp[64]; wcscpy(tmp, names[j]); wcscpy(names[j], names[j - 1]); wcscpy(names[j - 1], tmp);
    }
    for (int i = 0; i < n && i < total - keep; i++) {
        WCHAR p[MAX_PATH]; _snwprintf(p, MAX_PATH, L"%ls%ls", dir, names[i]); p[MAX_PATH - 1] = 0;
        DeleteFileW(p);
        size_t l = wcslen(p); if (l > 4) { wcscpy(p + l - 4, L".dmp"); DeleteFileW(p); }
        twe_log("CrashReport: removed old report %ls", names[i]);
    }
}

/* game: module whose import table gets the SetUnhandledExceptionFilter hook (the game's exe).
   dir: output folder with trailing backslash. dump: -1 none, 0 small, 1 with data segments, 2 full memory. */
int twe_crash_install_for(HMODULE game, const WCHAR *dir, int dump, int keep) {
    if (ev_go) return 0;
    wcsncpy(out_dir, dir, MAX_PATH - 1); out_dir[MAX_PATH - 1] = 0;
    if (keep > 0) prune(out_dir, keep - 1);   /* room for one new report */
    static const int types[] = {
        0x0040 | 0x0020 | 0x1000,             /* IndirectlyReferencedMemory | UnloadedModules | ThreadInfo */
        0x0040 | 0x0020 | 0x1000 | 0x0001,    /* + DataSegs (the engine's globals) */
        0x0002 | 0x0020 | 0x1000 | 0x0004,    /* FullMemory | UnloadedModules | ThreadInfo | HandleData */
    };
    dump_type = dump < 0 || dump > 2 ? -1 : types[dump];
    wait_ms = dump == 2 ? 180000 : 60000;
    ev_go = CreateEventW(NULL, FALSE, FALSE, NULL);
    ev_done = CreateEventW(NULL, TRUE, FALSE, NULL);
    HANDLE th = ev_go && ev_done ? CreateThread(NULL, 256 * 1024, worker_main, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL) : NULL;
    if (!th) { twe_log("CrashReport: could not start the reporter thread"); return -1; }
    CloseHandle(th);
    g_next = SetUnhandledExceptionFilter(crash_filter);
    iat_patched = game ? twe_patch_iat(game, "SetUnhandledExceptionFilter", (void *)hook_set, NULL) : 0;
    /* The game's C runtime (MSVCR80) clears the filter before abort() and invalid-parameter reports;
       hooked too, so those still reach the report (and then Windows, exactly as before). */
    HMODULE crt = GetModuleHandleW(L"msvcr80.dll");
    if (crt && crt != game) iat_patched += twe_patch_iat(crt, "SetUnhandledExceptionFilter", (void *)hook_set, NULL);
    twe_log("CrashReport: on (game filter %p, import slots hooked %d, minidump %s)", (void *)g_next, iat_patched,
            dump_type < 0 ? "off" : "on");
    return 0;
}

/* From DllMain: TWEngine's d3d9.dll is loaded during process start-up (d3dx9_29.dll imports it), so the
   filter is in place before the game's own start-up code runs (INI and asset loading included). Only calls
   that are safe under the loader lock: ini read, events, thread creation, VirtualProtect. The log is not
   open yet; twe_crash_install() logs the state later. */
static int installed_early;
void twe_crash_early(void) {
    if (!twe_ini_int(L"CrashReport", L"Enabled", 0)) return;
    int dump = twe_ini_int(L"CrashReport", L"MiniDump", 1);
    if (twe_crash_install_for(GetModuleHandleW(NULL), twe_dir, dump - 1, twe_ini_int(L"CrashReport", L"Keep", 10)) == 0) installed_early = 1;
    /* the same forwarding file hooks as the profiler's FileIO counters, for "last files opened" */
    if (installed_early && twe_ini_int(L"CrashReport", L"RecentFiles", 1)) twe_fileio_install_for(GetModuleHandleW(NULL));
}

/* [CrashReport] Enabled=1, MiniDump=0..3 (0 none, 1 small, 2 + globals, 3 full memory), Keep=N reports. */
/* ---------- out-of-memory report ----------
   The engine's memory manager (object at [0xBDAB88] on TW 1.9) calls a callback when an allocation fails:
   cb(manager, size, size + 64, user) at 0x8A0BCE, cdecl, result in al. The game installs 0x4029B5, which
   shows "Out of memory" and returns false. That dialog is not an exception, so the crash filter never sees
   it. The callback field (+0x4AC) is pointed at oom_cb, which writes TWEngine_crash_<time>_<pid>_oom.txt and
   then calls the game's callback with the same arguments and returns its result. No code is patched; the
   pointer is swapped only if it holds exactly the game's callback. At most 3 reports per run. */
typedef char (__cdecl *OomCb)(void *mgr, unsigned size, unsigned size64, void *user);
static OomCb oom_orig;
static LONG oom_count;

static void ap_memory(void) {
    SYSTEM_INFO si; GetSystemInfo(&si);
    uintptr_t lo = (uintptr_t)si.lpMinimumApplicationAddress, hi = (uintptr_t)si.lpMaximumApplicationAddress;
    unsigned long long priv = 0, img = 0, map = 0, res = 0, fre = 0, big = 0; unsigned nfree_1m = 0;
    for (uintptr_t a = lo; a < hi;) {
        MEMORY_BASIC_INFORMATION m;
        if (!VirtualQuery((void *)a, &m, sizeof m) || !m.RegionSize) break;
        unsigned long long sz = m.RegionSize;
        if (m.State == MEM_FREE) { fre += sz; if (sz > big) big = sz; if (sz >= (1u << 20)) nfree_1m++; }
        else if (m.State == MEM_RESERVE) res += sz;
        else if (m.Type == MEM_IMAGE) img += sz; else if (m.Type == MEM_MAPPED) map += sz; else priv += sz;
        uintptr_t next = (uintptr_t)m.BaseAddress + m.RegionSize;
        if (next <= a) break;
        a = next;
    }
    const double mb = 1048576.0;
    ap("address space: %.0f MB usable; committed private %.1f MB, image %.1f MB, mapped %.1f MB; reserved %.1f MB; free %.1f MB\r\n",
       (hi - lo + 1) / mb, priv / mb, img / mb, map / mb, res / mb, fre / mb);
    ap("largest free block: %.2f MB; free blocks of 1 MB or more: %u\r\n", big / mb, nfree_1m);
    typedef BOOL (WINAPI *Gpmi)(HANDLE, PROCESS_MEMORY_COUNTERS *, DWORD);
    Gpmi gpmi = (Gpmi)(void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "K32GetProcessMemoryInfo");
    PROCESS_MEMORY_COUNTERS pmc; memset(&pmc, 0, sizeof pmc); pmc.cb = sizeof pmc;
    if (gpmi && gpmi(GetCurrentProcess(), &pmc, sizeof pmc))
        ap("process: private %.1f MB (peak %.1f MB), working set %.1f MB (peak %.1f MB)\r\n", pmc.PagefileUsage / mb,
           pmc.PeakPagefileUsage / mb, pmc.WorkingSetSize / mb, pmc.PeakWorkingSetSize / mb);
    MEMORYSTATUSEX ms; ms.dwLength = sizeof ms;
    if (GlobalMemoryStatusEx(&ms))
        ap("system: physical memory %.0f MB free of %.0f MB; commit %.0f MB free of %.0f MB\r\n", ms.ullAvailPhys / mb,
           ms.ullTotalPhys / mb, ms.ullAvailPageFile / mb, ms.ullTotalPageFile / mb);
}

static void write_oom(unsigned size, void *mgr, uintptr_t sp, int n) {
    SYSTEMTIME t; GetLocalTime(&t);
    WCHAR stem[64]; _snwprintf(stem, 64, TWE_PRODUCT_W L"_crash_%04u%02u%02u_%02u%02u%02u_%lu_oom%d", t.wYear, t.wMonth, t.wDay,
                               t.wHour, t.wMinute, t.wSecond, GetCurrentProcessId(), n);
    stem[63] = 0;
    load_modules();
    rlen = 0;
    ap(TWE_PRODUCT " %s out-of-memory report (the game will now show its \"Out of memory\" message)\r\n", TWE_VERSION);
    ap("time: %04u-%02u-%02u %02u:%02u:%02u.%03u\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    ap("exe: kind %d, sha256 (LAA cleared) %s\r\n", twe_exe_kind, twe_exe_sha_canon[0] ? twe_exe_sha_canon : "(unknown)");
    ap(TWE_PRODUCT " switches: %s\r\n", twe_improvements);
    ap("thread: %lu (%s)\r\n", GetCurrentThreadId(), GetCurrentThreadId() == twe_main_tid ? "the game's main thread" : "another thread");
    if (twe_addr.the_game_logic && readable((void *)twe_addr.the_game_logic, 4)) {
        uintptr_t gl = *(uintptr_t *)twe_addr.the_game_logic;
        if (gl && readable((void *)(gl + twe_addr.logic_frame_offset), 4))
            ap("logic frame: %lu\r\n", (unsigned long)*(DWORD *)(gl + twe_addr.logic_frame_offset));
    }
    ap("\r\nfailed request: %u bytes (%.2f MB), memory manager %p\r\n", size, size / 1048576.0, mgr);
    ap_memory();
    ap("\r\nreturn addresses found on the stack (who asked for the memory; may include stale entries):\r\n");
    int shown = 0;
    for (int i = 0; i < 4096 && shown < 48; i++) {
        uintptr_t a = sp + 4 * (uintptr_t)i;
        if (!readable((void *)a, 4)) break;
        uintptr_t v = *(uintptr_t *)a;
        if (after_call(v)) { ap("  "); ap_addr(v); ap("\r\n"); shown++; }
    }
    ap_recent_files();
    ap("\r\nmodules:\r\n");
    for (int i = 0; i < nmods; i++) ap("  %08lx %08lx %s\r\n", (unsigned long)mods[i].base, mods[i].size, mods[i].name);
    WCHAR path[MAX_PATH]; HANDLE h = open_out(stem, L".txt", path); DWORD w;
    if (h != INVALID_HANDLE_VALUE) { WriteFile(h, rep, (DWORD)rlen, &w, NULL); CloseHandle(h); }
    twe_log("CrashReport: out-of-memory report written (%u bytes requested)", size);
}

static char __cdecl oom_cb(void *mgr, unsigned size, unsigned size64, void *user) {
    LONG n = InterlockedIncrement(&oom_count);
    if (n <= 3 && InterlockedCompareExchange(&g_busy, 1, 0) == 0) {
        DWORD e = GetLastError();
        write_oom(size, mgr, (uintptr_t)__builtin_frame_address(0), (int)n);
        InterlockedExchange(&g_busy, 0);
        SetLastError(e);
    }
    return oom_orig(mgr, size, size64, user);
}

/* mgr_global: address of the memory-manager pointer; field: callback offset; expected: the game's callback. */
int twe_oom_install_for(uintptr_t mgr_global, unsigned field, uintptr_t expected) {
    if (!out_dir[0] || oom_orig) return 0;
    uintptr_t mgr = *(volatile uintptr_t *)mgr_global;
    if (!mgr || !readable((void *)(mgr + field), 4)) { twe_log("CrashReport: memory manager not found, out-of-memory report off"); return 0; }
    void *volatile *slot = (void *volatile *)(mgr + field);
    if ((uintptr_t)*slot != expected) { twe_log("CrashReport: out-of-memory callback is %p, not the game's; report off", *slot); return 0; }
    oom_orig = (OomCb)expected;
    if (InterlockedCompareExchangePointer((PVOID volatile *)slot, (PVOID)oom_cb, (PVOID)expected) != (PVOID)expected) {
        oom_orig = NULL; twe_log("CrashReport: out-of-memory callback changed during install; report off"); return 0;
    }
    twe_log("CrashReport: out-of-memory report on");
    return 1;
}

int twe_crash_install(void) {
    int r;
    if (installed_early) {
        r = 0;
        twe_log("CrashReport: on (installed at DLL load; game filter %p, import slots hooked %d, minidump %s)", (void *)g_next,
                iat_patched, dump_type < 0 ? "off" : "on");
    } else {
        int dump = twe_ini_int(L"CrashReport", L"MiniDump", 1);
        r = twe_crash_install_for(GetModuleHandleW(NULL), twe_dir, dump - 1, twe_ini_int(L"CrashReport", L"Keep", 10));
        if (r == 0 && twe_ini_int(L"CrashReport", L"RecentFiles", 1)) twe_fileio_install_for(GetModuleHandleW(NULL));
    }
    if (r == 0 && twe_exe_kind == TWE_EXE_GAME && twe_ini_int(L"CrashReport", L"OutOfMemory", 1)) {
        if (!twe_oom_sites_ok()) twe_log("CrashReport: memory-manager code differs from " TWE_GAME_SHORT ", out-of-memory report off");
        else twe_oom_install_for(TWE_OOM_MGR_GLOBAL, TWE_OOM_CB_FIELD, TWE_OOM_GAME_CB);
    }
    return r;
}

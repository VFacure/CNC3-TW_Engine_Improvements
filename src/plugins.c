/* Plugin loader for modders (TWEngine.ini [Plugins]; API in sdk/twengine_plugin.h).
   Off by default. When enabled it loads every *.dll of TWEnginePlugins beside this DLL and, with
   ModPlugins=1, of <mod folder>\TWEnginePlugins (mod folder = folder of the -modConfig .skudef), in name
   order, and calls their TWE_PluginInit with the API table. With no plugin present nothing changes.
   Patch and hook requests are refused unless the target bytes are exactly the expected ones and the
   executable is a known version. The logic-tick hook (GameLogic::update, TW 1.9 0x5BFD87) is installed
   only when a plugin asks for tick callbacks. */
#define TWE_HOST
#include "twe.h"
#include "../sdk/twengine_plugin.h"
#include "MinHook.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAXCB = 16, MAXPLUG = 64 };
static struct { TWE_TickFn fn; void *ctx; } ticks[MAXCB];
static struct { TWE_FrameFn fn; void *ctx; } frames[MAXCB];
static volatile LONG nticks, nframes;
static int nplugins;

static void __cdecl api_log(const char *fmt, ...) {
    char buf[900]; va_list a; va_start(a, fmt); vsnprintf(buf, sizeof buf, fmt, a); va_end(a);
    twe_log("plugin: %s", buf);
}

static int writable_code(uintptr_t at, uint32_t n) {
    MEMORY_BASIC_INFORMATION m;
    if (!at || !n || n > 4096 || !VirtualQuery((void *)at, &m, sizeof m) || m.State != MEM_COMMIT) return 0;
    if (at + n > (uintptr_t)m.BaseAddress + m.RegionSize) return 0;
    return (m.Protect & 0xFF) != PAGE_NOACCESS && !(m.Protect & PAGE_GUARD);
}

static int __cdecl api_patch(uintptr_t at, const void *expect, const void *bytes, uint32_t n) {
    if (twe_exe_kind == TWE_EXE_UNKNOWN || !expect || !bytes || !writable_code(at, n)) { twe_log("plugin: patch at %08x refused", (unsigned)at); return 0; }
    if (memcmp((const void *)at, expect, n)) { twe_log("plugin: patch at %08x refused (bytes differ)", (unsigned)at); return 0; }
    DWORD old;
    if (!VirtualProtect((void *)at, n, PAGE_EXECUTE_READWRITE, &old)) return 0;
    memcpy((void *)at, bytes, n);
    VirtualProtect((void *)at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)at, n);
    twe_log("plugin: patched %u bytes at %08x", (unsigned)n, (unsigned)at);
    return 1;
}

static int __cdecl api_hook(uintptr_t at, const void *expect, uint32_t n, void *detour, void **original) {
    if (twe_exe_kind == TWE_EXE_UNKNOWN || !expect || n < 5 || !detour || !original || !writable_code(at, n)) { twe_log("plugin: hook at %08x refused", (unsigned)at); return 0; }
    if (memcmp((const void *)at, expect, n)) { twe_log("plugin: hook at %08x refused (bytes differ)", (unsigned)at); return 0; }
    MH_STATUS s = MH_CreateHook((void *)at, detour, original);
    if (s == MH_OK) s = MH_EnableHook((void *)at);
    if (s != MH_OK) { twe_log("plugin: hook at %08x failed: %s", (unsigned)at, MH_StatusToString(s)); return 0; }
    twe_log("plugin: hooked %08x", (unsigned)at);
    return 1;
}

static void *__cdecl api_game_logic(void) {
    return twe_addr.the_game_logic ? *(void *volatile *)twe_addr.the_game_logic : NULL;
}
static uint32_t __cdecl api_logic_frame(void) {
    uint8_t *gl = api_game_logic();
    return gl ? *(volatile uint32_t *)(gl + twe_addr.logic_frame_offset) : 0;
}

/* Logic tick: GameLogic::update(phase) is called once per phase (several per tick); the frame counter
   changes once per tick, so callbacks fire when it has changed since the last call. */
#define TICK_AT TWE_S_TICK_AT   /* GameLogic::update: TW 1.9 0x5BFD87, KW 1.2 0x5EE753 */
static const uint8_t tick_bytes[9] = { 0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x74, 0x02, 0x00, 0x00 };
typedef void (__fastcall *UpdateFn)(void *self, void *edx, int phase);
static UpdateFn orig_update;
static uint32_t last_frame;
static int tick_hooked;
/* The profiler's tick timer (set by profiler.c; NULL when not profiling): sees every update call's time. */
void (*volatile twe_logic_timer)(int phase, LONGLONG t0, LONGLONG t1, uint32_t frame_before, uint32_t frame_after);
static void __fastcall update_hook(void *self, void *edx, int phase) {
    void (*timer)(int, LONGLONG, LONGLONG, uint32_t, uint32_t) = twe_logic_timer;
    if (timer) {
        uint32_t f0 = api_logic_frame(); LARGE_INTEGER t0, t1;
        QueryPerformanceCounter(&t0); orig_update(self, edx, phase); QueryPerformanceCounter(&t1);
        timer(phase, t0.QuadPart, t1.QuadPart, f0, api_logic_frame());
    } else orig_update(self, edx, phase);
    uint32_t f = api_logic_frame();
    if (f != last_frame) {
        last_frame = f;
        LONG n = nticks;
        for (LONG i = 0; i < n; i++) ticks[i].fn(f, ticks[i].ctx);
    }
}

/* Installs the GameLogic::update hook once (shared by plugins' on_logic_tick and the profiler's tick timer). */
int twe_logic_hook_install(void) {
    if (tick_hooked) return 1;
    if (twe_exe_kind != TWE_EXE_GAME) return 0;
    if (memcmp((const void *)TICK_AT, tick_bytes, sizeof tick_bytes)) { twe_log("logic-tick hook refused (bytes differ)"); return 0; }
    MH_STATUS s = MH_CreateHook((void *)TICK_AT, (void *)update_hook, (void **)&orig_update);
    if (s == MH_OK) s = MH_EnableHook((void *)TICK_AT);
    if (s != MH_OK) { twe_log("logic-tick hook failed: %s", MH_StatusToString(s)); return 0; }
    tick_hooked = 1; last_frame = api_logic_frame();
    twe_log("logic-tick hook installed");
    return 1;
}

static int __cdecl api_on_logic_tick(TWE_TickFn fn, void *ctx) {
    if (!fn || nticks >= MAXCB || twe_exe_kind != TWE_EXE_GAME) return 0;
    if (!twe_logic_hook_install()) return 0;
    ticks[nticks].fn = fn; ticks[nticks].ctx = ctx; nticks++;
    return 1;
}
static int __cdecl api_on_frame(TWE_FrameFn fn, void *ctx) {
    if (!fn || nframes >= MAXCB) return 0;
    frames[nframes].fn = fn; frames[nframes].ctx = ctx; nframes++;
    return 1;
}

/* Called from the Present hook (main thread, outermost Present only). */
void twe_plugins_frame(void) {
    LONG n = nframes;
    for (LONG i = 0; i < n; i++) frames[i].fn(frames[i].ctx);
}

static TWE_Api api;
void twe_script_fill_api(TWE_Api *a);   /* scriptapi.c */
static int cmp_names(const void *a, const void *b) { return _wcsicmp((const WCHAR *)a, (const WCHAR *)b); }

/* Loads every *.dll in dir (with trailing backslash) in name order; returns the number kept loaded. */
int twe_plugins_load_dir(const WCHAR *dir) {
    if (!api.size) {
        api.api_version = TWE_PLUGIN_API_VERSION; api.size = sizeof api;
        api.engine_version = TWE_VERSION; api.exe_kind = twe_exe_kind; api.exe_sha256 = twe_exe_sha_canon;
        api.main_thread_id = twe_main_tid; api.log = api_log; api.patch = api_patch; api.hook = api_hook;
        api.on_logic_tick = api_on_logic_tick; api.on_frame = api_on_frame;
        api.game_logic = api_game_logic; api.logic_frame = api_logic_frame;
        twe_script_fill_api(&api);
    }
    static WCHAR names[MAXPLUG][MAX_PATH];
    int n = 0, kept = 0;
    WCHAR pat[MAX_PATH]; _snwprintf(pat, MAX_PATH, L"%ls*.dll", dir); pat[MAX_PATH - 1] = 0;
    WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do { if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && n < MAXPLUG) { wcsncpy(names[n], fd.cFileName, MAX_PATH - 1); names[n][MAX_PATH - 1] = 0; n++; } } while (FindNextFileW(h, &fd));
    FindClose(h);
    qsort(names, n, sizeof names[0], cmp_names);
    for (int i = 0; i < n; i++) {
        WCHAR full[MAX_PATH]; _snwprintf(full, MAX_PATH, L"%ls%ls", dir, names[i]); full[MAX_PATH - 1] = 0;
        HMODULE m = LoadLibraryExW(full, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!m) { twe_log("plugin %ls: load failed (error %lu)", names[i], GetLastError()); continue; }
        typedef int (__cdecl *InitFn)(const TWE_Api *);
        InitFn init = (InitFn)(void *)GetProcAddress(m, "TWE_PluginInit");
        if (!init) init = (InitFn)(void *)GetProcAddress(m, "_TWE_PluginInit");
        if (!init) { twe_log("plugin %ls: no TWE_PluginInit export, unloaded", names[i]); FreeLibrary(m); continue; }
        int ok = init(&api);
        twe_log("plugin %ls: %s", names[i], ok ? "loaded" : "declined, unloaded");
        if (ok) { kept++; nplugins++; } else FreeLibrary(m);
    }
    return kept;
}

/* Folder of the -modConfig .skudef on the command line (with trailing backslash), or 0. */
static int mod_dir(WCHAR *out) {
    int argc; WCHAR **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    int found = 0;
    if (argv) {
        for (int i = 0; i + 1 < argc && !found; i++) if (!_wcsicmp(argv[i], L"-modConfig")) {
            WCHAR *p = argv[i + 1], *slash = NULL;
            for (WCHAR *q = p; *q; q++) if (*q == L'\\' || *q == L'/') slash = q;
            if (slash && slash - p + 1 < MAX_PATH - 20) { memcpy(out, p, (slash - p + 1) * sizeof(WCHAR)); out[slash - p + 1] = 0; found = 1; }
        }
        LocalFree(argv);
    }
    return found;
}

void twe_plugins_start(void) {
    if (!twe_ini_int(L"Plugins", L"Enabled", 0)) return;
    WCHAR d[MAX_PATH]; _snwprintf(d, MAX_PATH, L"%ls" TWE_PRODUCT_W L"Plugins\\", twe_dir); d[MAX_PATH - 1] = 0;
    int k = twe_plugins_load_dir(d);
    if (twe_ini_int(L"Plugins", L"ModPlugins", 0)) {
        WCHAR m[MAX_PATH];
        if (mod_dir(m)) { WCHAR md[MAX_PATH]; _snwprintf(md, MAX_PATH, L"%ls" TWE_PRODUCT_W L"Plugins\\", m); md[MAX_PATH - 1] = 0; k += twe_plugins_load_dir(md); }
    }
    twe_log("plugins: %d loaded", k);
}

/* DllMain, configuration (TWEngine.ini beside the DLL) and log (TWEngine.log). */
#include "twe.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "MinHook.h"

HMODULE twe_module;
WCHAR   twe_dir[MAX_PATH];
DWORD   twe_main_tid;
char    twe_improvements[256] = "not initialised";
static WCHAR ini_path[MAX_PATH];
static HANDLE log_file = INVALID_HANDLE_VALUE;
static SRWLOCK log_lock = SRWLOCK_INIT;
static INIT_ONCE init_once = INIT_ONCE_STATIC_INIT;

int twe_ini_int(const WCHAR *s, const WCHAR *k, int def) { return (int)GetPrivateProfileIntW(s, k, def, ini_path); }
void twe_ini_str(const WCHAR *s, const WCHAR *k, WCHAR *out, DWORD cap) { GetPrivateProfileStringW(s, k, L"", out, cap, ini_path); }

void twe_log(const char *fmt, ...) {
    if (log_file == INVALID_HANDLE_VALUE) return;
    char buf[1024]; SYSTEMTIME t; GetLocalTime(&t);
    int n = snprintf(buf, sizeof buf, "%02u:%02u:%02u.%03u ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list a; va_start(a, fmt); int m = vsnprintf(buf + n, sizeof buf - n - 2, fmt, a); va_end(a);
    if (m < 0) m = 0;
    n += m; if (n > (int)sizeof buf - 2) n = sizeof buf - 2;
    buf[n++] = '\r'; buf[n++] = '\n';
    DWORD w; AcquireSRWLockExclusive(&log_lock); WriteFile(log_file, buf, n, &w, NULL); ReleaseSRWLockExclusive(&log_lock);
}

static BOOL CALLBACK do_init(PINIT_ONCE o, PVOID p, PVOID *c) {
    (void)o; (void)p; (void)c;
    WCHAR lp[MAX_PATH]; wsprintfW(lp, L"%s" TWE_PRODUCT_W L".log", twe_dir);
    if (twe_ini_int(L"General", L"Log", 1))
        log_file = CreateFileW(lp, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    twe_log(TWE_PRODUCT " %s loaded, main thread %lu", TWE_VERSION, twe_main_tid);
    twe_identify();
    twe_log("exe sha256 file=%s canonical(LAA cleared)=%s kind=%d", twe_exe_sha_file, twe_exe_sha_canon, twe_exe_kind);
    MH_STATUS st = MH_Initialize();
    if (st != MH_OK) twe_log("MinHook init failed: %s", MH_StatusToString(st));
    /* [Engine] Enabled is the master switch (0 = every improvement off, e.g. for a baseline run);
       each improvement also has its own key. What was actually installed goes into twe_improvements
       (logged and written into every profile report). */
    int all = twe_ini_int(L"Engine", L"Enabled", 1);
    int rl = all && twe_ini_int(L"Engine", L"FastRenderLock", 0) ? twe_renderlock_install() : -1;
    int ps = all && twe_ini_int(L"Engine", L"ParticleBucketScan", 0) ? twe_particlescan_install() : -1;
    int pq = all && twe_ini_int(L"Engine", L"PartitionPrefetch", 0) ? twe_partquery_install() : -1;
    int bf = all && twe_ini_int(L"Engine", L"FastBitFlags", 0) ? twe_bitsets_install() : -1;
    int ce = all && twe_ini_int(L"Engine", L"FastConditionEvents", 0) ? twe_condevents_install() : -1;
    int up = all && twe_ini_int(L"Engine", L"UpdatePrefetch", 0) ? twe_updprefetch_install() : -1;
    int ro = all && twe_ini_int(L"Engine", L"RenderOncePerTick", 0) ? twe_renderskip_install() : -1;
    int ph = all && twe_ini_int(L"Engine", L"BroadphasePairHash", 1) ? twe_pairhash_install() : -1;
    int pf = all && twe_ini_int(L"Engine", L"PartitionQueryFast", 1) ? twe_partfast_install() : -1;
    static const char *const state[] = { "off", "failed", "on" };
    int n = snprintf(twe_improvements, sizeof twe_improvements, "Enabled=%d FastRenderLock=%s ParticleBucketScan=%s PartitionPrefetch=%s FastBitFlags=%s FastConditionEvents=%s UpdatePrefetch=%s RenderOncePerTick=%s BroadphasePairHash=%s PartitionQueryFast=%s D3DThread=%d",
             all, state[rl + 1], state[ps + 1], state[pq + 1], state[bf + 1], state[ce + 1], state[up + 1], state[ro + 1], state[ph + 1], state[pf + 1], all ? twe_ini_int(L"Engine", L"D3DThread", 0) : 0);
#ifdef TWE_S_IG_FN
    /* Kane's Wrath only: a guard against a stock use-after-free in AiOrdersManager::issue (on by default). */
    int ig = all && twe_ini_int(L"Engine", L"OrderIssueGuard", 1) ? twe_issueguard_install() : -1;
    if (n > 0 && n < (int)sizeof twe_improvements) snprintf(twe_improvements + n, sizeof twe_improvements - n, " OrderIssueGuard=%s", state[ig + 1]);
#endif
#ifdef TWE_S_RC_FN
    /* Kane's Wrath only: the research clock on buildings that also train units (a command-bar reader fix, on by default). */
    int rc = all && twe_ini_int(L"Engine", L"ResearchClock", 1) ? twe_researchclock_install() : -1;
    n = (int)strlen(twe_improvements);
    if (n > 0 && n < (int)sizeof twe_improvements) snprintf(twe_improvements + n, sizeof twe_improvements - n, " ResearchClock=%s", state[rc + 1]);
#else
    (void)n;
#endif
    {   /* Late-game features that may change the simulation: single-player games only (src/spgate.h). */
        int twe_relcache_install(void);
        int rc2 = all && twe_ini_int(L"Engine", L"RelationCache", 0) ? twe_relcache_install() : -1;
        size_t k = strlen(twe_improvements);
        if (k < sizeof twe_improvements) snprintf(twe_improvements + k, sizeof twe_improvements - k, " RelationCache=%s", state[rc2 + 1]);
    }
    {   /* Single player only (src/spgate.h): how many times longer the computer players wait between special-power
           evaluations; 0 or 1 = off. */
        int aitk = all ? twe_ini_int(L"Engine", L"AISpecialPowerThrottle", 4) : 0;
        int ait = aitk > 1 ? twe_aithrottle_install(aitk) : -1;
        size_t k = strlen(twe_improvements);
        if (k < sizeof twe_improvements) snprintf(twe_improvements + k, sizeof twe_improvements - k, " AISpecialPowerThrottle=%s", state[ait + 1]);
    }
    {   /* Single player only (src/spgate.h): logic frames a player's units share the AoE-buff evaluator's "nothing to
           do" answer; 0 = off. */
        int absf = all ? twe_ini_int(L"Engine", L"AIBuffScanShare", 15) : 0;
        int abs_ = absf > 0 ? twe_aibuffshare_install(absf) : -1;
        size_t k = strlen(twe_improvements);
        if (k < sizeof twe_improvements) snprintf(twe_improvements + k, sizeof twe_improvements - k, " AIBuffScanShare=%s", state[abs_ + 1]);
    }
    twe_log("improvements: %s", twe_improvements);
    /* A diagnostic, not an improvement: independent of the master switch (a baseline run still reports crashes). */
    if (twe_ini_int(L"CrashReport", L"Enabled", 0)) twe_crash_install();
    twe_plugins_start();
    if (twe_ini_int(L"Profiler", L"Enabled", 0)) prof_start();
    return TRUE;
}
void twe_init_once(void) { DWORD e = GetLastError(); InitOnceExecuteOnce(&init_once, do_init, NULL, NULL); SetLastError(e); }

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID r) {
    (void)r;
    if (reason == DLL_PROCESS_ATTACH) {
        twe_module = h; twe_main_tid = GetCurrentThreadId();
        DisableThreadLibraryCalls(h);
        DWORD n = GetModuleFileNameW(h, twe_dir, MAX_PATH);
        if (!n || n >= MAX_PATH) twe_dir[0] = 0;
        else { WCHAR *s = twe_dir + n; while (s > twe_dir && s[-1] != L'\\' && s[-1] != L'/') s--; *s = 0; }
        wsprintfW(ini_path, L"%s" TWE_PRODUCT_W L".ini", twe_dir);
        if (twe_dir[0]) twe_crash_early();   /* crash reports from the very start of the game */
    }
    return TRUE;
}

/* Marker export: lets the installer recognise this DLL among other d3d9.dll files. */
const char *WINAPI TWEngine_Version(void) { return TWE_PRODUCT " " TWE_VERSION; }

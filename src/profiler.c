/* In-process sampling profiler for the engine's main thread.
   A background thread suspends the main thread every IntervalMs, reads EIP and scans the stack for
   return addresses into the engine image, then resumes it. Nothing that takes a lock runs while the
   main thread is suspended. Frame times come from the Present hooks; the logic frame counter is read
   only on known executables. Reports are plain text beside the DLL (TWEngine_profile_*.txt).
   Observation only: it never writes to engine memory. */
#include "twe.h"
#include "proftimers.h"
#include <tlhelp32.h>
#include <psapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint32_t key, count, last; } Slot;
typedef struct { Slot *s; uint32_t mask, used, dropped; } Table;
typedef struct { DWORD tid; uint32_t start; ULONGLONG cpu; } ThreadRec;
typedef struct { uint32_t frames, logic; float work_ms, tick_ms; } Second;

#define MAX_RA 1024
#define MAX_THREADS 256
#define MAX_SECONDS 3600

static HANDLE main_thread; static DWORD main_tid; static NT_TIB *main_tib;
static uintptr_t text_lo, text_hi;
static LONGLONG qpf;
static volatile LONG capturing;
static Table excl, incl, callers;
static uint32_t samples, failed, max_scan_bytes, interval_ms;
static LONGLONG cap_t0, last_present;
static SRWLOCK frame_lock = SRWLOCK_INIT;
static float *frame_ms; static uint32_t nframes, frame_cap, frames_total;
static LONGLONG present_ticks;
static uint32_t logic0; static int logic_ok0;
static uint32_t logic_total; static LONGLONG logic_t0;         /* logic frames since the counter became readable */
/* Frame work (frame interval minus the limiter's wait) and tick cost (the six GameLogic::update phases summed).
   limiter_on / tick_on: the hooks are in (known TW 1.9 code); otherwise work = frame interval and ticks are absent. */
static int limiter_on, tick_on;
static float *work_ms; static uint32_t nwork; static double wait_ms_sum, sec_work_sum; static uint32_t sec_work_n;
static float *tick_ms; static uint32_t nticks, tick_cap; static double sec_tick_sum; static uint32_t sec_tick_n;
extern void (*volatile twe_logic_timer)(int, LONGLONG, LONGLONG, uint32_t, uint32_t);   /* plugins.c */
int twe_logic_hook_install(void);                                                      /* plugins.c */
static ThreadRec th0[MAX_THREADS]; static int nth0;
static ULONGLONG proc_cpu0;
static SIZE_T peak_private, peak_va;
static Second *timeline; static uint32_t nsec; static uint32_t sec_frames0, sec_logic0;
static char device_text[400] = "(no CreateDevice seen)";
static WCHAR report_path[MAX_PATH];
static char *out; static size_t out_len, out_cap;

/* ---------- helpers ---------- */
static void tab_init(Table *t, unsigned bits) {
    t->s = VirtualAlloc(NULL, sizeof(Slot) << bits, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    t->mask = t->s ? (1u << bits) - 1 : 0;
}
static void tab_clear(Table *t) { if (t->s) memset(t->s, 0, sizeof(Slot) * (t->mask + 1)); t->used = t->dropped = 0; }
static void tab_add(Table *t, uint32_t key, uint32_t stamp) {
    if (!t->s || !key) return;
    uint32_t h = (key * 2654435761u) & t->mask;
    for (unsigned i = 0; i < 64; i++) {
        Slot *s = &t->s[(h + i) & t->mask];
        if (s->key == key) { if (s->last != stamp) { s->count++; s->last = stamp; } return; }
        if (!s->key) {
            if (t->used * 10ull >= (t->mask + 1ull) * 9) break;
            s->key = key; s->count = 1; s->last = stamp; t->used++; return;
        }
    }
    t->dropped++;
}
static LONGLONG now(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static ULONGLONG ft(FILETIME f) { return ((ULONGLONG)f.dwHighDateTime << 32) | f.dwLowDateTime; }

/* Is ra a return address, i.e. does a call instruction end right before it? */
static int is_ret(uint32_t ra) {
    const uint8_t *p = (const uint8_t *)(uintptr_t)ra;
    if (p[-5] == 0xE8) { uint32_t t = ra + *(const int32_t *)(p - 4); return t >= text_lo && t < text_hi; }
    if (p[-6] == 0xFF && p[-5] == 0x15) return 1;                                   /* call [abs32] */
    if (p[-2] == 0xFF) { uint8_t m = p[-1];
        if ((m & 0xF8) == 0xD0) return 1;                                            /* call reg */
        if ((m & 0xF8) == 0x10 && (m & 7) != 4 && (m & 7) != 5) return 1; }        /* call [reg] */
    if (p[-3] == 0xFF) { uint8_t m = p[-2];
        if ((m & 0xF8) == 0x50 && (m & 7) != 4) return 1;                           /* call [reg+d8] */
        if (m == 0x14) return 1; }                                                   /* call [sib] */
    if (p[-4] == 0xFF && p[-3] == 0x54) return 1;                                    /* call [sib+d8] */
    if (p[-6] == 0xFF) { uint8_t m = p[-5]; if ((m & 0xF8) == 0x90 && (m & 7) != 4) return 1; } /* call [reg+d32] */
    if (p[-7] == 0xFF && p[-6] == 0x94) return 1;                                    /* call [sib+d32] */
    return 0;
}

static int read_logic(uint32_t *v) {
    if (!twe_addr.the_game_logic) return 0;
    uintptr_t gl = *(volatile uintptr_t *)twe_addr.the_game_logic;
    if (!gl) return 0;
    MEMORY_BASIC_INFORMATION m;
    if (!VirtualQuery((void *)(gl + twe_addr.logic_frame_offset), &m, sizeof m) || m.State != MEM_COMMIT ||
        (m.Protect & (PAGE_GUARD | PAGE_NOACCESS)) || !(m.Protect & (PAGE_READWRITE | PAGE_READONLY | PAGE_EXECUTE_READWRITE | PAGE_WRITECOPY)))
        return 0;
    *v = *(volatile uint32_t *)(gl + twe_addr.logic_frame_offset);
    return 1;
}

typedef LONG (WINAPI *NtQIT)(HANDLE, int, void *, ULONG, ULONG *);
static int snapshot_threads(ThreadRec *r, int cap) {
    static NtQIT q; if (!q) q = (NtQIT)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread");
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0); if (s == INVALID_HANDLE_VALUE) return 0;
    THREADENTRY32 te; te.dwSize = sizeof te; DWORD pid = GetCurrentProcessId(); int n = 0;
    if (Thread32First(s, &te)) do {
        if (te.th32OwnerProcessID != pid || n >= cap) continue;
        HANDLE h = OpenThread(THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID); if (!h) continue;
        FILETIME a, b, k, u; r[n].tid = te.th32ThreadID; r[n].start = 0; r[n].cpu = 0;
        if (GetThreadTimes(h, &a, &b, &k, &u)) r[n].cpu = ft(k) + ft(u);
        if (q) { void *st = NULL; if (q(h, 9, &st, sizeof st, NULL) >= 0) r[n].start = (uint32_t)(uintptr_t)st; }
        CloseHandle(h); n++;
    } while (Thread32Next(s, &te));
    CloseHandle(s); return n;
}
static ULONGLONG process_cpu(void) { FILETIME a, b, k, u; return GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u) ? ft(k) + ft(u) : 0; }

static void mod_name(uint32_t addr, char *buf, size_t cap, uint32_t *base) {
    HMODULE m = NULL; WCHAR w[MAX_PATH];
    *base = 0; snprintf(buf, cap, "?");
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)(uintptr_t)addr, &m) || !m) return;
    DWORD n = GetModuleFileNameW(m, w, MAX_PATH); if (!n || n >= MAX_PATH) return;
    WCHAR *s = w + n; while (s > w && s[-1] != L'\\') s--;
    WideCharToMultiByte(CP_UTF8, 0, s, -1, buf, (int)cap, NULL, NULL);
    *base = (uint32_t)(uintptr_t)m;
}

static void sample_memory(void) {
    PROCESS_MEMORY_COUNTERS_EX pm; MEMORYSTATUSEX ms; ms.dwLength = sizeof ms;
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&pm, sizeof pm) && pm.PrivateUsage > peak_private) peak_private = pm.PrivateUsage;
    if (GlobalMemoryStatusEx(&ms)) { SIZE_T va = (SIZE_T)(ms.ullTotalVirtual - ms.ullAvailVirtual); if (va > peak_va) peak_va = va; }
}

/* ---------- capture ---------- */
static void take_sample(void) {
    uint32_t ras[MAX_RA]; unsigned n = 0; uint32_t eip = 0;
    if (SuspendThread(main_thread) == (DWORD)-1) { failed++; return; }
    CONTEXT c; memset(&c, 0, sizeof c); c.ContextFlags = CONTEXT_CONTROL;
    if (GetThreadContext(main_thread, &c)) {
        eip = c.Eip;
        uintptr_t lo = (uintptr_t)main_tib->StackLimit, hi = (uintptr_t)main_tib->StackBase, sp = c.Esp;
        if (sp >= lo && sp < hi && !(sp & 3)) {
            uintptr_t end = hi - sp > max_scan_bytes ? sp + max_scan_bytes : hi;
            for (const uint32_t *p = (const uint32_t *)sp; (uintptr_t)p < end && n < MAX_RA; p++) {
                uint32_t v = *p;
                if (v >= text_lo + 8 && v < text_hi && is_ret(v)) ras[n++] = v;
            }
        }
    }
    ResumeThread(main_thread);
    if (!eip) { failed++; return; }
    uint32_t stamp = ++samples;
    tab_add(&excl, eip, stamp);
    for (unsigned i = 0; i < n; i++) tab_add(&incl, ras[i], stamp);
    if ((eip < text_lo || eip >= text_hi) && n) tab_add(&callers, ras[0], stamp);
}

/* Counters of the engine improvements (cumulative, main thread; read without locking, as statistics). */
enum { NCTR = 15 };
static const char *const ctr_name[NCTR] = { "partition_nodes", "partition_lists", "condevent_scans", "condevent_entries", "condevent_fired",
                                             "particle_fills", "particle_index_builds", "renderonce_ticks", "renderonce_normal_ticks",
                                             "d3d_queued_calls", "d3d_drains_waited", "d3d_renamed_locks",
                                             "relcache_hits", "relcache_misses", "relcache_passthrough" };
void twe_relcache_stats(unsigned long long *hit, unsigned long long *miss, unsigned long long *pass);   /* relcache.c */
static unsigned long long ctr0[NCTR], d3d0[119], res0[13 * 24], fio0[TWE_FIO_NCTR];
static void counters(unsigned long long c[NCTR]) {
    twe_partquery_stats(&c[0], &c[1]); twe_condevents_stats(&c[2], &c[3], &c[4]);
    twe_particlescan_stats(&c[5], &c[6]); twe_renderskip_stats(&c[7], &c[8]);
    d3dthread_stats(&c[9], &c[10], &c[11]);
    twe_relcache_stats(&c[12], &c[13], &c[14]);
}

static void capture_start(void) {
    tab_clear(&excl); tab_clear(&incl); tab_clear(&callers);
    samples = failed = 0;
    AcquireSRWLockExclusive(&frame_lock); nframes = 0; frames_total = 0; present_ticks = 0; last_present = 0;
    nwork = 0; wait_ms_sum = 0; sec_work_sum = 0; sec_work_n = 0; nticks = 0; sec_tick_sum = 0; sec_tick_n = 0; pt_reset();
    ReleaseSRWLockExclusive(&frame_lock);
    logic_ok0 = read_logic(&logic0); logic_total = 0; logic_t0 = now();
    nth0 = snapshot_threads(th0, MAX_THREADS); proc_cpu0 = process_cpu();
    peak_private = peak_va = 0; sample_memory();
    nsec = 0; sec_frames0 = 0; sec_logic0 = logic0;
    counters(ctr0);
    twe_fileio_snapshot(fio0);
    { const char *const *nm; const unsigned long long *cnt; int n = d3dthread_census(&nm, &cnt); for (int k = 0; k < n && k < 119; k++) d3d0[k] = cnt[k]; }
    { const char *const *const *rn; const unsigned *ns; const unsigned long long *rc; int nk = d3dthread_res_census(&rn, &ns, &rc); for (int k = 0; k < nk * 24 && k < 13 * 24; k++) res0[k] = rc[k]; }
    SYSTEMTIME t; GetLocalTime(&t);
    wsprintfW(report_path, L"%s" TWE_PRODUCT_W L"_profile_%04u%02u%02u_%02u%02u%02u.txt", twe_dir, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    cap_t0 = now();
    InterlockedExchange(&capturing, 1);
    twe_log("profiler: capture started");
    MessageBeep(MB_ICONASTERISK);
}

static void emit(const char *fmt, ...) {
    if (!out) return;
    va_list a; va_start(a, fmt);
    int n = vsnprintf(out + out_len, out_cap - out_len, fmt, a); va_end(a);
    if (n > 0) out_len += (size_t)n < out_cap - out_len ? (size_t)n : out_cap - out_len - 1;
}
static int by_count(const void *a, const void *b) { const Slot *x = a, *y = b; return x->count < y->count ? 1 : x->count > y->count ? -1 : 0; }
static int by_float(const void *a, const void *b) { float x = *(const float *)a, y = *(const float *)b; return x < y ? -1 : x > y; }
static Slot *sorted(const Table *t, uint32_t *n) {
    Slot *v = malloc(sizeof(Slot) * (t->used + 1)); *n = 0; if (!v) return NULL;
    for (uint32_t i = 0; i <= t->mask; i++) if (t->s[i].key) v[(*n)++] = t->s[i];
    qsort(v, *n, sizeof *v, by_count); return v;
}
static double pct(uint32_t c) { return samples ? 100.0 * c / samples : 0; }

static void write_report(int final) {
    if (!out) { out_cap = 8 << 20; out = VirtualAlloc(NULL, out_cap, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); if (!out) return; }
    out_len = 0;
    double secs = (double)(now() - cap_t0) / qpf; if (secs <= 0) secs = 1e-9;
    emit("# " TWE_PRODUCT " profile report\nversion=%s\nexe_kind=%d\nexe_sha256_canonical=%s\nexe_sha256_file=%s\nfinal=%d\n",
         TWE_VERSION, twe_exe_kind, twe_exe_sha_canon, twe_exe_sha_file, final);
    emit("text=%08x-%08x\ncapture_seconds=%.2f\nsamples=%u\nsamples_failed=%u\ninterval_ms=%u\nsample_rate_hz=%.1f\ndropped=%u/%u/%u\n",
         (unsigned)text_lo, (unsigned)text_hi, secs, samples, failed, interval_ms, samples / secs, excl.dropped, incl.dropped, callers.dropped);
    /* frames */
    AcquireSRWLockExclusive(&frame_lock);
    uint32_t nf = nframes, ft_total = frames_total; LONGLONG pt = present_ticks;
    float *fm = nf ? malloc(sizeof(float) * nf) : NULL; if (fm) memcpy(fm, frame_ms, sizeof(float) * nf);
    ReleaseSRWLockExclusive(&frame_lock);
    emit("frames=%u\nfps_avg=%.2f\n", ft_total, ft_total / secs);
    if (fm) {
        qsort(fm, nf, sizeof *fm, by_float); double sum = 0; for (uint32_t i = 0; i < nf; i++) sum += fm[i];
        emit("frame_ms_mean=%.2f\nframe_ms_p50=%.2f\nframe_ms_p90=%.2f\nframe_ms_p99=%.2f\nframe_ms_max=%.2f\n",
             sum / nf, fm[nf / 2], fm[(uint32_t)(nf * 0.9)], fm[(uint32_t)(nf * 0.99)], fm[nf - 1]);
        free(fm);
    }
    emit("present_ms_avg=%.3f\npresent_share_pct=%.2f\n", ft_total ? 1000.0 * pt / qpf / ft_total : 0, 100.0 * pt / qpf / secs);
    {   /* how hard the engine works per frame, whatever the frame cap: work = frame interval - limiter wait */
        AcquireSRWLockExclusive(&frame_lock);
        uint32_t nw = nwork; double ws = wait_ms_sum; float *wm = nw ? malloc(sizeof(float) * nw) : NULL; if (wm) memcpy(wm, work_ms, sizeof(float) * nw);
        uint32_t nt = nticks; float *tm = nt ? malloc(sizeof(float) * nt) : NULL; if (tm) memcpy(tm, tick_ms, sizeof(float) * nt);
        ReleaseSRWLockExclusive(&frame_lock);
        emit("limiter_hook=%s\n", limiter_on ? "on" : "off (frame interval counted as work)");
        if (wm) {
            qsort(wm, nw, sizeof *wm, by_float); double sum = 0; for (uint32_t i = 0; i < nw; i++) sum += wm[i];
            double mean = sum / nw;
            emit("work_ms_mean=%.3f\nwork_ms_p50=%.3f\nwork_ms_p95=%.3f\nwork_ms_p99=%.3f\nwork_ms_max=%.3f\nlimiter_wait_ms_mean=%.3f\npotential_fps=%.1f\n",
                 mean, wm[nw / 2], wm[(uint32_t)(nw * 0.95)], wm[(uint32_t)(nw * 0.99)], wm[nw - 1], ws / nw, mean > 0 ? 1000.0 / mean : 0.0);
            free(wm);
        } else emit("work_ms=unavailable\n");
        emit("tick_hook=%s\n", tick_on ? "on" : "off");
        if (tm) {
            qsort(tm, nt, sizeof *tm, by_float); double sum = 0; for (uint32_t i = 0; i < nt; i++) sum += tm[i];
            emit("ticks=%u\ntick_ms_mean=%.3f\ntick_ms_p50=%.3f\ntick_ms_p95=%.3f\ntick_ms_p99=%.3f\ntick_ms_max=%.3f\ntick_budget_ms=66.7\n",
                 nt, sum / nt, tm[nt / 2], tm[(uint32_t)(nt * 0.95)], tm[(uint32_t)(nt * 0.99)], tm[nt - 1]);
            free(tm);
        } else emit("ticks=0\ntick_ms=unavailable\n");
    }
    {   /* counted per second (sampler thread); the counter may become readable after the capture starts (a capture
           started at load) and restarts at 0 with every new match */
        double ls = (double)(now() - logic_t0) / qpf;
        if (logic_ok0) emit("logic_frames=%u\nlogic_fps=%.2f\n", logic_total, ls > 0 ? logic_total / ls : 0.0);
        else emit("logic_frames=unavailable\n");
    }
    emit("cpu_process_pct_of_one_core=%.1f\n", (process_cpu() - proc_cpu0) / 1e5 / secs);
    sample_memory();
    emit("mem_private_peak_mb=%.1f\nva_used_peak_mb=%.1f\n", peak_private / 1048576.0, peak_va / 1048576.0);
    emit("device=%s\n", device_text);
    {   /* which improvements and which renderer this capture ran with (runs label themselves) */
        WCHAR chain[MAX_PATH] = L""; twe_ini_str(L"D3D9", L"Chain", chain, MAX_PATH);
        emit("improvements=%s\nrenderer=%s\nchain=%ls\n", twe_improvements,
             GetModuleHandleA("d3d9on12.dll") ? "Direct3D 12 (D3D9On12)" : GetModuleHandleA("dxgi.dll") && GetModuleHandleA("vulkan-1.dll") ? "Vulkan (DXVK)" : "Direct3D 9",
             chain[0] ? chain : L"-");
    }
    {   /* how much work each improvement saw during the capture (0 when it is off) */
        unsigned long long c[NCTR]; counters(c);
        emit("[engine_counters] name count per_second%s\n", "");
        for (int k = 0; k < NCTR; k++) emit("%s %llu %.1f\n", ctr_name[k], c[k] - ctr0[k], (double)(c[k] - ctr0[k]) / secs);
    }
    {   /* file I/O through the game's imports (only with [Profiler] FileIO=1) */
        unsigned long long c[TWE_FIO_NCTR]; int na = twe_fileio_snapshot(c);
        if (na) {
            static const char *const th[2] = { "main", "other" };
            emit("[file_io] api thread calls bytes ms us_per_call share_of_capture_pct\n");
            for (int a = 0; a < na; a++) for (int t = 0; t < 2; t++) {
                int k = a * 6 + t * 3;
                unsigned long long n = c[k] - fio0[k], b = c[k + 1] - fio0[k + 1], tk = c[k + 2] - fio0[k + 2];
                if (!n) continue;
                double ms = 1000.0 * tk / qpf;
                emit("%s %s %llu %llu %.1f %.2f %.2f\n", twe_fileio_name(a), th[t], n, b, ms, 1000.0 * ms / n, ms / 10.0 / secs);
            }
            static const char *const bk[TWE_FIO_NHIST] = { "<=64", "<=512", "<=4K", "<=64K", "<=1M", ">1M" };
            emit("[file_read_sizes] bucket main other (ReadFile + fread calls)\n");
            for (int i = 0; i < TWE_FIO_NHIST; i++) {
                int k0 = na * 6 + i, k1 = na * 6 + TWE_FIO_NHIST + i;
                emit("%s %llu %llu\n", bk[i], c[k0] - fio0[k0], c[k1] - fio0[k1]);
            }
        }
    }
    {   /* Direct3D call census (only with [Engine] D3DThread=1) */
        const char *const *nm; const unsigned long long *cnt; int n = d3dthread_census(&nm, &cnt);
        if (n) {
            emit("[d3d_calls] method count per_frame%s\n", "");
            for (int k = 0; k < n && k < 119; k++) if (cnt[k] != d3d0[k])
                emit("%s %llu %.2f\n", nm[k], cnt[k] - d3d0[k], ft_total ? (double)(cnt[k] - d3d0[k]) / ft_total : 0.0);
        }
    }
    {   /* resource method census (only with [Engine] D3DThread=1) */
        const char *const *const *rn; const unsigned *ns; const unsigned long long *rc; int nk = d3dthread_res_census(&rn, &ns, &rc);
        if (nk) {
            emit("[d3d_res_calls] method count per_frame\n");
            for (int k = 0; k < nk && k < 13; k++) for (unsigned i = 0; i < ns[k] && i < 24; i++) {
                unsigned long long d = rc[k * 24 + i] - res0[k * 24 + i];
                if (d) emit("%s %llu %.2f\n", rn[k][i], d, ft_total ? (double)d / ft_total : 0.0);
            }
        }
    }
    /* threads */
    static ThreadRec th1[MAX_THREADS]; int nth1 = snapshot_threads(th1, MAX_THREADS);
    emit("[threads] tid cpu_pct_of_one_core start_module+offset%s\n", "");
    for (int i = 0; i < nth1; i++) {
        ULONGLONG c0 = 0; for (int j = 0; j < nth0; j++) if (th0[j].tid == th1[i].tid) { c0 = th0[j].cpu; break; }
        double p = (th1[i].cpu - c0) / 1e5 / secs; char mn[96]; uint32_t mb; mod_name(th1[i].start, mn, sizeof mn, &mb);
        emit("%lu %.1f %s+0x%x%s\n", th1[i].tid, p, mn, th1[i].start - mb, th1[i].tid == main_tid ? " MAIN" : "");
    }
    /* modules + exclusive */
    uint32_t n; Slot *v = sorted(&excl, &n);
    if (v) {
        struct { uint32_t base; uint32_t count; char name[96]; } mods[64]; int nm = 0;
        for (uint32_t i = 0; i < n; i++) {
            char mn[96]; uint32_t mb; mod_name(v[i].key, mn, sizeof mn, &mb); int k;
            for (k = 0; k < nm; k++) if (mods[k].base == mb) break;
            if (k == nm && nm < 64) { mods[nm].base = mb; mods[nm].count = 0; memcpy(mods[nm].name, mn, sizeof mn); nm++; }
            if (k < nm) mods[k].count += v[i].count;
        }
        emit("[modules] samples pct name\n");
        for (int k = 0; k < nm; k++) emit("%u %.2f %s\n", mods[k].count, pct(mods[k].count), mods[k].name);
        emit("[exclusive] va samples pct (top 500)\n");
        for (uint32_t i = 0; i < n && i < 500; i++) {
            if (v[i].key >= text_lo && v[i].key < text_hi) emit("%08x %u %.3f\n", v[i].key, v[i].count, pct(v[i].count));
            else { char mn[96]; uint32_t mb; mod_name(v[i].key, mn, sizeof mn, &mb); emit("%08x %u %.3f %s+0x%x\n", v[i].key, v[i].count, pct(v[i].count), mn, v[i].key - mb); }
        }
        free(v);
    }
    v = sorted(&incl, &n);
    if (v) { emit("[inclusive] return_va samples pct (top 1500)\n"); for (uint32_t i = 0; i < n && i < 1500; i++) emit("%08x %u %.3f\n", v[i].key, v[i].count, pct(v[i].count)); free(v); }
    v = sorted(&callers, &n);
    if (v) { emit("[external_callers] return_va samples pct (top 300)\n"); for (uint32_t i = 0; i < n && i < 300; i++) emit("%08x %u %.3f\n", v[i].key, v[i].count, pct(v[i].count)); free(v); }
    emit("[timeline] second frames logic_frames work_ms tick_ms\n");
    for (uint32_t i = 0; i < nsec; i++) emit("%u %u %u %.2f %.2f\n", i + 1, timeline[i].frames, timeline[i].logic, timeline[i].work_ms, timeline[i].tick_ms);
    emit("# end\n");
    HANDLE f = CreateFileW(report_path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(f, out, (DWORD)out_len, &w, NULL); CloseHandle(f); }
    twe_log("profiler: report written (%u samples, final=%d)", samples, final);
}

static void capture_stop(void) {
    InterlockedExchange(&capturing, 0);
    write_report(1);
    MessageBeep(MB_OK);
}

void prof_present(LONGLONG b, LONGLONG e) {
    LONGLONG wait = pt_take_wait();      /* always taken, so a capture starts with this frame's wait only */
    if (!capturing) return;
    AcquireSRWLockExclusive(&frame_lock);
    if (last_present) {
        double interval = (b - last_present) * 1000.0 / qpf, w = wait * 1000.0 / qpf, wk = interval - w;
        if (wk < 0) wk = 0;
        if (nframes < frame_cap && frame_ms) frame_ms[nframes++] = (float)interval;
        if (nwork < frame_cap && work_ms) work_ms[nwork++] = (float)wk;
        wait_ms_sum += w; sec_work_sum += wk; sec_work_n++;
    }
    last_present = b; frames_total++; present_ticks += e - b;
    ReleaseSRWLockExclusive(&frame_lock);
}
void prof_note_device(const char *t) { lstrcpynA(device_text, t, sizeof device_text); }

static DWORD WINAPI sampler(void *arg) {
    (void)arg;
    int capture_secs = twe_ini_int(L"Profiler", L"CaptureSeconds", 180);
    int report_secs = twe_ini_int(L"Profiler", L"ReportSeconds", 30);
    int hotkey = twe_ini_int(L"Profiler", L"HotkeyVK", VK_SCROLL);
    timeBeginPeriod(1);
    if (twe_ini_int(L"Profiler", L"StartOnLoad", 0)) capture_start();
    int was_down = (GetAsyncKeyState(hotkey) & 0x8000) != 0;
    LONGLONG last_report = now(), last_mem = 0, last_sec = now();
    for (;;) {
        Sleep(interval_ms);
        int down = (GetAsyncKeyState(hotkey) & 0x8000) != 0;
        if (down && !was_down) { if (capturing) capture_stop(); else { capture_start(); last_report = last_sec = now(); } }
        was_down = down;
        if (!capturing) continue;
        take_sample();
        LONGLONG t = now();
        if (t - last_mem > qpf / 10) { sample_memory(); last_mem = t; }
        {   LONGLONG tk[256]; unsigned k = pt_take_ticks(tk, 256);
            if (k) {
                AcquireSRWLockExclusive(&frame_lock);
                for (unsigned i = 0; i < k; i++) { float ms = (float)(tk[i] * 1000.0 / qpf); if (nticks < tick_cap && tick_ms) tick_ms[nticks++] = ms; sec_tick_sum += ms; sec_tick_n++; }
                ReleaseSRWLockExclusive(&frame_lock);
            }
        }
        if (t - last_sec >= qpf) {
            uint32_t lf = 0, dl = 0;
            if (read_logic(&lf)) {
                if (!logic_ok0) { logic_ok0 = 1; logic0 = sec_logic0 = lf; logic_t0 = t; }   /* became readable now */
                dl = lf >= sec_logic0 ? lf - sec_logic0 : lf;                                /* new match: restarted at 0 */
                sec_logic0 = lf; logic_total += dl;
            }
            uint32_t fr = frames_total;
            AcquireSRWLockExclusive(&frame_lock);
            float wm = sec_work_n ? (float)(sec_work_sum / sec_work_n) : 0, tm = sec_tick_n ? (float)(sec_tick_sum / sec_tick_n) : 0;
            sec_work_sum = 0; sec_work_n = 0; sec_tick_sum = 0; sec_tick_n = 0;
            ReleaseSRWLockExclusive(&frame_lock);
            if (nsec < MAX_SECONDS && timeline) {
                timeline[nsec].frames = fr - sec_frames0; timeline[nsec].logic = dl; timeline[nsec].work_ms = wm; timeline[nsec].tick_ms = tm; nsec++;
            }
            sec_frames0 = fr; last_sec += qpf;
        }
        if (capture_secs > 0 && t - cap_t0 >= (LONGLONG)capture_secs * qpf) { capture_stop(); continue; }
        if (report_secs > 0 && t - last_report >= (LONGLONG)report_secs * qpf) { write_report(0); last_report = t; }
    }
    return 0;
}

/* The two timer hooks, Tiberium Wars only (TWE_S_FL_SITE is in the TW sites headers), on the known code layout and
   the limiter's bytes (relinked fields masked; its import slot must hold Sleep): independent of [Engine] Enabled,
   since baseline runs need them too. */
static void prof_install_timers(void) {
#ifdef TWE_S_FL_SITE
    if (twe_exe_kind != TWE_EXE_GAME || !twe_ini_int(L"Profiler", L"Timers", 1)) { twe_log("profiler: timers off (%s)", twe_exe_kind != TWE_EXE_GAME ? "unknown exe" : "[Profiler] Timers=0"); return; }
    uint8_t *site = (uint8_t *)TWE_S_FL_SITE; DWORD old; void **slot = NULL;
    void *sleep_fn = (void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "Sleep");
    if (pt_limiter_match(site) && sleep_fn && **(void ***)(site + 4) == sleep_fn &&
        VirtualProtect(site, PT_LIMITER_LEN, PAGE_EXECUTE_READWRITE, &old)) {
        limiter_on = pt_limiter_patch(site, (void *)pt_sleep_wrapper, &slot);
        VirtualProtect(site, PT_LIMITER_LEN, old, &old);
        FlushInstructionCache(GetCurrentProcess(), site, PT_LIMITER_LEN);
        if (limiter_on) pt_set_sleep_slot(slot);
    }
    twe_log("profiler: frame-limiter timer %s", limiter_on ? "installed" : "refused (code differs)");
    twe_logic_timer = pt_logic_call;
    tick_on = twe_logic_hook_install();
    if (!tick_on) twe_logic_timer = NULL;
    twe_log("profiler: tick timer %s", tick_on ? "installed" : "refused");
#endif
}

void prof_start(void) {
    LARGE_INTEGER f; QueryPerformanceFrequency(&f); qpf = f.QuadPart;
    main_tid = GetCurrentThreadId();               /* called on the thread that creates Direct3D: the main thread */
    main_tib = (NT_TIB *)NtCurrentTeb();
    main_thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, main_tid);
    const uint8_t *img = (const uint8_t *)GetModuleHandleW(NULL);
    const IMAGE_NT_HEADERS32 *nt = (const void *)(img + ((const IMAGE_DOS_HEADER *)img)->e_lfanew);
    const IMAGE_SECTION_HEADER *sh = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; i++)
        if (!memcmp(sh[i].Name, ".text", 5)) { text_lo = (uintptr_t)img + sh[i].VirtualAddress; text_hi = text_lo + sh[i].Misc.VirtualSize; }
    interval_ms = (uint32_t)twe_ini_int(L"Profiler", L"IntervalMs", 1); if (interval_ms < 1) interval_ms = 1; if (interval_ms > 100) interval_ms = 100;
    max_scan_bytes = (uint32_t)twe_ini_int(L"Profiler", L"MaxStackScanKB", 256) * 1024u; if (max_scan_bytes < 4096) max_scan_bytes = 4096;
    tab_init(&excl, 17); tab_init(&incl, 17); tab_init(&callers, 14);
    frame_cap = 1u << 20; frame_ms = VirtualAlloc(NULL, frame_cap * sizeof(float), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    timeline = VirtualAlloc(NULL, MAX_SECONDS * sizeof(Second), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    work_ms = VirtualAlloc(NULL, frame_cap * sizeof(float), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    tick_cap = 1u << 18; tick_ms = VirtualAlloc(NULL, tick_cap * sizeof(float), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!main_thread || !text_lo || !excl.s || !incl.s || !callers.s) { twe_log("profiler: setup failed"); return; }
    if (twe_ini_int(L"Profiler", L"FileIO", 0)) twe_fileio_install();
    prof_install_timers();
    HANDLE t = CreateThread(NULL, 0, sampler, NULL, 0, NULL);
    if (t) { SetThreadPriority(t, THREAD_PRIORITY_TIME_CRITICAL); CloseHandle(t); }
    twe_log("profiler: armed (main thread %lu, text %08x-%08x, interval %u ms); press the hotkey to start/stop a capture",
            main_tid, (unsigned)text_lo, (unsigned)text_hi, interval_ms);
}

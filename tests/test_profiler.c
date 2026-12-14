/* Headless test of build\d3d9.dll (TWEngine): SHA-256 vectors, export forwarding, Direct3D device
   creation through the proxy, Present timing, and the sampling profiler's attribution (the hottest
   sampled address must be inside burn_inner, and burn_outer must appear as an inclusive caller).
   Run from build\: test_profiler.exe  (it creates build\test_run\ with its own TWEngine.ini). */
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include "twe.h"
#include "proftimers.h"

static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static volatile double sink;
__attribute__((noinline)) void burn_inner(int n) { double x = sink; for (int i = 0; i < n; i++) x = x * 1.0000001 + 0.5; sink = x; }
__attribute__((noinline)) void burn_outer(DWORD ms) { DWORD t = GetTickCount(); while (GetTickCount() - t < ms) burn_inner(20000); }

static void sha_vectors(void) {
    struct { const char *in; const char *hex; } v[] = {
        { "", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855" },
        { "abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" },
        { "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1" },
    };
    uint8_t h[32]; char hex[65];
    for (unsigned i = 0; i < 3; i++) { twe_sha256(v[i].in, strlen(v[i].in), h); twe_hex(h, 32, hex); CHECK(!strcmp(hex, v[i].hex), "sha256 vector %u", i); }
    static char m[1000000]; memset(m, 'a', sizeof m); twe_sha256(m, sizeof m, h); twe_hex(h, 32, hex);
    CHECK(!strcmp(hex, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"), "sha256 million a");
}

/* The engine timers' core (src/proftimers.c, linked into this test as well as the DLL). */
static LONGLONG qpc_now(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static void timers(void) {
    LARGE_INTEGER f; QueryPerformanceFrequency(&f); double ms = 1000.0 / f.QuadPart;
    /* limiter patch: exact bytes only; call [Sleep] becomes call rel32 <wrapper>; nop; the import slot is reported */
    uint8_t buf[PT_LIMITER_LEN + 4]; memcpy(buf, pt_limiter_bytes, PT_LIMITER_LEN);
    void **slot = NULL; int ok = pt_limiter_patch(buf, (void *)pt_sleep_wrapper, &slot);
    int32_t rel; memcpy(&rel, buf + 3, 4);
    CHECK(ok && buf[0] == 0x6a && buf[2] == 0xe8 && buf[7] == 0x90 && (uintptr_t)buf + 7 + rel == (uintptr_t)pt_sleep_wrapper &&
          (uintptr_t)slot == 0xA2820C && !memcmp(buf + 8, pt_limiter_bytes + 8, PT_LIMITER_LEN - 8), "limiter site patched to call the wrapper (Sleep slot %p)", (void *)slot);
    memcpy(buf, pt_limiter_bytes, PT_LIMITER_LEN); buf[24] = 0x73;
    CHECK(!pt_limiter_patch(buf, (void *)pt_sleep_wrapper, NULL) && buf[2] == 0xff, "limiter patch refused when one byte differs");
    /* the same code relinked (TW 1.10: Sleep slot, timer call and the global moved) is still recognised */
    static const uint8_t relinked[PT_LIMITER_LEN] = { 0x6a, 0x00, 0xff, 0x15, 0x74, 0xd1, 0xa2, 0x00, 0xe8, 0x8a, 0xba, 0x00, 0x00, 0x8b, 0xd8,
                                                    0x2b, 0x05, 0x78, 0x34, 0xbf, 0x00, 0x3b, 0xc7, 0x72, 0xe7 };
    memcpy(buf, relinked, PT_LIMITER_LEN); slot = NULL;
    CHECK(pt_limiter_patch(buf, (void *)pt_sleep_wrapper, &slot) && (uintptr_t)slot == 0xA2D174 && buf[2] == 0xe8, "limiter patch accepts the relinked 1.10 code (Sleep slot %p)", (void *)slot);
    /* limiter wait: a 20 ms Sleep(0) spin through the wrapper is measured as ~20 ms; nothing is counted twice */
    pt_reset(); pt_take_wait();
    LONGLONG a = qpc_now(); while ((qpc_now() - a) * ms < 20) pt_sleep_wrapper(0); LONGLONG b = qpc_now();
    double w = pt_take_wait() * ms, spin = (b - a) * ms;
    CHECK(w > spin * 0.95 && w <= spin + 0.01, "limiter wait %.3f ms of a %.3f ms Sleep(0) spin", w, spin);
    CHECK(pt_take_wait() == 0, "no wait after the frame without limiter calls");
    Sleep(5); pt_sleep_wrapper(0); double w2 = pt_take_wait() * ms;
    CHECK(w2 < 2, "the time before a frame's first Sleep is not wait (%.3f ms)", w2);
    /* ticks: six phase calls summed; groups close at the next phase 1; a paused group (counter unchanged) and a
       group joined mid-tick are not counted */
    pt_reset(); LONGLONG tk[8];
    pt_logic_call(4, 0, 500, 7, 7);                                 /* joined mid-tick: ignored */
    for (int ph = 1; ph <= 6; ph++) pt_logic_call(ph, 0, 1000 * ph, ph == 1 ? 7 : 8, 8);   /* tick: 21000 */
    for (int ph = 1; ph <= 6; ph++) pt_logic_call(ph, 0, 100, 8, 8);                       /* paused: not a tick */
    for (int ph = 1; ph <= 6; ph++) pt_logic_call(ph, 0, 10, ph == 1 ? 8 : 9, 9);          /* tick: 60 */
    pt_logic_call(1, 0, 1, 9, 10);                                  /* closes the last group */
    unsigned n = pt_take_ticks(tk, 8);
    CHECK(n == 2 && tk[0] == 21000 && tk[1] == 60, "tick groups: %u (%lld, %lld)", n, n > 0 ? tk[0] : -1, n > 1 ? tk[1] : -1);
    CHECK(pt_take_ticks(tk, 8) == 0, "ticks are taken once");
}

static char *read_file(const WCHAR *p) {
    HANDLE f = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    DWORD n = GetFileSize(f, NULL), got = 0; char *b = malloc(n + 1);
    if (b && ReadFile(f, b, n, &got, NULL)) b[got] = 0; else { free(b); b = NULL; }
    CloseHandle(f); return b;
}
static long field(const char *rep, const char *key) { const char *p = strstr(rep, key); return p ? atol(p + strlen(key)) : -1; }

int main(void) {
    sha_vectors();
    timers();
    WCHAR exe[MAX_PATH], dir[MAX_PATH], run[MAX_PATH], dll[MAX_PATH], ini[MAX_PATH], pat[MAX_PATH];
    GetModuleFileNameW(NULL, exe, MAX_PATH); lstrcpyW(dir, exe); *wcsrchr(dir, L'\\') = 0;
    wsprintfW(run, L"%s\\test_run", dir); CreateDirectoryW(run, NULL);
    wsprintfW(pat, L"%s\\" TWE_PRODUCT_W L"_profile_*.txt", run);
    WIN32_FIND_DATAW fd; HANDLE fh = FindFirstFileW(pat, &fd);
    if (fh != INVALID_HANDLE_VALUE) { do { WCHAR p[MAX_PATH]; wsprintfW(p, L"%s\\%s", run, fd.cFileName); DeleteFileW(p); } while (FindNextFileW(fh, &fd)); FindClose(fh); }
    WCHAR src[MAX_PATH]; wsprintfW(src, L"%s\\d3d9.dll", dir); wsprintfW(dll, L"%s\\d3d9.dll", run);
    CHECK(CopyFileW(src, dll, FALSE), "copy proxy to test_run");
    wsprintfW(ini, L"%s\\" TWE_PRODUCT_W L".ini", run);
    /* Optional: TWE_TEST_CHAIN=<path to another d3d9.dll> tests chaining (for example DXVK). */
    char chain_src[MAX_PATH]; DWORD cl = GetEnvironmentVariableA("TWE_TEST_CHAIN", chain_src, MAX_PATH);
    int chained = cl > 0 && cl < MAX_PATH;
    WCHAR chain_dst[MAX_PATH]; wsprintfW(chain_dst, L"%s\\d3d9_chain_test.dll", run); DeleteFileW(chain_dst);
    if (chained) { WCHAR cs[MAX_PATH]; MultiByteToWideChar(CP_ACP, 0, chain_src, -1, cs, MAX_PATH); CHECK(CopyFileW(cs, chain_dst, FALSE), "copy chained d3d9 %s", chain_src); }
    char cfg[512];
    snprintf(cfg, sizeof cfg, "[Profiler]\r\nEnabled=1\r\nStartOnLoad=1\r\nCaptureSeconds=3\r\nReportSeconds=0\r\nIntervalMs=1\r\nHotkeyVK=7\r\nFileIO=1\r\n[CrashReport]\r\nEnabled=1\r\nMiniDump=0\r\n[D3D9]\r\nChain=%s\r\n",
             chained ? "d3d9_chain_test.dll" : "");
    HANDLE f = CreateFileW(ini, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); DWORD w; WriteFile(f, cfg, (DWORD)strlen(cfg), &w, NULL); CloseHandle(f);

    HMODULE m = LoadLibraryW(dll);
    CHECK(m != NULL, "load proxy");
    if (!m) return 1;
    typedef DWORD (WINAPI *GetStatusFn)(void); typedef int (WINAPI *BeginFn)(D3DCOLOR, LPCWSTR); typedef int (WINAPI *EndFn)(void);
    GetStatusFn gs = (GetStatusFn)(void *)GetProcAddress(m, "D3DPERF_GetStatus");
    BeginFn be = (BeginFn)(void *)GetProcAddress(m, "D3DPERF_BeginEvent"); EndFn ee = (EndFn)(void *)GetProcAddress(m, "D3DPERF_EndEvent");
    CHECK(gs && be && ee, "D3DPERF exports present");
    if (gs && be && ee) { DWORD s = gs(); int b = be(0xff00ff00, L"test"); int e = ee(); CHECK(1, "D3DPERF forwarders returned (status=%lu begin=%d end=%d)", s, b, e); }

    typedef IDirect3D9 *(WINAPI *CreateFn)(UINT);
    CreateFn create = (CreateFn)(void *)GetProcAddress(m, "Direct3DCreate9");
    IDirect3D9 *d3d = create ? create(D3D_SDK_VERSION) : NULL;
    CHECK(d3d != NULL, "Direct3DCreate9 through proxy");
    HWND wnd = CreateWindowExW(0, L"STATIC", L"twe", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, NULL, NULL, NULL, NULL);
    IDirect3DDevice9 *dev = NULL;
    if (d3d) {
        D3DPRESENT_PARAMETERS pp; memset(&pp, 0, sizeof pp);
        pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.BackBufferFormat = D3DFMT_UNKNOWN; pp.hDeviceWindow = wnd;
        pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
        HRESULT hr = IDirect3D9_CreateDevice(d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev);
        if (FAILED(hr)) hr = IDirect3D9_CreateDevice(d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev);
        CHECK(SUCCEEDED(hr) && dev, "CreateDevice (hr=0x%08lx)", (unsigned long)hr);
    }
    if (chained) CHECK(GetModuleHandleW(chain_dst) != NULL, "chained d3d9 is loaded in the process");
    DWORD t0 = GetTickCount(); int presented = 0;
    while (GetTickCount() - t0 < 3600) {
        burn_outer(4);
        free(read_file(ini));   /* file I/O for the [file_io] counters */
        if (dev) { IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xff203040, 1.0f, 0); IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL); presented++; }
    }
    char *rep = NULL;
    for (int i = 0; i < 100 && !rep; i++) {
        fh = FindFirstFileW(pat, &fd);
        if (fh != INVALID_HANDLE_VALUE) {
            WCHAR p[MAX_PATH]; wsprintfW(p, L"%s\\%s", run, fd.cFileName); FindClose(fh);
            char *r = read_file(p); if (r && strstr(r, "final=1") && strstr(r, "# end")) rep = r; else free(r);
        }
        if (!rep) Sleep(100);
    }
    CHECK(rep != NULL, "final report written");
    if (rep) {
        long samples = field(rep, "\nsamples="), frames = field(rep, "\nframes=");
        CHECK(samples > 1000, "samples=%ld (>1000 in 3 s at 1 ms)", samples);
        CHECK(!dev || frames > 20, "frames=%ld (presented %d)", frames, presented);
        CHECK(strstr(rep, "logic_frames=unavailable") != NULL, "logic counter disabled on an unknown exe");
        CHECK(strstr(rep, "\nlimiter_hook=off") && strstr(rep, "\ntick_hook=off") && strstr(rep, "\ntick_ms=unavailable"), "timer hooks off on an unknown exe");
        { const char *p = strstr(rep, "\nwork_ms_mean="), *q = strstr(rep, "\nframe_ms_mean="), *pf = strstr(rep, "\npotential_fps=");
          double wm = p ? atof(p + 14) : -1, fm = q ? atof(q + 15) : -2, fps = pf ? atof(pf + 15) : 0;
          CHECK(p && q && strstr(rep, "\nwork_ms_p99=") && strstr(rep, "\nlimiter_wait_ms_mean=0.000") && wm > 0 && wm <= fm + 0.01 && wm >= fm - 0.05 && fps > 0,
                "work_ms_mean %.3f = frame_ms_mean %.3f without the limiter hook (potential_fps %.1f)", wm, fm, fps); }
        CHECK(strstr(rep, "[timeline] second frames logic_frames work_ms tick_ms") != NULL, "timeline has work_ms and tick_ms columns");
        CHECK(strstr(rep, "exe_kind=0") != NULL, "unknown exe identified as kind 0");
        const char *ex = strstr(rep, "[exclusive]"); unsigned top = 0, tc = 0;
        if (ex) { ex = strchr(ex, '\n'); if (ex) sscanf(ex + 1, "%x %u", &top, &tc); }
        uintptr_t bi = (uintptr_t)burn_inner;
        CHECK(top >= bi && top < bi + 0x100, "hottest address %08x inside burn_inner %08x (%u samples)", top, (unsigned)bi, tc);
        const char *in = strstr(rep, "[inclusive]"); int found = 0; uintptr_t bo = (uintptr_t)burn_outer;
        for (const char *p = in ? strchr(in, '\n') : NULL; p && p[1] && p[1] != '['; p = strchr(p + 1, '\n')) {
            unsigned va = 0, c = 0; if (sscanf(p + 1, "%x %u", &va, &c) == 2 && va > bo && va < bo + 0x100 && c > (unsigned)samples / 2) found = 1;
        }
        CHECK(found, "burn_outer seen as caller in >50%% of samples");
        CHECK(strstr(rep, " MAIN") != NULL, "main thread listed in [threads]");
        CHECK(strstr(rep, "[engine_counters]") && strstr(rep, "\npartition_nodes ") && strstr(rep, "\nrenderonce_normal_ticks "), "improvement counters listed in [engine_counters]");
        CHECK(strstr(rep, "[file_io]") && strstr(rep, "\nReadFile main ") && strstr(rep, "\nCreateFileW main ") && strstr(rep, "[file_read_sizes]"), "file I/O counters listed in [file_io]");
        free(rep);
    }
    { WCHAR lp[MAX_PATH]; wsprintfW(lp, L"%s\\" TWE_PRODUCT_W L".log", run); char *lg = read_file(lp);
      CHECK(lg && strstr(lg, "CrashReport: on (") && strstr(lg, "minidump off"), "CrashReport installed from [CrashReport] Enabled=1 (log)");
      CHECK(lg && strstr(lg, "FileIO counters: "), "FileIO counters installed from [Profiler] FileIO=1 (log)"); free(lg); }
    if (dev) IDirect3DDevice9_Release(dev);
    if (d3d) IDirect3D9_Release(d3d);
    printf(failures ? "FAILED (%d)\n" : "ALL PASSED\n", failures);
    return failures != 0;
}

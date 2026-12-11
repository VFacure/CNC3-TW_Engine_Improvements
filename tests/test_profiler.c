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

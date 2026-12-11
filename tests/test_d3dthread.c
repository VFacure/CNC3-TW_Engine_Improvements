/* D3DThread phase 1 (src/d3dthread.c): headless test of build\d3d9.dll with [Engine] D3DThread=1.
   Renders the same scene (clear, render states, a vertex buffer drawn with DrawPrimitive, a user-pointer
   draw, Present) on a device from the system d3d9.dll and on a device created through TWEngine with the
   hook layer attached, reads both back with GetRenderTargetData and compares the pixels. Also checks
   that the device's vtable is TWEngine's copy, that the x87 control word after every call matches the
   direct path, and that the profiler's [d3d_calls] census counts the calls.
   Run from build\: test_d3dthread.exe  (it creates build\test_run_d3dt\ with its own TWEngine.ini). */
#define COBJMACROS
#include <windows.h>
#include "game.h"
#include <d3d9.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>

static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static unsigned short cw(void) { unsigned short v; __asm__ volatile("fnstcw %0" : "=m"(v)); return v; }
static void set_cw(unsigned short v) { __asm__ volatile("fldcw %0" : : "m"(v)); }

typedef struct { float x, y, z, rhw; DWORD c; } V;
enum { W = 160, H = 120, NCW = 16 };
static uint32_t align_acc;   /* hash of (lock pointer mod 64) over the dynamic-buffer loop */
static int with_loader;      /* TWEngine run: a second thread uploads textures during the stress loop */
static volatile LONG loader_done, loader_fail;
static DWORD WINAPI loader(void *p) {
    IDirect3DDevice9 *dev = p;
    for (int i = 0; i < 1500; i++) {
        IDirect3DTexture9 *t = NULL; D3DLOCKED_RECT lr;
        if (FAILED(IDirect3DDevice9_CreateTexture(dev, 64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t, NULL)) || !t) { loader_fail++; continue; }
        if (SUCCEEDED(IDirect3DTexture9_LockRect(t, 0, &lr, NULL, 0))) { for (int y = 0; y < 64; y++) memset((uint8_t *)lr.pBits + y * lr.Pitch, i & 0xFF, 256); IDirect3DTexture9_UnlockRect(t, 0); } else loader_fail++;
        IDirect3DTexture9_Release(t);
    }
    InterlockedExchange(&loader_done, 1);
    return 0;
}

/* Renders the scene; returns a malloc'd copy of the pixels (W*H*4) and the control words seen after each step. */
static uint32_t *render(IDirect3D9 *d3d, HWND wnd, unsigned short cws[NCW], void **vtbl_out, HRESULT *hr_out) {
    D3DPRESENT_PARAMETERS pp; memset(&pp, 0, sizeof pp);
    pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.BackBufferFormat = D3DFMT_X8R8G8B8; pp.BackBufferWidth = W; pp.BackBufferHeight = H;
    pp.hDeviceWindow = wnd; pp.EnableAutoDepthStencil = TRUE; pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    IDirect3DDevice9 *dev = NULL;
    HRESULT hr = IDirect3D9_CreateDevice(d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd, 0x50, &pp, &dev);   /* TW's flags */
    *hr_out = hr; if (FAILED(hr) || !dev) return NULL;
    *vtbl_out = dev->lpVtbl;
    int k = 0; if (getenv("TWE_TRACE")) fprintf(stderr, "created\n");
    set_cw(0x027F);
    IDirect3DVertexBuffer9 *vb = NULL;
    IDirect3DDevice9_CreateVertexBuffer(dev, 6 * sizeof(V), D3DUSAGE_WRITEONLY | D3DUSAGE_DYNAMIC, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, D3DPOOL_DEFAULT, &vb, NULL); cws[k++] = cw(); if (getenv("TWE_TRACE")) fprintf(stderr, "step %d\n", k);
    V tri[6] = { { 10, 10, 0.5f, 1, 0xFFFF0000 }, { 150, 20, 0.5f, 1, 0xFF00FF00 }, { 40, 110, 0.5f, 1, 0xFF0000FF },
                 { 80, 5, 0.2f, 1, 0x80FFFFFF }, { 155, 115, 0.2f, 1, 0x80FFFF00 }, { 5, 100, 0.2f, 1, 0x8000FFFF } };
    void *p = NULL;
    if (vb && SUCCEEDED(IDirect3DVertexBuffer9_Lock(vb, 0, 0, &p, D3DLOCK_DISCARD))) { memcpy(p, tri, sizeof tri); IDirect3DVertexBuffer9_Unlock(vb); }
    cws[k++] = cw(); if (getenv("TWE_TRACE")) fprintf(stderr, "step %d\n", k);
    IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF203040, 1.0f, 0); cws[k++] = cw(); if (getenv("TWE_TRACE")) fprintf(stderr, "step %d\n", k);
    IDirect3DDevice9_BeginScene(dev); cws[k++] = cw(); if (getenv("TWE_TRACE")) fprintf(stderr, "step %d\n", k);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_LIGHTING, FALSE);
    IDirect3DDevice9_SetFVF(dev, D3DFVF_XYZRHW | D3DFVF_DIFFUSE); cws[k++] = cw(); if (getenv("TWE_TRACE")) fprintf(stderr, "step %d\n", k);
    IDirect3DDevice9_SetStreamSource(dev, 0, vb, 0, sizeof(V));
    IDirect3DDevice9_DrawPrimitive(dev, D3DPT_TRIANGLELIST, 0, 1); cws[k++] = cw(); if (getenv("TWE_TRACE")) fprintf(stderr, "step %d\n", k);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, TRUE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 1, tri + 3, sizeof(V)); cws[k++] = cw(); if (getenv("TWE_TRACE")) fprintf(stderr, "step %d\n", k);
    {   /* Stress: 120 000 order-dependent draws with per-draw state (texture factor colour), scissor rects and
           rect clears (payload copies); several trips around the command ring. Timed on this thread. */
        enum { NT = 300 };
        IDirect3DVertexBuffer9 *vb2 = NULL; void *q = NULL; unsigned s = 12345;
        IDirect3DDevice9_CreateVertexBuffer(dev, NT * 3 * sizeof(V), D3DUSAGE_WRITEONLY, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, D3DPOOL_MANAGED, &vb2, NULL);
        if (vb2 && SUCCEEDED(IDirect3DVertexBuffer9_Lock(vb2, 0, 0, &q, 0))) {
            V *v = q;
            for (int i = 0; i < NT * 3; i++) { s = s * 1103515245u + 12345u; v[i].x = (float)((s >> 8) % W); s = s * 1103515245u + 12345u; v[i].y = (float)((s >> 8) % H); v[i].z = 0.3f; v[i].rhw = 1; v[i].c = 0xFFFFFFFF; }
            IDirect3DVertexBuffer9_Unlock(vb2);
        }
        IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, FALSE);
        IDirect3DDevice9_SetRenderState(dev, D3DRS_ZENABLE, FALSE);
        IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_TFACTOR);
        IDirect3DDevice9_SetStreamSource(dev, 0, vb2, 0, sizeof(V));
        HANDLE lt = with_loader ? CreateThread(NULL, 0, loader, dev, 0, NULL) : NULL;
        LARGE_INTEGER f0, t0, t1; QueryPerformanceFrequency(&f0); QueryPerformanceCounter(&t0);
        for (int i = 0; i < 120000; i++) {
            IDirect3DDevice9_SetRenderState(dev, D3DRS_TEXTUREFACTOR, 0xFF000000u | (uint32_t)i * 2654435761u >> 8);
            if (i % 997 == 0) { D3DRECT r = { i % W, i % H, i % W + 20, i % H + 15 }; IDirect3DDevice9_Clear(dev, 1, &r, D3DCLEAR_TARGET, 0xFF00FF00u ^ (uint32_t)i, 1.0f, 0); }
            if (i % 1500 == 0) { RECT sc = { i % 50, i % 40, W - i % 30, H - i % 20 }; IDirect3DDevice9_SetScissorRect(dev, &sc); IDirect3DDevice9_SetRenderState(dev, D3DRS_SCISSORTESTENABLE, (i / 1500) % 2); }
            IDirect3DDevice9_DrawPrimitive(dev, D3DPT_TRIANGLELIST, (i % NT) * 3, 1);
        }
        QueryPerformanceCounter(&t1);
        printf("INFO stress loop on the calling thread: %.1f ms\n", (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f0.QuadPart);
        if (lt) { WaitForSingleObject(lt, INFINITE); CloseHandle(lt); }
        IDirect3DDevice9_SetRenderState(dev, D3DRS_SCISSORTESTENABLE, FALSE);
        IDirect3DDevice9_SetStreamSource(dev, 0, NULL, 0, 0);
        if (vb2) IDirect3DVertexBuffer9_Release(vb2);
        /* Dynamic buffer: 20 000 lock/write/unlock/draw cycles, appending with NOOVERWRITE and restarting
           with DISCARD when full (the classic particle/UI pattern). Order-dependent pixels. */
        enum { DT = 64 };
        IDirect3DVertexBuffer9 *dvb = NULL;
        IDirect3DDevice9_CreateVertexBuffer(dev, DT * 3 * sizeof(V), D3DUSAGE_WRITEONLY | D3DUSAGE_DYNAMIC, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, D3DPOOL_DEFAULT, &dvb, NULL);
        IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
        IDirect3DDevice9_SetStreamSource(dev, 0, dvb, 0, sizeof(V));
        QueryPerformanceCounter(&t0);
        for (int i = 0; dvb && i < 20000; i++) {
            int slotk = i % DT; void *p = NULL;
            UINT off = (UINT)(slotk * 3 * sizeof(V));
            if (SUCCEEDED(IDirect3DVertexBuffer9_Lock(dvb, off, 3 * sizeof(V), &p, slotk ? D3DLOCK_NOOVERWRITE : D3DLOCK_DISCARD)) && p) {
                align_acc = align_acc * 31u + (uint32_t)((uintptr_t)p & 63);
                V *v = p;
                for (int j = 0; j < 3; j++) { s = s * 1103515245u + 12345u; v[j].x = (float)((s >> 8) % W); s = s * 1103515245u + 12345u; v[j].y = (float)((s >> 8) % H);
                    v[j].z = 0.3f; v[j].rhw = 1; v[j].c = 0xFF000000u | (uint32_t)i * 2246822519u >> 8; }
                IDirect3DVertexBuffer9_Unlock(dvb);
            }
            IDirect3DDevice9_DrawPrimitive(dev, D3DPT_TRIANGLELIST, (UINT)slotk * 3, 1);
        }
        QueryPerformanceCounter(&t1);
        printf("INFO dynamic-buffer loop on the calling thread: %.1f ms\n", (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f0.QuadPart);
        IDirect3DDevice9_SetStreamSource(dev, 0, NULL, 0, 0);
        if (dvb) IDirect3DVertexBuffer9_Release(dvb);
    }
    IDirect3DDevice9_EndScene(dev); cws[k++] = cw(); if (getenv("TWE_TRACE")) fprintf(stderr, "step %d\n", k);
    IDirect3DSurface9 *rt = NULL, *sys = NULL; uint32_t *px = NULL;
    IDirect3DDevice9_GetRenderTarget(dev, 0, &rt); cws[k++] = cw(); if (getenv("TWE_TRACE")) fprintf(stderr, "step %d\n", k);
    IDirect3DDevice9_CreateOffscreenPlainSurface(dev, W, H, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, NULL);
    if (rt && sys && SUCCEEDED(IDirect3DDevice9_GetRenderTargetData(dev, rt, sys))) {
        D3DLOCKED_RECT lr;
        if (SUCCEEDED(IDirect3DSurface9_LockRect(sys, &lr, NULL, D3DLOCK_READONLY))) {
            px = malloc(W * H * 4);
            for (int y = 0; y < H; y++) memcpy(px + y * W, (uint8_t *)lr.pBits + y * lr.Pitch, W * 4);
            IDirect3DSurface9_UnlockRect(sys);
        }
    }
    cws[k++] = cw(); if (getenv("TWE_TRACE")) fprintf(stderr, "step %d\n", k);
    IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL); cws[k++] = cw(); if (getenv("TWE_TRACE")) fprintf(stderr, "step %d\n", k);
    if (sys) IDirect3DSurface9_Release(sys);
    if (rt) IDirect3DSurface9_Release(rt);
    if (vb) IDirect3DVertexBuffer9_Release(vb);
    IDirect3DDevice9_Release(dev); cws[k++] = cw(); if (getenv("TWE_TRACE")) fprintf(stderr, "step %d\n", k);
    while (k < NCW) cws[k++] = 0;
    return px;
}

static char *read_file(const WCHAR *p) {
    HANDLE f = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    DWORD n = GetFileSize(f, NULL), got = 0; char *b = malloc(n + 1);
    if (b && ReadFile(f, b, n, &got, NULL)) b[got] = 0; else { free(b); b = NULL; }
    CloseHandle(f); return b;
}
static long count_of(const char *rep, const char *name) {
    char key[64]; snprintf(key, sizeof key, "\n%s ", name);
    const char *s = strstr(rep, "[d3d_calls]"); if (!s) return -1;
    const char *p = strstr(s, key); return p ? atol(p + strlen(key)) : 0;
}
static long res_count_of(const char *rep, const char *name) {
    char key[96]; snprintf(key, sizeof key, "\n%s ", name);
    const char *s = strstr(rep, "[d3d_res_calls]"); if (!s) return -1;
    const char *p = strstr(s, key); return p ? atol(p + strlen(key)) : 0;
}

static LONG WINAPI veh(EXCEPTION_POINTERS *e) {
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    HMODULE m = NULL; char mn[MAX_PATH] = "?"; void *a = e->ExceptionRecord->ExceptionAddress;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)a, &m);
    if (m) GetModuleFileNameA(m, mn, MAX_PATH);
    fprintf(stderr, "AV at %p (%s+0x%lx) reading/writing %p, eip-ctx esp=%08lx ecx=%08lx%c", a, mn, (unsigned long)((uintptr_t)a - (uintptr_t)m),
            (void *)e->ExceptionRecord->ExceptionInformation[1], (unsigned long)e->ContextRecord->Esp, (unsigned long)e->ContextRecord->Ecx, 10);
    return EXCEPTION_CONTINUE_SEARCH;
}

typedef struct { BOOL Enable9On12; IUnknown *pD3D12Device; IUnknown *ppD3D12Queues[2]; UINT NumQueues; UINT NodeMask; } Args9On12;
typedef IDirect3D9 *(WINAPI *Create9On12Fn)(UINT, Args9On12 *, UINT);

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (getenv("TWE_TRACE")) AddVectoredExceptionHandler(1, veh);
    /* Mode: native Direct3D 9 (parent) or D3D9On12 (a child process, so that the 9On12 device is the first
       device TWEngine sees, as in the game with the TWD3D12 package). */
    int on12 = getenv("TWE_D3DT_9ON12") != NULL;
    printf("== mode %s\n", on12 ? "D3D9On12" : "native Direct3D 9");
    WCHAR exe[MAX_PATH], dir[MAX_PATH], run[MAX_PATH], dll[MAX_PATH], ini[MAX_PATH], src[MAX_PATH], pat[MAX_PATH];
    GetModuleFileNameW(NULL, exe, MAX_PATH); lstrcpyW(dir, exe); *wcsrchr(dir, L'\\') = 0;
    wsprintfW(run, on12 ? L"%s\\test_run_d3dt12" : L"%s\\test_run_d3dt", dir); CreateDirectoryW(run, NULL);
    wsprintfW(pat, L"%s\\" TWE_PRODUCT_W L"_profile_*.txt", run);
    WIN32_FIND_DATAW fd; HANDLE fh = FindFirstFileW(pat, &fd);
    if (fh != INVALID_HANDLE_VALUE) { do { WCHAR q[MAX_PATH]; wsprintfW(q, L"%s\\%s", run, fd.cFileName); DeleteFileW(q); } while (FindNextFileW(fh, &fd)); FindClose(fh); }
    wsprintfW(src, L"%s\\d3d9.dll", dir); wsprintfW(dll, L"%s\\d3d9.dll", run);
    CHECK(CopyFileW(src, dll, FALSE), "copy " TWE_PRODUCT " to test_run_d3dt");
    wsprintfW(ini, L"%s\\" TWE_PRODUCT_W L".ini", run);
    const char cfg[] = "[Engine]\r\nEnabled=1\r\nD3DThread=1\r\nD3DThreadAnyExe=1\r\n[Profiler]\r\nEnabled=1\r\nStartOnLoad=1\r\nCaptureSeconds=3\r\nReportSeconds=0\r\nIntervalMs=5\r\nHotkeyVK=7\r\n";
    HANDLE f = CreateFileW(ini, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); DWORD w; WriteFile(f, cfg, sizeof cfg - 1, &w, NULL); CloseHandle(f);

    HWND wnd = CreateWindowExW(0, L"STATIC", L"twe-d3dt", WS_OVERLAPPEDWINDOW, 0, 0, W, H, NULL, NULL, NULL, NULL);
    typedef IDirect3D9 *(WINAPI *CreateFn)(UINT);
    WCHAR sysd3d[MAX_PATH]; GetSystemDirectoryW(sysd3d, MAX_PATH); lstrcatW(sysd3d, L"\\d3d9.dll");
    HMODULE ms = LoadLibraryW(sysd3d);
    Create9On12Fn c12 = (Create9On12Fn)(void *)GetProcAddress(ms, "Direct3DCreate9On12");
    Args9On12 args; memset(&args, 0, sizeof args); args.Enable9On12 = TRUE;
    if (on12 && !c12) { printf("SKIP Direct3DCreate9On12 not available\n"); return 0; }
    IDirect3D9 *d_sys = on12 ? c12(D3D_SDK_VERSION, &args, 1) : ((CreateFn)(void *)GetProcAddress(ms, "Direct3DCreate9"))(D3D_SDK_VERSION);
    unsigned short cw_a[NCW], cw_b[NCW]; void *vt_a = NULL, *vt_b = NULL; HRESULT hra, hrb;
    uint32_t *a = d_sys ? render(d_sys, wnd, cw_a, &vt_a, &hra) : NULL;
    uint32_t align_a = align_acc; align_acc = 0;
    if (!a) { printf("SKIP no Direct3D 9 device on this machine (hr=0x%08lx)\n", d_sys ? (unsigned long)hra : 0ul); return 0; }

    HMODULE mt = LoadLibraryW(dll);
    CHECK(mt != NULL, "load " TWE_PRODUCT);
    with_loader = 1;
    IDirect3D9 *d_twe = mt ? ((CreateFn)(void *)GetProcAddress(mt, "Direct3DCreate9"))(D3D_SDK_VERSION) : NULL;
    if (on12 && d_twe) {   /* TWEngine's CreateDevice hook is now installed; the 9On12 object shares that implementation */
        IDirect3D9_Release(d_twe); d_twe = c12(D3D_SDK_VERSION, &args, 1);
    }
    uint32_t *b = d_twe ? render(d_twe, wnd, cw_b, &vt_b, &hrb) : NULL;
    CHECK(b != NULL, "device through " TWE_PRODUCT " with D3DThread=1 renders and reads back");
    CHECK(loader_done && !loader_fail, "a second thread created, filled and released 1500 textures during the stress loop (failures %ld)", loader_fail);
    CHECK(align_acc == align_a, "dynamic-buffer lock pointers have the same alignment modulo 64 as the runtime's");
    CHECK(vt_b && vt_b != vt_a, "the device's vtable is " TWE_PRODUCT "'s copy (%p vs runtime %p)", vt_b, vt_a);
    if (b) {
        int diff = 0; for (int i = 0; i < W * H; i++) diff += a[i] != b[i];
        CHECK(diff == 0, "pixels identical to the direct device (%d of %d differ)", diff, W * H);
        int nz = 0; for (int i = 0; i < W * H; i++) nz += (a[i] & 0xFFFFFF) != 0x203040; CHECK(nz > 1000, "the scene drew something (%d pixels)", nz);
    }
    CHECK(!memcmp(cw_a, cw_b, sizeof cw_a), "x87 control word after each step identical to the direct device (first %04x/%04x, after CreateDevice-time calls %04x/%04x)", cw_a[0], cw_b[0], cw_a[2], cw_b[2]);

    /* The census lands in the profiler report written at the end of the 3-second capture. */
    char *rep = NULL;
    for (int t = 0; t < 100 && !rep; t++) {
        Sleep(100);
        fh = FindFirstFileW(pat, &fd);
        if (fh != INVALID_HANDLE_VALUE) { WCHAR q[MAX_PATH]; wsprintfW(q, L"%s\\%s", run, fd.cFileName); FindClose(fh); char *r = read_file(q); if (r && strstr(r, "# end")) rep = r; else free(r); }
    }
    CHECK(rep != NULL, "profiler report written");
    if (rep) {
        CHECK(count_of(rep, "DrawPrimitive") == 140001 && count_of(rep, "DrawPrimitiveUP") == 1 && count_of(rep, "Clear") == 122, "[d3d_calls] counts DrawPrimitive x140001, DrawPrimitiveUP x1, Clear x122");
        CHECK(count_of(rep, "SetRenderState") == 120088 && count_of(rep, "CreateVertexBuffer") == 3 && count_of(rep, "GetRenderTargetData") == 1, "[d3d_calls] counts SetRenderState x120088, CreateVertexBuffer x3, GetRenderTargetData x1 (%ld %ld %ld)", count_of(rep, "SetRenderState"), count_of(rep, "CreateVertexBuffer"), count_of(rep, "GetRenderTargetData"));
        long vl = res_count_of(rep, "VertexBuffer::Lock"), vu = res_count_of(rep, "VertexBuffer::Unlock"), vr = res_count_of(rep, "VertexBuffer::Release");
        long sl = res_count_of(rep, "Surface::LockRect"), su = res_count_of(rep, "Surface::UnlockRect"), sr = res_count_of(rep, "Surface::Release");
        CHECK(vl == 20002 && vu == 20002 && vr == 3, "[d3d_res_calls] vertex buffer Lock/Unlock x20002, Release x3 (%ld %ld %ld)", vl, vu, vr);
        CHECK(sl == 1 && su == 1 && sr >= 2, "[d3d_res_calls] surface LockRect/UnlockRect once, Release of both surfaces (%ld %ld %ld)", sl, su, sr);
    }
    if (!on12) {   /* run the D3D9On12 variant in a child process */
        SetEnvironmentVariableW(L"TWE_D3DT_9ON12", L"1");
        STARTUPINFOW si; PROCESS_INFORMATION pi; memset(&si, 0, sizeof si); si.cb = sizeof si;
        if (CreateProcessW(exe, NULL, NULL, NULL, TRUE, 0, NULL, dir, &si, &pi)) {
            WaitForSingleObject(pi.hProcess, 120000); DWORD code = 1; GetExitCodeProcess(pi.hProcess, &code);
            CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
            CHECK(code == 0, "D3D9On12 variant (child process) passed");
        } else CHECK(0, "start the D3D9On12 variant");
    }
    printf(failures ? "FAILED (%d)\n" : "ALL PASSED\n", failures);
    return failures != 0;
}

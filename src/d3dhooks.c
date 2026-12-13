/* Direct3D 9 observation hooks: IDirect3D9::CreateDevice (to log the device settings) and
   IDirect3DDevice9::Present / IDirect3DSwapChain9::Present (to time frames). They observe only;
   arguments and results pass through unchanged. */
#define COBJMACROS
#include "twe.h"
#include "spgate.h"
#include <d3d9.h>
#include <stdio.h>
#include "MinHook.h"

typedef HRESULT (WINAPI *CreateDeviceFn)(IDirect3D9 *, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS *, IDirect3DDevice9 **);
typedef HRESULT (WINAPI *PresentFn)(IDirect3DDevice9 *, const RECT *, const RECT *, HWND, const RGNDATA *);
typedef HRESULT (WINAPI *SwapPresentFn)(IDirect3DSwapChain9 *, const RECT *, const RECT *, HWND, const RGNDATA *, DWORD);

static CreateDeviceFn orig_create; static void *create_target;
static PresentFn orig_present;     static void *present_target;
static SwapPresentFn orig_swap;    static void *swap_target;
static LONG depth;   /* nested Present calls (device Present may call swap-chain Present) are counted once */

static HRESULT WINAPI present_hook(IDirect3DDevice9 *d, const RECT *a, const RECT *b, HWND w, const RGNDATA *r) {
    if (depth == 0) { twe_plugins_frame(); twe_sp_only_active(); }   /* plugins first, so they are not timed as Present; the gate logs its changes */
    LARGE_INTEGER t0, t1; QueryPerformanceCounter(&t0);
    LONG outer = InterlockedIncrement(&depth) == 1;
    HRESULT hr = orig_present(d, a, b, w, r);
    InterlockedDecrement(&depth);
    if (outer) { QueryPerformanceCounter(&t1); prof_present(t0.QuadPart, t1.QuadPart); }
    return hr;
}
static HRESULT WINAPI swap_hook(IDirect3DSwapChain9 *s, const RECT *a, const RECT *b, HWND w, const RGNDATA *r, DWORD f) {
    if (depth == 0) { twe_plugins_frame(); twe_sp_only_active(); }   /* plugins first, so they are not timed as Present; the gate logs its changes */
    LARGE_INTEGER t0, t1; QueryPerformanceCounter(&t0);
    LONG outer = InterlockedIncrement(&depth) == 1;
    HRESULT hr = orig_swap(s, a, b, w, r, f);
    InterlockedDecrement(&depth);
    if (outer) { QueryPerformanceCounter(&t1); prof_present(t0.QuadPart, t1.QuadPart); }
    return hr;
}

static int hook(void *target, void *detour, void **orig, const char *what) {
    MH_STATUS s = MH_CreateHook(target, detour, orig);
    if (s == MH_OK) s = MH_EnableHook(target);
    twe_log("hook %s at %p: %s", what, target, MH_StatusToString(s));
    return s == MH_OK;
}

static HRESULT WINAPI create_hook(IDirect3D9 *self, UINT adapter, D3DDEVTYPE type, HWND w, DWORD flags,
                                  D3DPRESENT_PARAMETERS *pp, IDirect3DDevice9 **out) {
    HRESULT hr = orig_create(self, adapter, type, w, flags, pp, out);
    char text[400];
    snprintf(text, sizeof text,
             "CreateDevice adapter=%u type=%d flags=0x%08lx (%s%s%s%s) -> 0x%08lx; %ux%u fmt=%d count=%u msaa=%d/%lu "
             "swap=%d windowed=%d depth=%d/%d refresh=%u interval=0x%x",
             adapter, (int)type, (unsigned long)flags,
             flags & D3DCREATE_HARDWARE_VERTEXPROCESSING ? "HWVP " : "",
             flags & D3DCREATE_SOFTWARE_VERTEXPROCESSING ? "SWVP " : "",
             flags & D3DCREATE_MIXED_VERTEXPROCESSING ? "MIXEDVP " : "",
             flags & D3DCREATE_MULTITHREADED ? "MT" : "",
             (unsigned long)hr, pp ? pp->BackBufferWidth : 0, pp ? pp->BackBufferHeight : 0, pp ? (int)pp->BackBufferFormat : 0,
             pp ? pp->BackBufferCount : 0, pp ? (int)pp->MultiSampleType : 0, pp ? (unsigned long)pp->MultiSampleQuality : 0,
             pp ? (int)pp->SwapEffect : 0, pp ? pp->Windowed : 0, pp ? pp->EnableAutoDepthStencil : 0,
             pp ? (int)pp->AutoDepthStencilFormat : 0, pp ? pp->FullScreen_RefreshRateInHz : 0, pp ? pp->PresentationInterval : 0);
    twe_log("%s", text); prof_note_device(text);
    if (SUCCEEDED(hr) && out && *out && twe_ini_int(L"Profiler", L"Enabled", 0)) {
        IDirect3DDevice9 *d = *out;
        if (!present_target) { present_target = (void *)d->lpVtbl->Present; hook(present_target, (void *)present_hook, (void **)&orig_present, "IDirect3DDevice9::Present"); }
        IDirect3DSwapChain9 *sc = NULL;
        if (!swap_target && SUCCEEDED(IDirect3DDevice9_GetSwapChain(d, 0, &sc)) && sc) {
            swap_target = (void *)sc->lpVtbl->Present;
            hook(swap_target, (void *)swap_hook, (void **)&orig_swap, "IDirect3DSwapChain9::Present");
            IDirect3DSwapChain9_Release(sc);
        }
    }
    /* After the profiler's hooks, so those patch the runtime's functions, not the D3DThread stubs. */
    /* Only on the executable TWEngine knows (D3DThreadAnyExe=1 is for the headless tests). */
    if (SUCCEEDED(hr) && out && *out && twe_ini_int(L"Engine", L"Enabled", 1) && twe_ini_int(L"Engine", L"D3DThread", 0)) {
        if (twe_exe_kind == TWE_EXE_GAME || twe_ini_int(L"Engine", L"D3DThreadAnyExe", 0)) d3dthread_attach(*out);
        else twe_log("D3DThread: unknown exe, not attached");
    }
    return hr;
}

void *d3dhooks_wrap_d3d9(void *p) {
    IDirect3D9 *d3d = p;
    /* the profiler (device settings, frame timing) and D3DThread need the CreateDevice hook */
    if (!twe_ini_int(L"Profiler", L"Enabled", 0) && !(twe_ini_int(L"Engine", L"Enabled", 1) && twe_ini_int(L"Engine", L"D3DThread", 0))) return p;
    if (!create_target) { create_target = (void *)d3d->lpVtbl->CreateDevice; hook(create_target, (void *)create_hook, (void **)&orig_create, "IDirect3D9::CreateDevice"); }
    return p;
}

/* d3d9.dll proxy. Forwards every named export to the real Direct3D 9 (the system one, or a
   chained d3d9 such as DXVK named in TWEngine.ini [D3D9] Chain=) and wraps Direct3DCreate9(Ex). */
#include "twe.h"

static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
static HMODULE real;
__attribute__((used)) FARPROC twe_real_fns[16];
static const char *const names[] = {
    "D3DPERF_BeginEvent", "D3DPERF_EndEvent", "D3DPERF_GetStatus", "D3DPERF_QueryRepeatFrame",
    "D3DPERF_SetMarker", "D3DPERF_SetOptions", "D3DPERF_SetRegion", "DebugSetLevel", "DebugSetMute",
    "Direct3D9EnableMaximizedWindowedModeShim", "Direct3DShaderValidatorCreate9", "PSGPError",
    "PSGPSampleTexture", "Direct3DCreate9", "Direct3DCreate9Ex", "Direct3DCreate9On12"
};
/* Stands in for an export the target lacks. cdecl with no arguments: returns 0 and leaves the
   caller's stack as it was, which is only safe for the D3DPERF/debug helpers; the creation
   functions check for it explicitly. */
static int missing(void) { return 0; }

static BOOL CALLBACK load_real(PINIT_ONCE o, PVOID p, PVOID *c) {
    (void)o; (void)p; (void)c;
    WCHAR chain[MAX_PATH] = L"", path[MAX_PATH];
    twe_ini_str(L"D3D9", L"Chain", chain, MAX_PATH);
    if (chain[0] && !wcschr(chain, L'\\') && !wcschr(chain, L'/') && lstrlenW(twe_dir) + lstrlenW(chain) < MAX_PATH) {
        wsprintfW(path, L"%s%s", twe_dir, chain);
        real = LoadLibraryW(path);
    }
    if (!real) {
        UINT n = GetSystemDirectoryW(path, MAX_PATH);
        if (!n || n >= MAX_PATH - 10) return FALSE;
        lstrcatW(path, L"\\d3d9.dll");
        real = LoadLibraryExW(path, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    }
    if (!real) return FALSE;
    for (unsigned i = 0; i < sizeof names / sizeof *names; i++) {
        twe_real_fns[i] = GetProcAddress(real, names[i]);
        if (!twe_real_fns[i]) twe_real_fns[i] = (FARPROC)(void *)missing;
    }
    return TRUE;
}
__attribute__((used)) void twe_ensure_d3d9(void) {
    DWORD e = GetLastError(); InitOnceExecuteOnce(&once, load_real, NULL, NULL); SetLastError(e);
}

/* Register-preserving forwarders: resolve, then tail-jump with the caller's stack untouched. */
#define FWD(n, i) __attribute__((naked)) void fwd_##n(void) { \
    __asm__ volatile("pushl %ecx\n\tpushl %edx\n\tcall _twe_ensure_d3d9\n\tpopl %edx\n\tpopl %ecx\n\t" \
                     "jmp *(_twe_real_fns+" #i "*4)"); }
FWD(D3DPERF_BeginEvent, 0) FWD(D3DPERF_EndEvent, 1) FWD(D3DPERF_GetStatus, 2) FWD(D3DPERF_QueryRepeatFrame, 3)
FWD(D3DPERF_SetMarker, 4) FWD(D3DPERF_SetOptions, 5) FWD(D3DPERF_SetRegion, 6) FWD(DebugSetLevel, 7)
FWD(DebugSetMute, 8) FWD(Direct3D9EnableMaximizedWindowedModeShim, 9) FWD(Direct3DShaderValidatorCreate9, 10)
FWD(PSGPError, 11) FWD(PSGPSampleTexture, 12) FWD(Direct3DCreate9On12, 15)

static int usable(unsigned i) { return twe_real_fns[i] && twe_real_fns[i] != (FARPROC)(void *)missing; }

void *WINAPI twe_Direct3DCreate9(UINT sdk) {
    twe_ensure_d3d9(); twe_init_once();
    if (!usable(13)) { twe_log("Direct3DCreate9 unavailable in the target d3d9"); return NULL; }
    typedef void *(WINAPI *Fn)(UINT); Fn fn = (Fn)(void *)twe_real_fns[13];
    void *d3d = fn(sdk);
    twe_log("Direct3DCreate9(%u) -> %p", sdk, d3d);
    return d3d ? d3dhooks_wrap_d3d9(d3d) : NULL;
}
HRESULT WINAPI twe_Direct3DCreate9Ex(UINT sdk, void **out) {
    twe_ensure_d3d9(); twe_init_once();
    if (!usable(14)) { if (out) *out = NULL; return E_NOTIMPL; }
    typedef HRESULT (WINAPI *Fn)(UINT, void **); Fn fn = (Fn)(void *)twe_real_fns[14];
    HRESULT hr = fn(sdk, out);
    twe_log("Direct3DCreate9Ex(%u) -> 0x%08lx", sdk, (unsigned long)hr);
    if (SUCCEEDED(hr) && out && *out) d3dhooks_wrap_d3d9(*out);
    return hr;
}

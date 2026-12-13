/* dinput8.dll for the 2025 updates (Tiberium Wars 1.10, Kane's Wrath 1.3): the Steam app-name region fix.

   The 2025 executables start Steam and then fetch the game's name from the Steam store:
   InternetConnectA("store.steampowered.com") + HttpOpenRequestA("/api/appdetails?appids=<id>"), with no country.
   In regions where the store does not sell the game it answers {"<id>":{"success":false}}, and the game exits
   with "Failed to fetch Steam App Name!" / "Failed to initialize Steam!". With a country (&cc=us) the store
   answers with the name.

   Both executables import DINPUT8.dll (DirectInput8Create only) statically, so this DLL is loaded and initialised
   before the game's own code runs. When [Steam] AppNameRegionFix=1 in TWEngine.ini (KWEngine.ini), it replaces
   three of the executable's own WinINet import slots (InternetConnectA, HttpOpenRequestA, InternetCloseHandle;
   other modules and Steam's own requests are untouched) and adds "&cc=us" to exactly one kind of request: a
   path starting with /api/appdetails? on a connection to store.steampowered.com that has no cc= yet. Everything
   else is passed through unchanged. Steam start-up, ownership and every other request are not touched.
   What it did goes to TWEngine_startup.log (KWEngine_startup.log).

   DirectInput itself is forwarded: to dinput8_chained.dll in the game folder when present (the installer keeps
   another mod's dinput8.dll under that name), else to the system's dinput8.dll. */
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "../game.h"

#define STORE_HOST "store.steampowered.com"
#define APPDETAILS "/api/appdetails?"
#define COUNTRY "&cc=us"

static HMODULE self, real;
static WCHAR dir[MAX_PATH];                 /* this DLL's folder, with trailing backslash */

/* Exported as <product>_Version (dinput8.def): the installers recognise their own file by that name. */
const char *__stdcall twe_marker(void) { return TWE_PRODUCT " " TWE_VERSION " Steam app-name region fix"; }

static void logf_(const char *fmt, ...) {
    WCHAR p[MAX_PATH]; swprintf(p, MAX_PATH, L"%ls" TWE_PRODUCT_W L"_startup.log", dir);
    FILE *f = _wfopen(p, L"a"); if (!f) return;
    SYSTEMTIME t; GetLocalTime(&t);
    fprintf(f, "%04u-%02u-%02u %02u:%02u:%02u ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    va_list a; va_start(a, fmt); vfprintf(f, fmt, a); va_end(a); fputc('\n', f); fclose(f);
}

/* ---------- the three WinINet hooks ---------- */
typedef void *HINET;
typedef HINET (WINAPI *ConnectFn)(HINET, const char *, WORD, const char *, const char *, DWORD, DWORD, DWORD_PTR);
typedef HINET (WINAPI *OpenReqFn)(HINET, const char *, const char *, const char *, const char *, const char **, DWORD, DWORD_PTR);
typedef BOOL (WINAPI *CloseFn)(HINET);
static ConnectFn real_connect; static OpenReqFn real_open; static CloseFn real_close;

/* Connections to the store host (a handful at most: the game opens one). */
static HINET store_conn[8];
static void remember(HINET h) { for (int i = 0; i < 8; i++) if (InterlockedCompareExchangePointer((PVOID *)&store_conn[i], h, NULL) == NULL) return; }
static int is_store(HINET h) { for (int i = 0; i < 8; i++) if (h && store_conn[i] == h) return 1; return 0; }
static void forget(HINET h) { for (int i = 0; i < 8; i++) InterlockedCompareExchangePointer((PVOID *)&store_conn[i], NULL, h); }

static HINET WINAPI hook_connect(HINET s, const char *host, WORD port, const char *u, const char *pw, DWORD svc, DWORD fl, DWORD_PTR ctx) {
    HINET h = real_connect(s, host, port, u, pw, svc, fl, ctx);
    if (h && host && !_stricmp(host, STORE_HOST)) remember(h);
    return h;
}
static int has_country(const char *q) { return strstr(q, "?cc=") || strstr(q, "&cc="); }
static HINET WINAPI hook_open(HINET c, const char *verb, const char *obj, const char *ver, const char *ref, const char **acc, DWORD fl, DWORD_PTR ctx) {
    if (obj && is_store(c) && !strncmp(obj, APPDETAILS, sizeof APPDETAILS - 1) && !has_country(obj) && strlen(obj) < 200) {
        char q[256]; snprintf(q, sizeof q, "%s" COUNTRY, obj);
        HINET r = real_open(c, verb, q, ver, ref, acc, fl, ctx);
        logf_("store request %s -> %s (%s)", obj, q, r ? "opened" : "failed to open");
        return r;
    }
    return real_open(c, verb, obj, ver, ref, acc, fl, ctx);
}
static BOOL WINAPI hook_close(HINET h) { forget(h); return real_close(h); }

/* Replaces the executable's import slots for WININET.dll!name; returns the previous target or NULL. */
static void *patch_import(HMODULE exe, const char *name, void *hook) {
    BYTE *b = (BYTE *)exe; IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    IMAGE_DATA_DIRECTORY dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dd.VirtualAddress) return NULL;
    HMODULE wi = GetModuleHandleA("wininet.dll"); if (!wi) return NULL;
    IMAGE_NT_HEADERS *wnt = (IMAGE_NT_HEADERS *)((BYTE *)wi + ((IMAGE_DOS_HEADER *)wi)->e_lfanew);
    uintptr_t lo = (uintptr_t)wi, hi = lo + wnt->OptionalHeader.SizeOfImage;
    for (IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(b + dd.VirtualAddress); d->Name; d++) {
        if (_stricmp((const char *)(b + d->Name), "WININET.dll") || !d->OriginalFirstThunk) continue;
        IMAGE_THUNK_DATA *n = (IMAGE_THUNK_DATA *)(b + d->OriginalFirstThunk), *a = (IMAGE_THUNK_DATA *)(b + d->FirstThunk);
        for (; n->u1.AddressOfData; n++, a++) {
            if (IMAGE_SNAP_BY_ORDINAL(n->u1.Ordinal)) continue;
            if (strcmp((const char *)((IMAGE_IMPORT_BY_NAME *)(b + n->u1.AddressOfData))->Name, name)) continue;
            void *old = (void *)a->u1.Function;
            if ((uintptr_t)old < lo || (uintptr_t)old >= hi) { logf_("%s: import slot not bound to wininet.dll; not changed", name); return NULL; }
            DWORD pr; if (!VirtualProtect(&a->u1.Function, sizeof(void *), PAGE_READWRITE, &pr)) return NULL;
            a->u1.Function = (uintptr_t)hook; VirtualProtect(&a->u1.Function, sizeof(void *), pr, &pr);
            return old;
        }
    }
    return NULL;
}

static void install(void) {
    WCHAR ini[MAX_PATH]; swprintf(ini, MAX_PATH, L"%ls" TWE_PRODUCT_W L".ini", dir);
    if (!GetPrivateProfileIntW(L"Steam", L"AppNameRegionFix", 1, ini)) { logf_("AppNameRegionFix=0: not installed"); return; }
    HMODULE exe = GetModuleHandleW(NULL);
    void *c = patch_import(exe, "InternetConnectA", (void *)hook_connect);
    if (!c) { logf_("AppNameRegionFix: InternetConnectA not imported by the executable; not installed"); return; }
    real_connect = (ConnectFn)c;
    void *o = patch_import(exe, "HttpOpenRequestA", (void *)hook_open);
    if (!o) { patch_import(exe, "InternetConnectA", c); logf_("AppNameRegionFix: HttpOpenRequestA not imported; not installed"); return; }
    real_open = (OpenReqFn)o;
    void *x = patch_import(exe, "InternetCloseHandle", (void *)hook_close);
    if (x) real_close = (CloseFn)x;
    else { real_close = (CloseFn)(void *)GetProcAddress(GetModuleHandleA("wininet.dll"), "InternetCloseHandle"); }
    logf_("AppNameRegionFix: installed (adds " COUNTRY " to " STORE_HOST APPDETAILS " requests without a country)");
}

/* ---------- DirectInput, forwarded ---------- */
static FARPROC real_fn(const char *name) {
    if (!real) {
        WCHAR p[MAX_PATH]; swprintf(p, MAX_PATH, L"%lsdinput8_chained.dll", dir);
        if (GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES) real = LoadLibraryW(p);
        if (!real) { WCHAR s[MAX_PATH]; GetSystemDirectoryW(s, MAX_PATH); wcscat(s, L"\\dinput8.dll"); real = LoadLibraryW(s); }
    }
    return real ? GetProcAddress(real, name) : NULL;
}
typedef HRESULT (WINAPI *CreateFn)(HINSTANCE, DWORD, REFIID, LPVOID *, LPUNKNOWN);
HRESULT WINAPI twe_DirectInput8Create(HINSTANCE h, DWORD v, REFIID r, LPVOID *o, LPUNKNOWN u) {
    CreateFn f = (CreateFn)(void *)real_fn("DirectInput8Create"); return f ? f(h, v, r, o, u) : E_FAIL;
}
HRESULT WINAPI twe_DllCanUnloadNow(void) { HRESULT (WINAPI *f)(void) = (HRESULT (WINAPI *)(void))(void *)real_fn("DllCanUnloadNow"); return f ? f() : S_FALSE; }
HRESULT WINAPI twe_DllGetClassObject(REFCLSID c, REFIID r, LPVOID *o) {
    HRESULT (WINAPI *f)(REFCLSID, REFIID, LPVOID *) = (HRESULT (WINAPI *)(REFCLSID, REFIID, LPVOID *))(void *)real_fn("DllGetClassObject");
    return f ? f(c, r, o) : CLASS_E_CLASSNOTAVAILABLE;
}
HRESULT WINAPI twe_DllRegisterServer(void) { HRESULT (WINAPI *f)(void) = (HRESULT (WINAPI *)(void))(void *)real_fn("DllRegisterServer"); return f ? f() : E_FAIL; }
HRESULT WINAPI twe_DllUnregisterServer(void) { HRESULT (WINAPI *f)(void) = (HRESULT (WINAPI *)(void))(void *)real_fn("DllUnregisterServer"); return f ? f() : E_FAIL; }
const void *WINAPI twe_GetdfDIJoystick(void) { const void *(WINAPI *f)(void) = (const void *(WINAPI *)(void))(void *)real_fn("GetdfDIJoystick"); return f ? f() : NULL; }

BOOL WINAPI DllMain(HINSTANCE h, DWORD why, LPVOID r) {
    if (why == DLL_PROCESS_ATTACH) {
        self = h; DisableThreadLibraryCalls(h);
        GetModuleFileNameW(h, dir, MAX_PATH); WCHAR *s = wcsrchr(dir, L'\\'); if (s) s[1] = 0;
        install();
    }
    return TRUE;
}

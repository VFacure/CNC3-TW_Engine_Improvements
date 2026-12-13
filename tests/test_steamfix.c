/* Steam app-name region fix (src/steamfix/dinput8.c), offline: this program imports WinINet like the 2025
   executables, loads dinput8.dll from its own folder (which replaces this program's WinINet import slots, as it
   does the game's), opens requests and reads the URL WinINet would send (no network: opening a request does not
   connect). Only the store's appdetails request without a country may change, and DirectInput must still work.
   Runs in the 2025 build's test folder; elsewhere (no dinput8.dll) it skips. */
#include <windows.h>
#include <wininet.h>
#include <stdio.h>
#include <string.h>
#include "game.h"

static int fails;
#define CHECK(c, what) do { if (c) printf("PASS %s\n", what); else { printf("FAIL %s\n", what); fails++; } } while (0)

static WCHAR dir[MAX_PATH];
static void url_of(HINTERNET conn, const char *path, char *out, DWORD n) {
    HINTERNET r = HttpOpenRequestA(conn, "GET", path, NULL, NULL, NULL, INTERNET_FLAG_SECURE | INTERNET_FLAG_NO_CACHE_WRITE, 0);
    out[0] = 0; if (!r) return;
    InternetQueryOptionA(r, INTERNET_OPTION_URL, out, &n); InternetCloseHandle(r);
}
static int log_lines(void) {
    WCHAR p[MAX_PATH]; swprintf(p, MAX_PATH, L"%ls\\" TWE_PRODUCT_W L"_startup.log", dir);
    FILE *f = _wfopen(p, L"r"); if (!f) return 0;
    int n = 0; char b[512]; while (fgets(b, sizeof b, f)) n++; fclose(f); return n;
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    GetModuleFileNameW(NULL, dir, MAX_PATH); *wcsrchr(dir, L'\\') = 0;
    WCHAR dll[MAX_PATH], logp[MAX_PATH], ini[MAX_PATH];
    swprintf(dll, MAX_PATH, L"%ls\\dinput8.dll", dir); swprintf(logp, MAX_PATH, L"%ls\\" TWE_PRODUCT_W L"_startup.log", dir);
    swprintf(ini, MAX_PATH, L"%ls\\" TWE_PRODUCT_W L".ini", dir);
    if (GetFileAttributesW(dll) == INVALID_FILE_ATTRIBUTES) { printf("SKIP no dinput8.dll here (only the 2025 update build has the startup fix)\n"); return 0; }
    char u[1024];
    if (getenv("TWE_STEAMFIX_CHILD")) {     /* child: the ini says AppNameRegionFix=0 */
        HMODULE cm = LoadLibraryW(dll);
        HINTERNET n2 = InternetOpenA("test", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, 0);
        HINTERNET c2 = InternetConnectA(n2, "store.steampowered.com", INTERNET_DEFAULT_HTTPS_PORT, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 0);
        url_of(c2, "/api/appdetails?appids=24790", u, sizeof u);
        CHECK(cm != NULL, "  child: dinput8.dll loads");
        CHECK(u[0] && !strstr(u, "cc="), "  child: switch off, request unchanged");
        return fails ? 1 : 0;
    }
    DeleteFileW(logp); DeleteFileW(ini);

    HINTERNET net = InternetOpenA("test", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, 0);
    HINTERNET store = InternetConnectA(net, "store.steampowered.com", INTERNET_DEFAULT_HTTPS_PORT, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 0);
    url_of(store, "/api/appdetails?appids=24790", u, sizeof u);
    CHECK(!strstr(u, "cc="), "before the fix is loaded: the request is unchanged");

    HMODULE m = LoadLibraryW(dll);
    CHECK(m != NULL, "load dinput8.dll");
    CHECK(m && GetProcAddress(m, TWE_PRODUCT "_Version"), "marker export " TWE_PRODUCT "_Version");
    CHECK(log_lines() == 1, "log: installed");

    /* Connections opened before the fix are not known to it: left alone. */
    url_of(store, "/api/appdetails?appids=24790", u, sizeof u);
    CHECK(!strstr(u, "cc="), "a connection opened before the fix: unchanged");

    HINTERNET s2 = InternetConnectA(net, "store.steampowered.com", INTERNET_DEFAULT_HTTPS_PORT, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 0);
    url_of(s2, "/api/appdetails?appids=24790", u, sizeof u);
    CHECK(!strcmp(u, "https://store.steampowered.com/api/appdetails?appids=24790&cc=us"), "appdetails without a country gets &cc=us");
    printf("     %s\n", u);
    url_of(s2, "/api/appdetails?appids=24810", u, sizeof u);
    CHECK(strstr(u, "appids=24810&cc=us") != NULL, "the Kane's Wrath app id too");
    url_of(s2, "/api/appdetails?appids=24790&cc=de", u, sizeof u);
    CHECK(!strcmp(u, "https://store.steampowered.com/api/appdetails?appids=24790&cc=de"), "a request that has a country: unchanged");
    url_of(s2, "/api/appdetailsfoo", u, sizeof u);
    CHECK(!strstr(u, "cc="), "another store path: unchanged");
    url_of(s2, "/app/24790", u, sizeof u);
    CHECK(!strstr(u, "cc="), "a store page: unchanged");
    HINTERNET other = InternetConnectA(net, "example.com", INTERNET_DEFAULT_HTTPS_PORT, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 0);
    url_of(other, "/api/appdetails?appids=24790", u, sizeof u);
    CHECK(!strstr(u, "cc="), "the same path on another host: unchanged");
    InternetCloseHandle(s2);
    HINTERNET reused = InternetConnectA(net, "example.com", INTERNET_DEFAULT_HTTPS_PORT, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 0);
    url_of(reused, "/api/appdetails?appids=24790", u, sizeof u);
    CHECK(!strstr(u, "cc="), "a closed store connection is forgotten (another host on a reused handle: unchanged)");
    CHECK(log_lines() == 3, "log: one line per rewritten request (2)");
    InternetCloseHandle(reused); InternetCloseHandle(other); InternetCloseHandle(store); InternetCloseHandle(net);

    /* DirectInput is forwarded to the system's dinput8.dll. */
    typedef HRESULT (WINAPI *CreateFn)(HINSTANCE, DWORD, REFIID, LPVOID *, LPUNKNOWN);
    static const GUID IID_A = { 0xBF798030, 0x483A, 0x4DA2, { 0xAA, 0x99, 0x5D, 0x64, 0xED, 0x36, 0x97, 0x00 } };   /* IID_IDirectInput8A */
    CreateFn c = m ? (CreateFn)(void *)GetProcAddress(m, "DirectInput8Create") : NULL;
    IUnknown *di = NULL; HRESULT hr = c ? c(GetModuleHandleW(NULL), 0x0800, &IID_A, (LPVOID *)&di, NULL) : E_FAIL;
    CHECK(SUCCEEDED(hr) && di, "DirectInput8Create forwarded to the system dinput8.dll");
    if (di) di->lpVtbl->Release(di);
    DeleteFileW(logp);

    /* Switched off in the ini: a fresh process with AppNameRegionFix=0 changes nothing. */
    {
        FILE *f = _wfopen(ini, L"w"); fputs("[Steam]\nAppNameRegionFix=0\n", f); fclose(f);
        SetEnvironmentVariableA("TWE_STEAMFIX_CHILD", "1");
        WCHAR exe[MAX_PATH]; GetModuleFileNameW(NULL, exe, MAX_PATH);
        STARTUPINFOW si; memset(&si, 0, sizeof si); si.cb = sizeof si; PROCESS_INFORMATION pi; DWORD code = 1;
        if (CreateProcessW(exe, NULL, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
            WaitForSingleObject(pi.hProcess, 60000); GetExitCodeProcess(pi.hProcess, &code); CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        }
        DeleteFileW(ini); DeleteFileW(logp);
        CHECK(code == 0, "AppNameRegionFix=0 (child process): nothing changed");
    }
    printf(fails ? "FAILED (%d)\n" : "ALL PASSED\n", fails);
    return fails ? 1 : 0;
}

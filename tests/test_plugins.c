/* Plugin loader (src/plugins.c): loads the sample plugin from a folder, skips files that are not
   plugins, drives frame callbacks, and checks that patch/hook requests are refused unless the
   executable is known and the target bytes match exactly. */
#include <stdio.h>
#include <string.h>
#define TWE_HOST
#include "twe.h"
#include "../sdk/twengine_plugin.h"
#include "MinHook.h"

int twe_plugins_load_dir(const WCHAR *dir);
void twe_plugins_frame(void);
WCHAR twe_dir[MAX_PATH]; DWORD twe_main_tid;
static char logbuf[16384];
void twe_log(const char *fmt, ...) {
    char b[1024]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof b, fmt, a); va_end(a);
    strncat(logbuf, b, sizeof logbuf - strlen(logbuf) - 2); strcat(logbuf, "\n");
}
int twe_ini_int(const WCHAR *s, const WCHAR *k, int d) { (void)s; (void)k; return d; }

static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static int __cdecl detour2(void) { return 2; }

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    CHECK(MH_Initialize() == MH_OK, "MinHook initialised");
    WCHAR dir[MAX_PATH]; GetFullPathNameW(L"plugtest\\", MAX_PATH, dir, NULL);
    CreateDirectoryW(dir, NULL);
    WCHAR p[MAX_PATH];
    _snwprintf(p, MAX_PATH, L"%lsb_sample.dll", dir); CHECK(CopyFileW(L"sample_plugin.dll", p, FALSE), "sample plugin copied");
    _snwprintf(p, MAX_PATH, L"%lsa_notadll.dll", dir);
    HANDLE f = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); DWORD w; WriteFile(f, "junk", 4, &w, NULL); CloseHandle(f);

    twe_exe_kind = TWE_EXE_UNKNOWN;
    int k = twe_plugins_load_dir(dir);
    CHECK(k == 1, "one plugin kept loaded (%d)", k);
    CHECK(strstr(logbuf, "a_notadll.dll: load failed") != NULL, "a non-DLL file is skipped and logged");
    CHECK(strstr(logbuf, "plugin: sample: hello from the sample plugin (TWEngine " TWE_VERSION ", exe kind 0)") != NULL, "plugin init ran and logged through the API");
    CHECK(strstr(logbuf, "plugin: sample: no script functions on this executable") != NULL, "script_register refused on an unknown executable (API v2 present, nothing touched)");
    CHECK(strstr(logbuf, "sample: no logic-tick callbacks") != NULL, "logic-tick callback refused on an unknown executable");

    HMODULE m = GetModuleHandleW(L"b_sample.dll");
    typedef uint32_t (__cdecl *FramesFn)(void); typedef const TWE_Api *(__cdecl *ApiFn)(void);
    FramesFn frames = m ? (FramesFn)(void *)GetProcAddress(m, "SamplePlugin_Frames") : NULL;
    ApiFn getapi = m ? (ApiFn)(void *)GetProcAddress(m, "SamplePlugin_Api") : NULL;
    CHECK(frames && getapi, "plugin exports found");
    if (!frames || !getapi) return 1;
    for (int i = 0; i < 3; i++) twe_plugins_frame();
    CHECK(frames() == 3, "frame callback ran 3 times (%u)", frames());
    const TWE_Api *api = getapi();
    CHECK(api->api_version == TWE_PLUGIN_API_VERSION && api->size == sizeof(TWE_Api), "API version and size");

    /* Patch and hook on a small function in executable memory: mov eax,1; ret. */
    uint8_t *code = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    static const uint8_t fn1[] = { 0xB8, 1, 0, 0, 0, 0xC3 }, fn3[] = { 0xB8, 3, 0, 0, 0, 0xC3 }, wrong[] = { 0xB8, 9, 0, 0, 0, 0xC3 };
    memcpy(code, fn1, sizeof fn1);
    typedef int (__cdecl *IntFn)(void);
    CHECK(api->patch((uintptr_t)code, fn1, fn3, 6) == 0, "patch refused on an unknown executable");
    twe_exe_kind = TWE_EXE_GAME;
    CHECK(api->patch((uintptr_t)code, wrong, fn3, 6) == 0 && ((IntFn)(void *)code)() == 1, "patch refused when the bytes differ");
    CHECK(api->patch((uintptr_t)code, fn1, fn3, 6) == 1 && ((IntFn)(void *)code)() == 3, "patch applied when the bytes match");
    CHECK(api->patch(0x10, fn1, fn3, 6) == 0, "patch refused on unmapped memory");
    void *orig = NULL;
    CHECK(api->hook((uintptr_t)code, fn1, 6, (void *)detour2, &orig) == 0, "hook refused when the bytes differ");
    CHECK(api->hook((uintptr_t)code, fn3, 6, (void *)detour2, &orig) == 1, "hook installed when the bytes match");
    CHECK(((IntFn)(void *)code)() == 2 && orig && ((IntFn)orig)() == 3, "hooked function goes to the detour; original still callable");
    printf(failures ? "FAILED (%d)\n" : "ALL PASSED\n", failures);
    return failures != 0;
}

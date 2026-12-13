#include "engine_image.h"
#include "game.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

unsigned ei_bound, ei_trapped;
static const char *trap_names[4096];

/* Each trapped import points to a 10-byte stub: push imm32 (index); jmp rel32 trap_entry. */
static void __cdecl trap_report(unsigned idx) {
    printf("FAIL engine code called unbound import %s\n", idx < 4096 && trap_names[idx] ? trap_names[idx] : "?");
    fflush(stdout); ExitProcess(3);
}
__attribute__((naked)) static void trap_entry(void) { __asm__ volatile("call %P0\n\t" :: "i"(trap_report)); }

static uint8_t *make_trap(unsigned idx) {
    static uint8_t *page; static unsigned used;
    if (!page || used + 10 > 65536) { page = VirtualAlloc(NULL, 65536, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE); used = 0; if (!page) return NULL; }
    uint8_t *s = page + used; used += 10;
    s[0] = 0x68; *(uint32_t *)(s + 1) = idx;
    s[5] = 0xE9; *(int32_t *)(s + 6) = (int32_t)((uintptr_t)trap_entry - (uintptr_t)(s + 10));
    return s;
}

const char *ei_default_path(void) {
    static char p[MAX_PATH];
    const char *e = getenv("TWENG_EXE"); if (e && *e) return e;
    GetModuleFileNameA(NULL, p, MAX_PATH); char *s = strrchr(p, '\\'); if (s) *s = 0;
    s = strrchr(p, '\\'); if (s) *s = 0;          /* build\ -> project */
#ifdef TWE_BUILD_2025
    s = strrchr(p, '\\'); if (s) *s = 0;          /* the 2025 build runs from build\2025\ */
#endif
    strncat(p, "\\sandbox\\" TWE_SANDBOX_EXE "\\" TWE_EXE_NAME, MAX_PATH - strlen(p) - 1);
    return p;
}

uint8_t *ei_load(const char *path) {
    FILE *f = fopen(path, "rb"); if (!f) { printf("SKIP engine image not found: %s\n", path); return NULL; }
    fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f);
    uint8_t *raw = malloc((size_t)n); if (!raw || fread(raw, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(raw); return NULL; }
    fclose(f);
    IMAGE_NT_HEADERS32 *nt = (void *)(raw + ((IMAGE_DOS_HEADER *)raw)->e_lfanew);
    uint32_t base = nt->OptionalHeader.ImageBase, size = nt->OptionalHeader.SizeOfImage;
    /* The range was reserved by ei_child() before this process initialised; commit it now. */
    uint8_t *img = VirtualAlloc((void *)(uintptr_t)base, size, MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    if (!img) img = VirtualAlloc((void *)(uintptr_t)base, size, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    if (img != (uint8_t *)(uintptr_t)base) {
        printf("FAIL cannot map the engine at %08x (got %p, error %lu, command line %s); occupied regions:\n",
               base, (void *)img, GetLastError(), GetCommandLineA());
        MEMORY_BASIC_INFORMATION mb;
        for (uintptr_t a = base; a < base + size && VirtualQuery((void *)a, &mb, sizeof mb); a = (uintptr_t)mb.BaseAddress + mb.RegionSize)
            if (mb.State != MEM_FREE) printf("  %08x +%08lx state=%lx type=%lx\n", (unsigned)(uintptr_t)mb.BaseAddress, (unsigned long)mb.RegionSize, mb.State, mb.Type);
        free(raw); return NULL;
    }
    memcpy(img, raw, nt->OptionalHeader.SizeOfHeaders);
    IMAGE_SECTION_HEADER *sh = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; i++)
        memcpy(img + sh[i].VirtualAddress, raw + sh[i].PointerToRawData, sh[i].SizeOfRawData < sh[i].Misc.VirtualSize || !sh[i].Misc.VirtualSize ? sh[i].SizeOfRawData : sh[i].Misc.VirtualSize);
    free(raw);
    nt = (void *)(img + ((IMAGE_DOS_HEADER *)img)->e_lfanew);
    IMAGE_DATA_DIRECTORY d = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    unsigned idx = 0;
    for (IMAGE_IMPORT_DESCRIPTOR *imp = (void *)(img + d.VirtualAddress); d.VirtualAddress && imp->Name; imp++) {
        const char *dll = (const char *)(img + imp->Name);
        HMODULE m = !_stricmp(dll, "MSVCR80.dll") ? LoadLibraryA("msvcrt.dll") : LoadLibraryExA(dll, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        uint32_t *iat = (uint32_t *)(img + imp->FirstThunk);
        uint32_t *ilt = (uint32_t *)(img + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        for (; *ilt; ilt++, iat++, idx++) {
            const char *name = (*ilt & 0x80000000u) ? NULL : (const char *)(img + *ilt + 2);
            FARPROC p = m && name ? GetProcAddress(m, name) : NULL;
            if (p) { *iat = (uint32_t)(uintptr_t)p; ei_bound++; }
            else { if (idx < 4096) trap_names[idx] = name ? name : "(ordinal)"; *iat = (uint32_t)(uintptr_t)make_trap(idx); ei_trapped++; }
        }
    }
    return img;
}

int ei_child(void) {
    if (strstr(GetCommandLineA(), " --ei-child")) return -1;
    const char *path = ei_default_path();
    FILE *f = fopen(path, "rb"); if (!f) return -1;       /* ei_load will report the skip */
    uint8_t hdr[0x400]; size_t got = fread(hdr, 1, sizeof hdr, f); fclose(f);
    uint32_t pe = got >= 0x40 ? *(uint32_t *)(hdr + 0x3c) : 0;
    if (pe + 0x58 > got) return -1;
    uint32_t base = *(uint32_t *)(hdr + pe + 0x34), size = *(uint32_t *)(hdr + pe + 0x50);
    char exe[MAX_PATH], cmd[MAX_PATH + 32]; GetModuleFileNameA(NULL, exe, MAX_PATH);
    snprintf(cmd, sizeof cmd, "\"%s\" --ei-child", exe);
    STARTUPINFOA si; PROCESS_INFORMATION pi; memset(&si, 0, sizeof si); si.cb = sizeof si;
    /* Early process mappings land at randomised addresses; occasionally one sits in the engine range.
       Retry with a fresh child until the range can be reserved. */
    for (int attempt = 1; ; attempt++) {
        if (!CreateProcessA(exe, cmd, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &si, &pi)) { printf("FAIL CreateProcess %lu\n", GetLastError()); return 1; }
        if (VirtualAllocEx(pi.hProcess, (void *)(uintptr_t)base, size, MEM_RESERVE, PAGE_EXECUTE_READWRITE)) break;
        DWORD e = GetLastError();
        TerminateProcess(pi.hProcess, 1); WaitForSingleObject(pi.hProcess, INFINITE); CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        if (attempt == 20) { printf("FAIL could not reserve %08x in 20 child processes (last error %lu)\n", base, e); return 1; }
    }
    ResumeThread(pi.hThread); WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1; GetExitCodeProcess(pi.hProcess, &code); CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    /* A crash gives an NTSTATUS exit code, negative as an int; -1 must stay "I am the child". */
    if (code > 255) { printf("FAIL test child crashed (exit code 0x%08lx)\n", code); return 1; }
    return (int)code;
}

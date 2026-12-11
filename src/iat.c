/* Import-table patching shared by CrashReport and the file-I/O counters. */
#include "twe.h"
#include <string.h>

/* Points every import slot of `fn` (by name, any DLL) in module m at repl. The first slot's previous
   value goes to *orig (when orig is not NULL and nothing was stored yet). Returns the number of slots. */
int twe_patch_iat(HMODULE m, const char *fn, void *repl, void **orig) {
    if (!m) return 0;
    uint8_t *b = (uint8_t *)m;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    IMAGE_DATA_DIRECTORY dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dd.VirtualAddress) return 0;
    int n = 0;
    for (IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(b + dd.VirtualAddress); d->Name; d++) {
        if (!d->OriginalFirstThunk || !d->FirstThunk) continue;
        IMAGE_THUNK_DATA *names = (IMAGE_THUNK_DATA *)(b + d->OriginalFirstThunk);
        IMAGE_THUNK_DATA *slots = (IMAGE_THUNK_DATA *)(b + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, slots++) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            IMAGE_IMPORT_BY_NAME *ibn = (IMAGE_IMPORT_BY_NAME *)(b + names->u1.AddressOfData);
            if (strcmp((const char *)ibn->Name, fn)) continue;
            DWORD old;
            if (VirtualProtect(&slots->u1.Function, sizeof(void *), PAGE_READWRITE, &old)) {
                void *prev = InterlockedExchangePointer((PVOID volatile *)&slots->u1.Function, repl);
                if (orig && !*orig && prev != repl) *orig = prev;
                VirtualProtect(&slots->u1.Function, sizeof(void *), old, &old);
                n++;
            }
        }
    }
    return n;
}

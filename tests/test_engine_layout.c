/* Engine identity by code layout (src/identity.c, src/layout_<game>.h), on the image TWENG_EXE names (default: the
   sandbox copy of the build's game). Never runs engine code.
   - The build's own engine (TW 1.9 / KW 1.2, or TW 1.10 / KW 1.3 in the 2025 build): every anchor matches; one changed anchor byte fails; a file changed
     outside the code (timestamp, checksum, the 4 GB flag, a resource byte, an appended overlay) is still that
     layout, while a copy with one changed code byte at an engine site is not. With an empty anchor table (a game
     whose anchors are not generated yet) layout recognition is off and the known file hash still identifies it.
   - The game's other build (run it with TWENG_EXE): the layout does not match, and every engine feature refuses to install even
     when the identity is forced, because each one checks its own sites (no patch lands on foreign code).
   Skips when the image is absent. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine_image.h"
#include "twe.h"

void twe_log(const char *fmt, ...) { (void)fmt; }
DWORD twe_main_tid;
int twe_bitsets_install(void), twe_condevents_install(void), twe_particlescan_install(void), twe_partquery_install(void),
    twe_renderlock_install(void), twe_renderskip_install(void), twe_updprefetch_install(void);

static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

#ifdef TWE_GAME_KW
enum { CLASSIC_STAMP = 0x501830d8u, U2025_STAMP = 0x67b64c7cu };
#else
enum { CLASSIC_STAMP = 0x501755e8u, U2025_STAMP = 0x67b6063au };
#endif
/* The build's own image and the game's other build (the 2025 update for the classic build, and the reverse). */
#ifdef TWE_BUILD_2025
enum { OWN_STAMP = U2025_STAMP, OTHER_STAMP = CLASSIC_STAMP };
#define OTHER_NAME "the classic build"
#else
enum { OWN_STAMP = CLASSIC_STAMP, OTHER_STAMP = U2025_STAMP };
#define OTHER_NAME "the 2025 update"
#endif

static uint8_t *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); rewind(f);
    uint8_t *b = malloc(*n + 4096); if (b && fread(b, 1, *n, f) != *n) { free(b); b = NULL; }
    fclose(f); return b;
}
static int identify_bytes(const uint8_t *b, size_t n, char canon[65]) {
    WCHAR tmp[MAX_PATH], dir[MAX_PATH]; GetTempPathW(MAX_PATH, dir); GetTempFileNameW(dir, L"twe", 0, tmp);
    HANDLE h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); DWORD w = 0;
    WriteFile(h, b, (DWORD)n, &w, NULL); CloseHandle(h);
    char file[65]; int k = twe_identify_file(tmp, canon, file, NULL);
    DeleteFileW(tmp); return k;
}
static uint32_t rva_to_file(const uint8_t *b, uint32_t rva) {
    const IMAGE_NT_HEADERS32 *nt = (const void *)(b + ((const IMAGE_DOS_HEADER *)b)->e_lfanew);
    const IMAGE_SECTION_HEADER *s = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; i++)
        if (rva >= s[i].VirtualAddress && rva < s[i].VirtualAddress + s[i].SizeOfRawData) return rva - s[i].VirtualAddress + s[i].PointerToRawData;
    return 0;
}

int main(void) {
    int rc = ei_child(); if (rc >= 0) return rc;
    const char *path = ei_default_path();
    uint8_t *img = ei_load(path);
    if (!img) { FILE *f = fopen(path, "rb"); if (f) { fclose(f); return 1; } return 0; }
    IMAGE_NT_HEADERS32 *nt = (void *)(img + ((IMAGE_DOS_HEADER *)img)->e_lfanew);
    DWORD stamp = nt->FileHeader.TimeDateStamp; size_t soi = nt->OptionalHeader.SizeOfImage;
    int own = stamp == OWN_STAMP;
    printf("image %s, build stamp %08lx (%s)\n", path, (unsigned long)stamp,
           own ? TWE_GAME_TITLE : stamp == OTHER_STAMP ? OTHER_NAME : "another build");
    char canon[65], file[65]; WCHAR wpath[MAX_PATH]; MultiByteToWideChar(CP_ACP, 0, path, -1, wpath, MAX_PATH);
    int kind = twe_identify_file(wpath, canon, file, NULL);
    int layout = twe_layout_ok(img, soi);
    printf("%d layout anchors for " TWE_GAME_TITLE "\n", twe_layout_anchors());
    if (own && !twe_layout_anchors()) {
        /* No anchors generated for this game yet: recognition by layout is off, the known hash still works. */
        uint8_t probe = img[0x1000]; img[0x1000] ^= 0xFF;
        CHECK(!twe_layout_ok(img, soi), "no anchors for " TWE_GAME_TITLE " yet: layout recognition is off");
        img[0x1000] = probe;
        CHECK(kind == TWE_EXE_GAME, TWE_GAME_TITLE " is still identified by its known file hash");
    } else if (own) {
        CHECK(layout, "the mapped image has the " TWE_GAME_TITLE " code layout (every anchor)");
        CHECK(kind == TWE_EXE_GAME, "the file is identified as the " TWE_GAME_TITLE " layout");
        uint8_t *at = img + TWE_S_RL_WAIT_CALL - 0x400000;   /* FastRenderLock's wait call: an anchor in both games */
        *at ^= 0xFF; CHECK(!twe_layout_ok(img, soi), "one changed anchor byte: not the layout"); *at ^= 0xFF;
        CHECK(twe_layout_ok(img, soi), "restored: the layout again");
        size_t n; uint8_t *b = slurp(path, &n);
        CHECK(b != NULL, "read the file");
        if (b) {
            IMAGE_NT_HEADERS32 *fn = (void *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
            fn->FileHeader.TimeDateStamp ^= 0x12345678u; fn->OptionalHeader.CheckSum ^= 0xABCDEFu;
            fn->FileHeader.Characteristics ^= IMAGE_FILE_LARGE_ADDRESS_AWARE;
            IMAGE_DATA_DIRECTORY rs = fn->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_RESOURCE];
            uint32_t r = rs.VirtualAddress ? rva_to_file(b, rs.VirtualAddress + rs.Size / 2) : 0;
            if (r) b[r] ^= 0x5A;
            memset(b + n, 0xA5, 4096);   /* an appended overlay, as a wrapper or a signature adds */
            char c2[65]; int k2 = identify_bytes(b, n + 4096, c2);
            CHECK(k2 == TWE_EXE_GAME && strcmp(c2, canon), "a file changed outside the code (header, 4 GB flag, resource, overlay): new hash, still the layout");
            if (r) b[r] ^= 0x5A;
            uint32_t code = rva_to_file(b, TWE_S_RL_WAIT_CALL - 0x400000);
            b[code] ^= 0xFF;
            CHECK(identify_bytes(b, n, c2) == TWE_EXE_UNKNOWN, "a file with one changed code byte at an engine site: not the layout");
            free(b);
        }
    } else {
        CHECK(!layout, "this build does not have the " TWE_GAME_TITLE " code layout");
        CHECK(kind == TWE_EXE_UNKNOWN, "this build's file is not identified as " TWE_GAME_TITLE);
        struct { const char *name; int (*install)(void); } f[] = {
            { "FastBitFlags", twe_bitsets_install }, { "FastConditionEvents", twe_condevents_install },
            { "ParticleBucketScan", twe_particlescan_install }, { "PartitionPrefetch", twe_partquery_install },
            { "FastRenderLock", twe_renderlock_install }, { "RenderOncePerTick", twe_renderskip_install },
            { "UpdatePrefetch", twe_updprefetch_install } };
        for (int pass = 0; pass < 2; pass++) {
            twe_exe_kind = pass ? TWE_EXE_GAME : TWE_EXE_UNKNOWN;
            for (unsigned i = 0; i < sizeof f / sizeof *f; i++)
                CHECK(f[i].install() == 0, "%s refuses (identity %s)", f[i].name, pass ? "forced: its own site check refuses" : "unknown");
        }
    }
    printf(failures ? "FAILED (%d)\n" : "ALL PASSED\n", failures);
    return failures != 0;
}

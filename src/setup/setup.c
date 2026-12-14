/* TWEngineSetup: installer and uninstaller for TWEngine (Tiberium Wars 1.9 and 1.10; KWEngine for Kane's Wrath 1.2
   and 1.3). Each build of the game has its own folder (RetailExe\<version>) and its own DLL: the installer handles
   every build folder it finds, each with its own manifest. Any build of the game installs; the engine features
   need that build's code layout and stay off elsewhere.
   It never modifies the game executable, except the optional 4 GB flag (--laa, below). Install adds d3d9.dll + TWEngine.ini beside cnc3game.dat;
   a file already there is backed up (or, for a foreign d3d9.dll, kept and chained) and every action is
   recorded with hashes in TWEngine.install.txt. Uninstall reverses it and verifies the restored
   files byte for byte.
   The 2025 update folders also get dinput8.dll, the Steam app-name region fix (src\steamfix\dinput8.c); a foreign
   dinput8.dll there is kept as dinput8_chained.dll and loaded through it, and uninstall puts it back.
   Usage: TWEngineSetup.exe [status|install|uninstall] [--path <game folder or one RetailExe\<version> folder>] [--yes] [--dry-run] [--laa]
   --laa (install): also set the 4 GB (Large Address Aware) flag in cnc3game.dat; uninstall clears it.
   With no command it shows the status and asks. The payload (files to install) is appended to this
   exe by build.ps1. */
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "twe.h"

#define MANIFEST TWE_PRODUCT_W L".install.txt"
#define BACKUP_DIR TWE_PRODUCT_W L"_backup"
#define CHAINED L"d3d9_chained.dll"
#define CHAINED_DI8 L"dinput8_chained.dll"
#define MAX_FILES 16

typedef struct { char name[64]; uint32_t off, size; char sha[65]; } Entry;
static Entry payload[MAX_FILES]; static unsigned npayload; static uint8_t *self_bytes;
static WCHAR dir[MAX_PATH];        /* folder holding cnc3game.dat, with trailing backslash */
static int dry, yes, want_laa;

/* The game's builds: the classic one and, when this installer carries it, the 2025 update. Each has its folder,
   its DLL in the payload (installed as d3d9.dll), for the 2025 update the startup fix (installed as dinput8.dll),
   and its own layout check (identity.c, compiled once per build). */
#ifdef TWE_HAVE_2025
int twe_identify_file_2025(const WCHAR *path, char canon[65], char file[65], TweAddrs *addr);
#endif
typedef struct { const WCHAR *subdir; const char *title; const char *dll, *fix; int kind; int (*identify)(const WCHAR *, char *, char *, TweAddrs *); } Build;
static const Build builds[] = {
    { TWE_CLASSIC_SUBDIR_W, TWE_CLASSIC_TITLE, "d3d9.dll", NULL, TWE_EXE_GAME, twe_identify_file },
#ifdef TWE_HAVE_2025
#  ifdef TWE_GAME_KW
    { TWE_U2025_SUBDIR_W, TWE_U2025_TITLE, "d3d9_2025.dll", "dinput8_2025.dll", TWE_EXE_KW13, twe_identify_file_2025 },
#  else
    { TWE_U2025_SUBDIR_W, TWE_U2025_TITLE, "d3d9_2025.dll", "dinput8_2025.dll", TWE_EXE_TW110, twe_identify_file_2025 },
#  endif
#endif
};
#define NBUILDS (sizeof builds / sizeof *builds)
static const Build *cur = &builds[0];          /* the build of the folder being handled */
/* The name a payload file gets in the current folder, or NULL when it belongs to another build. */
static const char *target_name(const char *pname) {
    for (unsigned i = 0; i < NBUILDS; i++) {
        if (!strcmp(pname, builds[i].dll)) return &builds[i] == cur ? "d3d9.dll" : NULL;
        if (builds[i].fix && !strcmp(pname, builds[i].fix)) return &builds[i] == cur ? "dinput8.dll" : NULL;
    }
    return pname;
}
/* 1 when the file at path has the current build's code layout. */
static int has_layout(const WCHAR *path, char canon[65], char file[65]) { return cur->identify(path, canon, file, NULL) == cur->kind; }

/* ---------- small helpers ---------- */
static void die(const char *msg) { printf("ERROR: %s\nNothing further was changed.\n", msg); exit(2); }
static void path_of(WCHAR *out, const WCHAR *name) { swprintf(out, MAX_PATH, L"%ls%ls", dir, name); }
static int exists(const WCHAR *p) { DWORD a = GetFileAttributesW(p); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
static void wide(const char *s, WCHAR *w) { MultiByteToWideChar(CP_UTF8, 0, s, -1, w, MAX_PATH); }
static int file_sha(const WCHAR *p, char out[65]) { char c[65]; return twe_identify_file(p, c, out, NULL) >= 0; }
static int contains_marker(const WCHAR *p) {
    HANDLE f = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    DWORD n = GetFileSize(f, NULL), got = 0; char *b = malloc(n + 1); int r = 0;
    if (b && ReadFile(f, b, n, &got, NULL)) for (DWORD i = 0; i + 16 <= got && !r; i++) r = !memcmp(b + i, TWE_PRODUCT "_Version", 16);
    free(b); CloseHandle(f); return r;
}
static int game_running(void) {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0); PROCESSENTRY32W pe; pe.dwSize = sizeof pe; int r = 0;
    if (s == INVALID_HANDLE_VALUE) return 0;
    if (Process32FirstW(s, &pe)) do { if (!_wcsicmp(pe.szExeFile, TWE_EXE_NAME_W)) r = 1; } while (!r && Process32NextW(s, &pe));
    CloseHandle(s); return r;
}
/* Reads one answer line; skips a UTF-8 byte-order mark and blanks (piped input from some shells). */
static char answer(void) {
    char b[64]; if (!fgets(b, sizeof b, stdin)) return 0;
    const unsigned char *p = (const unsigned char *)b;
    if (p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) p += 3;
    while (*p == ' ' || *p == '\t') p++;
    return (char)*p;
}
static int ask(const char *q) {
    if (yes) return 1;
    printf("%s [y/N] ", q); fflush(stdout); char c = answer(); return c == 'y' || c == 'Y';
}

/* ---------- payload ---------- */
static void load_payload(void) {
    WCHAR me[MAX_PATH]; GetModuleFileNameW(NULL, me, MAX_PATH);
    HANDLE f = CreateFileW(me, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) die("cannot read the installer itself");
    DWORD n = GetFileSize(f, NULL), got = 0; self_bytes = malloc(n);
    if (!self_bytes || !ReadFile(f, self_bytes, n, &got, NULL) || got != n || n < 16) die("cannot read the installer itself");
    CloseHandle(f);
    if (memcmp(self_bytes + n - 8, "TWEPAYL1", 8)) die("this installer has no payload (build it with build.ps1)");
    uint32_t count = *(uint32_t *)(self_bytes + n - 16), table = *(uint32_t *)(self_bytes + n - 12);
    if (count == 0 || count > MAX_FILES || (uint64_t)table + count * 136ull > n) die("corrupt payload table");
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *t = self_bytes + table + 136 * i; Entry *e = &payload[i];
        memcpy(e->name, t, 63); e->name[63] = 0; e->off = *(uint32_t *)(t + 64); e->size = *(uint32_t *)(t + 68);
        memcpy(e->sha, t + 72, 64); e->sha[64] = 0;
        if ((uint64_t)e->off + e->size > table) die("corrupt payload entry");
        uint8_t h[32]; char hex[65]; twe_sha256(self_bytes + e->off, e->size, h); twe_hex(h, 32, hex);
        if (strcmp(hex, e->sha)) die("payload checksum mismatch: the installer is damaged");
    }
    npayload = count;
}

/* ---------- locating the game ---------- */
/* The folders to handle: one RetailExe\<version> folder given directly, or every build folder of a game folder. */
typedef struct { WCHAR dir[MAX_PATH]; const Build *b; } Target;
static Target targets[4]; static unsigned ntargets;
/* A folder's build: the one whose code layout the executable has, else the one the folder is named after. */
static const Build *pick_build(const WCHAR *exe, const WCHAR *folder) {
    char c[65], f[65];
    for (unsigned i = 0; i < NBUILDS; i++) if (builds[i].identify(exe, c, f, NULL) == builds[i].kind) return &builds[i];
    size_t lb = wcslen(folder);
    for (unsigned i = 0; i < NBUILDS; i++) {
        size_t ls = wcslen(builds[i].subdir);
        if (lb >= ls && !_wcsicmp(folder + lb - ls, builds[i].subdir)) return &builds[i];
    }
    return &builds[0];
}
static int try_dir(const WCHAR *in) {
    WCHAR base[MAX_PATH], p[MAX_PATH]; size_t n;
    swprintf(base, MAX_PATH, L"%ls", in); n = wcslen(base);
    while (n && (base[n - 1] == L'\\' || base[n - 1] == L'/')) base[--n] = 0;
    ntargets = 0;
    swprintf(p, MAX_PATH, L"%ls\\" TWE_EXE_NAME_W, base);
    if (exists(p)) {                       /* the folder itself */
        swprintf(targets[0].dir, MAX_PATH, L"%ls\\", base); targets[0].b = pick_build(p, base); ntargets = 1; return 1;
    }
    for (unsigned i = 0; i < NBUILDS; i++) {   /* the game folder: each build folder present */
        WCHAR d[MAX_PATH]; swprintf(d, MAX_PATH, L"%ls\\%ls", base, builds[i].subdir);
        swprintf(p, MAX_PATH, L"%ls\\" TWE_EXE_NAME_W, d);
        if (exists(p)) { swprintf(targets[ntargets].dir, MAX_PATH, L"%ls\\", d); targets[ntargets++].b = pick_build(p, d); }
    }
    return ntargets > 0;
}
static void use_target(unsigned i) { wcscpy(dir, targets[i].dir); cur = targets[i].b; }
static void find_game(const WCHAR *arg) {
    if (arg) { if (!try_dir(arg)) die(TWE_EXE_NAME " not found in the given folder or its RetailExe\\<version> folders"); return; }
    const WCHAR *keys[] = { L"SOFTWARE\\WOW6432Node\\Electronic Arts\\Electronic Arts\\" TWE_REG_KEY_W,
                            L"SOFTWARE\\Electronic Arts\\Electronic Arts\\" TWE_REG_KEY_W };
    for (unsigned i = 0; i < 2; i++) {
        WCHAR v[MAX_PATH]; DWORD sz = sizeof v;
        if (RegGetValueW(HKEY_LOCAL_MACHINE, keys[i], L"installpath", RRF_RT_REG_SZ, NULL, v, &sz) == ERROR_SUCCESS && try_dir(v)) return;
    }
    die(TWE_GAME_NAME " was not found in the registry; pass --path \"<game folder>\"");
}

/* ---------- manifest ---------- */
typedef struct { char kind[12]; char a[MAX_PATH], b[MAX_PATH], sha[65]; } Rec;
static Rec recs[64]; static unsigned nrecs;
static void rec(const char *kind, const char *a, const char *b, const char *sha) {
    if (nrecs >= 64) die("too many manifest records");
    Rec *r = &recs[nrecs++]; snprintf(r->kind, sizeof r->kind, "%s", kind); snprintf(r->a, sizeof r->a, "%s", a);
    snprintf(r->b, sizeof r->b, "%s", b ? b : "-"); snprintf(r->sha, sizeof r->sha, "%s", sha);
}
static int read_manifest(void) {
    WCHAR p[MAX_PATH]; path_of(p, MANIFEST); FILE *f = _wfopen(p, L"r"); nrecs = 0;
    if (!f) return 0;
    char line[1024];
    while (fgets(line, sizeof line, f) && nrecs < 64) {
        Rec r; if (sscanf(line, "%11s %259s %259s %64s", r.kind, r.a, r.b, r.sha) == 4) recs[nrecs++] = r;
    }
    fclose(f); return 1;
}
static void write_manifest(const char *canon) {
    WCHAR p[MAX_PATH], t[MAX_PATH]; path_of(p, MANIFEST); swprintf(t, MAX_PATH, L"%ls.tmp", p);
    FILE *f = _wfopen(t, L"w"); if (!f) die("cannot write the install manifest");
    fprintf(f, "# " TWE_PRODUCT " install manifest. Uninstall with " TWE_PRODUCT "Setup.exe uninstall. Do not edit.\n");
    fprintf(f, "version %s - -\nexe %s - %s\n", TWE_VERSION, TWE_EXE_NAME, canon);
    for (unsigned i = 0; i < nrecs; i++) fprintf(f, "%s %s %s %s\n", recs[i].kind, recs[i].a, recs[i].b, recs[i].sha);
    fclose(f);
    if (!MoveFileExW(t, p, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) die("cannot write the install manifest");
}

/* ---------- actions ---------- */
static void write_file(const WCHAR *final, const uint8_t *data, uint32_t n, const char *sha) {
    WCHAR t[MAX_PATH]; swprintf(t, MAX_PATH, L"%ls.twe-tmp", final);
    HANDLE f = CreateFileW(t, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD w = 0;
    if (f == INVALID_HANDLE_VALUE || !WriteFile(f, data, n, &w, NULL) || w != n || !FlushFileBuffers(f)) { if (f != INVALID_HANDLE_VALUE) CloseHandle(f); DeleteFileW(t); die("cannot write a file into the game folder (permissions? run as administrator)"); }
    CloseHandle(f);
    char got[65]; if (!file_sha(t, got) || strcmp(got, sha)) { DeleteFileW(t); die("written file does not verify"); }
    if (!MoveFileExW(t, final, MOVEFILE_WRITE_THROUGH)) { DeleteFileW(t); die("cannot place a file into the game folder"); }
}
static void move_verified(const WCHAR *from, const WCHAR *to, const char *sha) {
    if (!MoveFileExW(from, to, MOVEFILE_WRITE_THROUGH)) die("cannot move a file in the game folder");
    char got[65]; if (!file_sha(to, got) || strcmp(got, sha)) die("moved file does not verify");
}

/* ---------- the 4 GB (Large Address Aware) flag ----------
   Optional (install --laa, or a question in interactive install): sets bit 0x20 of the COFF
   characteristics of cnc3game.dat, the same two-byte edit as the familiar "4 GB patch". The file is
   written in place (two bytes), and its new SHA-256 must equal the one computed in memory beforehand.
   The manifest records the original and patched hashes; uninstall clears the bit only while the file is
   still exactly the patched one, and then verifies the original hash. A flag set by another tool is
   never touched. */
static uint8_t *read_all(const WCHAR *p, DWORD *n) {
    HANDLE f = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    DWORD sz = GetFileSize(f, NULL), got = 0; uint8_t *b = malloc(sz ? sz : 1);
    if (!b || !ReadFile(f, b, sz, &got, NULL) || got != sz) { free(b); b = NULL; }
    CloseHandle(f); *n = sz; return b;
}
/* The ini found before install (the player's own, or the one an earlier install left with the player's edits).
   After the new ini is written, every key of the old one is written into it: the player's values stay, keys
   that are new in this version appear with their defaults and comments, and the player's own extra keys are kept.
   Chain= is the installer's (it depends on the d3d9.dll it finds), so it is not copied. */
static uint8_t *old_ini; static DWORD old_ini_n;
static void read_old_ini(void) {
    WCHAR p[MAX_PATH]; path_of(p, TWE_PRODUCT_W L".ini");
    free(old_ini); old_ini = NULL; old_ini_n = 0;
    if (exists(p)) old_ini = read_all(p, &old_ini_n);
}
static unsigned merge_old_ini(const WCHAR *ini) {
    if (!old_ini || !old_ini_n) return 0;
    WCHAR tdir[MAX_PATH], tmp[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, tdir) || !GetTempFileNameW(tdir, L"twe", 0, tmp)) die("cannot create a temporary file to read the old ini");
    HANDLE f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); DWORD w = 0;
    if (f == INVALID_HANDLE_VALUE || !WriteFile(f, old_ini, old_ini_n, &w, NULL) || w != old_ini_n) { if (f != INVALID_HANDLE_VALUE) CloseHandle(f); DeleteFileW(tmp); die("cannot write a temporary copy of the old ini"); }
    CloseHandle(f);
    static WCHAR secs[16384], keys[32768]; unsigned kept = 0;
    secs[0] = 0; GetPrivateProfileSectionNamesW(secs, 16384, tmp);
    for (WCHAR *sn = secs; *sn; sn += wcslen(sn) + 1) {
        keys[0] = 0; GetPrivateProfileSectionW(sn, keys, 32768, tmp);
        for (WCHAR *k = keys; *k; k += wcslen(k) + 1) {
            if (*k == L';' || *k == L'#') continue;
            WCHAR *eq = wcschr(k, L'='); if (!eq) continue;
            size_t ln = (size_t)(eq - k); while (ln && (k[ln - 1] == L' ' || k[ln - 1] == L'\t')) ln--;
            if (!ln || ln >= 128) continue;
            WCHAR name[128]; wmemcpy(name, k, ln); name[ln] = 0;
            if (!_wcsicmp(sn, L"D3D9") && !_wcsicmp(name, L"Chain")) continue;
            WCHAR *v = eq + 1; while (*v == L' ' || *v == L'\t') v++;
            if (!WritePrivateProfileStringW(sn, name, v, ini)) { DeleteFileW(tmp); die("cannot copy your settings into the new " TWE_PRODUCT ".ini"); }
            kept++;
        }
    }
    WritePrivateProfileStringW(NULL, NULL, NULL, ini);
    DeleteFileW(tmp);
    return kept;
}

static long laa_offset(const uint8_t *b, DWORD n) {
    if (n < 0x40) return -1;
    uint32_t pe = *(const uint32_t *)(b + 0x3c);
    if ((uint64_t)pe + 24 > n || memcmp(b + pe, "PE\0\0", 4)) return -1;
    return (long)pe + 4 + 18;                       /* COFF header Characteristics */
}
static int exe_laa(const WCHAR *exe) {              /* 1 on, 0 off, -1 unreadable */
    DWORD n; uint8_t *b = read_all(exe, &n); if (!b) return -1;
    long o = laa_offset(b, n); int r = o < 0 ? -1 : (b[o] & 0x20) != 0; free(b); return r;
}
/* Sets (on=1) or clears the flag; `before` must be the file's current SHA-256. Fills `after`. */
static void exe_set_laa(const WCHAR *exe, int on, const char *before, char after[65]) {
    DWORD n; uint8_t *b = read_all(exe, &n); if (!b) die("cannot read " TWE_EXE_NAME);
    uint8_t h[32]; char hex[65]; twe_sha256(b, n, h); twe_hex(h, 32, hex);
    if (strcmp(hex, before)) die(TWE_EXE_NAME " changed while setup was running");
    long o = laa_offset(b, n); if (o < 0) die(TWE_EXE_NAME " is not a valid executable");
    uint8_t v[2] = { b[o], b[o + 1] };
    if (on) v[0] |= 0x20; else v[0] &= (uint8_t)~0x20;
    b[o] = v[0]; twe_sha256(b, n, h); twe_hex(h, 32, after); free(b);
    HANDLE f = CreateFileW(exe, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);   /* exclusive */
    if (f == INVALID_HANDLE_VALUE) die("cannot open " TWE_EXE_NAME " for writing (is the game running? permissions?)");
    DWORD w = 0;
    if (SetFilePointer(f, o, NULL, FILE_BEGIN) != (DWORD)o || !WriteFile(f, v, 2, &w, NULL) || w != 2 || !FlushFileBuffers(f)) {
        CloseHandle(f); die("writing the 4 GB flag failed; check " TWE_EXE_NAME " (" TWE_PRODUCT "Setup.exe status)");
    }
    CloseHandle(f);
    char got[65]; if (!file_sha(exe, got) || strcmp(got, after)) die(TWE_EXE_NAME " does not verify after the 4 GB flag change");
}

/* A 32-bit Windows executable (MZ, PE, i386, not a DLL): the only requirement on the game file. */
static int is_x86_exe(const WCHAR *p) {
    HANDLE f = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    uint8_t b[4096]; DWORD got = 0; int ok = ReadFile(f, b, sizeof b, &got, NULL); CloseHandle(f);
    if (!ok || got < 0x40 || b[0] != 'M' || b[1] != 'Z') return 0;
    uint32_t pe = *(uint32_t *)(b + 0x3c);
    if (pe > got - 24 || *(uint32_t *)(b + pe) != IMAGE_NT_SIGNATURE) return 0;
    uint16_t machine = *(uint16_t *)(b + pe + 4), flags = *(uint16_t *)(b + pe + 22);
    return machine == IMAGE_FILE_MACHINE_I386 && !(flags & IMAGE_FILE_DLL);
}
/* The other edition's known executable (canonical hash) is the one file refused besides non-executables: it is the
   wrong product for that game, not another build of this one. */
#ifdef TWE_GAME_KW
#  define OTHER_EDITION_SHA  "fb0cb9bbe40ad429743ddabe614150514fffa9ddbde1e091a7760e9ab8c21958"   /* TW 1.9 */
#  define OTHER_EDITION_HINT "the Tiberium Wars executable: install TWEngine for Tiberium Wars"
#else
#  define OTHER_EDITION_SHA  "42a95042f8be153cfe9594c21fc0fa7c9e44ff3221f59df0f3b49565e7f7e23a"   /* KW 1.2 */
#  define OTHER_EDITION_HINT "the Kane's Wrath executable: install KWEngine for Kane's Wrath"
#endif
#define OTHER_BUILD_NOTE "a build without the %s code layout: " \
    TWE_PRODUCT " installs, its engine features stay off on it (" TWE_PRODUCT ".log says so), and the Direct3D 9 chain and crash reports work"

static int status(void) {
    WCHAR exe[MAX_PATH]; char canon[65], file[65]; path_of(exe, TWE_EXE_NAME_W);
    int layout = has_layout(exe, canon, file), usable = is_x86_exe(exe);
    printf("Game folder (%s): %ls\n" TWE_EXE_NAME ": sha256 %s\n  canonical (LAA cleared) %s -> ", cur->title, dir, file, canon);
    if (!usable) printf("NOT a 32-bit Windows executable\n");
    else if (layout) printf("%s code layout (all engine features available)\n", cur->title);
    else { printf(OTHER_BUILD_NOTE, cur->title); printf("\n"); }
    WCHAR d[MAX_PATH]; path_of(d, L"d3d9.dll");
    int installed = read_manifest();
    printf(TWE_PRODUCT ": %s\n", installed ? "installed" : "not installed");
    int laa = exe_laa(exe), ours = 0;
    for (unsigned i = 0; installed && i < nrecs; i++) if (!strcmp(recs[i].kind, "laa")) ours = 1;
    printf("4 GB flag (Large Address Aware) in " TWE_EXE_NAME ": %s%s\n", laa < 0 ? "unknown" : laa ? "on" : "off",
           ours ? " (set by " TWE_PRODUCT "; uninstall clears it)" : "");
    if (exists(d)) printf("d3d9.dll present: %s\n", contains_marker(d) ? TWE_PRODUCT "" : "another Direct3D 9 wrapper");
    path_of(d, L"dinput8.dll");
    if (exists(d)) printf("dinput8.dll present: %s\n", contains_marker(d) ? TWE_PRODUCT " (Steam app-name region fix)" : "another program's");
    return usable;
}

static void uninstall_impl(int verbose);

static void install(void) {
    if (game_running()) die(TWE_GAME_NAME " is running; close it first");
    WCHAR exe[MAX_PATH]; char canon[65], file[65]; path_of(exe, TWE_EXE_NAME_W);
    if (!is_x86_exe(exe)) die("this " TWE_EXE_NAME " is not a 32-bit Windows executable");
    int layout = has_layout(exe, canon, file);
    if (!strcmp(canon, OTHER_EDITION_SHA)) die("this " TWE_EXE_NAME " is " OTHER_EDITION_HINT);
    read_old_ini();
    if (!layout) { printf("Note: this " TWE_EXE_NAME " is "); printf(OTHER_BUILD_NOTE, cur->title); printf(".\n"); }
    if (read_manifest()) {
        printf(TWE_PRODUCT " is already installed; it will be removed and installed again.\n");
        for (unsigned i = 0; i < nrecs; i++) if (!strcmp(recs[i].kind, "laa")) want_laa = 1;   /* keep that choice */
        if (!dry) {
            uninstall_impl(0);
            if (!is_x86_exe(exe)) die(TWE_EXE_NAME " is not a 32-bit Windows executable after removing the previous install");
            layout = has_layout(exe, canon, file);
        }
    }
    nrecs = 0;
    /* Plan */
    WCHAR d3d9[MAX_PATH], chained[MAX_PATH], bdir[MAX_PATH]; path_of(d3d9, L"d3d9.dll"); path_of(chained, CHAINED); path_of(bdir, BACKUP_DIR);
    int foreign_d3d9 = exists(d3d9) && !contains_marker(d3d9);
    if (foreign_d3d9 && exists(chained)) die("both d3d9.dll and d3d9_chained.dll exist; resolve that manually first");
    WCHAR di8[MAX_PATH], chained8[MAX_PATH]; path_of(di8, L"dinput8.dll"); path_of(chained8, CHAINED_DI8);
    int foreign_di8 = cur->fix && exists(di8) && !contains_marker(di8);
    if (foreign_di8 && exists(chained8)) die("both dinput8.dll and dinput8_chained.dll exist; resolve that manually first");
    printf("Plan:\n");
    if (foreign_d3d9) printf("  keep your existing d3d9.dll as d3d9_chained.dll and load it through " TWE_PRODUCT "\n");
    if (foreign_di8) printf("  keep your existing dinput8.dll as dinput8_chained.dll and load it through the startup fix\n");
    for (unsigned i = 0; i < npayload; i++) {
        const char *tn = target_name(payload[i].name); if (!tn) continue;
        WCHAR n[MAX_PATH], p[MAX_PATH]; wide(tn, n); path_of(p, n);
        int kept = (!_wcsicmp(n, L"d3d9.dll") && foreign_d3d9) || (!_wcsicmp(n, L"dinput8.dll") && foreign_di8);
        if (exists(p) && !kept) {
            WCHAR b[MAX_PATH]; swprintf(b, MAX_PATH, L"%ls\\%ls", bdir, n);
            if (exists(b)) die("a backup with the same name already exists in " TWE_PRODUCT "_backup; resolve that manually first");
            printf("  back up existing %s to %ls\\\n", tn, BACKUP_DIR);
        }
        printf("  add %s\n", tn);
    }
    int laa_now = exe_laa(exe), do_laa = 0;
    /* The 4 GB flag was tested on the build's own engine only: another build's file is left as it is. */
    if (!layout && laa_now == 0 && want_laa) printf("  the 4 GB flag is left off: it has only been tested on the %s engine\n", cur->title);
    if (layout && laa_now == 0) {
        if (want_laa) do_laa = 1;
        else if (!yes && !dry) {
            printf("\nThe game can use only 2 GB of memory: big battles and large mods can crash with \"Out of memory\".\n"
                   "The 4 GB flag (one bit in " TWE_EXE_NAME ", the usual \"4 GB patch\") lets it use up to 4 GB on 64-bit Windows.\n"
                   "Tools that check the exact file hash of " TWE_EXE_NAME " may stop recognising it. Uninstall clears it again.\n");
            printf("Also set the 4 GB flag? [y/N] "); fflush(stdout); char c = answer();
            do_laa = c == 'y' || c == 'Y';
        }
    }
    if (do_laa) printf("  set the 4 GB flag in " TWE_EXE_NAME " (two bytes; uninstall restores the original file)\n");
    else if (want_laa && laa_now == 1) printf("  the 4 GB flag is already on (left as it is)\n");
    if (old_ini) printf("  keep your settings from the existing " TWE_PRODUCT ".ini (new switches are added with their defaults)\n");
    printf("  write %ls (the record used by uninstall)\n", MANIFEST);
    if (dry) { printf("Dry run: nothing changed.\n"); return; }
    if (!ask("Install " TWE_PRODUCT " now?")) { printf("Cancelled.\n"); return; }
    /* Apply */
    if (foreign_d3d9) {
        char sha[65]; if (!file_sha(d3d9, sha)) die("cannot read the existing d3d9.dll");
        move_verified(d3d9, chained, sha); rec("moved", "d3d9.dll", "d3d9_chained.dll", sha);
        write_manifest(canon);
    }
    if (foreign_di8) {
        char sha[65]; if (!file_sha(di8, sha)) die("cannot read the existing dinput8.dll");
        move_verified(di8, chained8, sha); rec("moved", "dinput8.dll", "dinput8_chained.dll", sha);
        write_manifest(canon);
    }
    for (unsigned i = 0; i < npayload; i++) {
        const char *tn = target_name(payload[i].name); if (!tn) continue;
        WCHAR n[MAX_PATH], p[MAX_PATH]; wide(tn, n); path_of(p, n);
        if (exists(p)) {
            char sha[65]; if (!file_sha(p, sha)) die("cannot read an existing file");
            CreateDirectoryW(bdir, NULL);
            WCHAR b[MAX_PATH]; swprintf(b, MAX_PATH, L"%ls\\%ls", bdir, n);
            if (exists(b)) die("a backup with the same name already exists in " TWE_PRODUCT "_backup; resolve that manually first");
            move_verified(p, b, sha);
            char bn[MAX_PATH]; snprintf(bn, sizeof bn, TWE_PRODUCT "_backup\\%s", tn); rec("backup", tn, bn, sha);
            write_manifest(canon);
        }
        write_file(p, self_bytes + payload[i].off, payload[i].size, payload[i].sha);
        if (foreign_d3d9 && !_wcsicmp(n, TWE_PRODUCT_W L".ini")) {
            if (!WritePrivateProfileStringW(L"D3D9", L"Chain", CHAINED, p)) die("cannot set Chain= in " TWE_PRODUCT ".ini");
            WritePrivateProfileStringW(NULL, NULL, NULL, p);
        }
        if (!_wcsicmp(n, TWE_PRODUCT_W L".ini")) { unsigned k = merge_old_ini(p); if (k) printf("Kept %u setting(s) from your previous " TWE_PRODUCT ".ini.\n", k); }
        char sha[65]; if (!file_sha(p, sha)) die("cannot verify an installed file");
        rec("installed", tn, NULL, sha);
        write_manifest(canon);
    }
    if (do_laa) {
        char after[65]; exe_set_laa(exe, 1, file, after);
        rec("laa", TWE_EXE_NAME, file, after);
        write_manifest(canon);
        printf("4 GB flag set (" TWE_EXE_NAME " sha256 %s).\n", after);
    }
    printf("Installed. To undo: " TWE_PRODUCT "Setup.exe uninstall\n");
}

static void uninstall_impl(int verbose) {
    if (!read_manifest()) { if (verbose) printf(TWE_PRODUCT " is not installed (no %ls).\n", MANIFEST); return; }
    /* Pre-flight: everything must be as recorded before anything is touched. */
    for (unsigned i = 0; i < nrecs; i++) {
        WCHAR a[MAX_PATH], b[MAX_PATH], pa[MAX_PATH], pb[MAX_PATH]; wide(recs[i].a, a); wide(recs[i].b, b); path_of(pa, a); path_of(pb, b);
        char sha[65];
        if (!strcmp(recs[i].kind, "installed") && exists(pa) && !_wcsicmp(a, L"d3d9.dll") && !contains_marker(pa))
            die("d3d9.dll was replaced by another program since " TWE_PRODUCT " was installed; remove or rename it first");
        if (!strcmp(recs[i].kind, "installed") && exists(pa) && !_wcsicmp(a, L"dinput8.dll") && !contains_marker(pa))
            die("dinput8.dll was replaced by another program since " TWE_PRODUCT " was installed; remove or rename it first");
        if ((!strcmp(recs[i].kind, "moved") || !strcmp(recs[i].kind, "backup")) && (!file_sha(pb, sha) || strcmp(sha, recs[i].sha)))
            die("a saved original file is missing or changed; uninstall stopped to keep it safe");
    }
    /* A layer installed after TWEngine and loaded through it (the separate TWD3D12 package puts itself
       in as TWD3D12.dll + Chain=) is not TWEngine's file: it stays, and goes back to d3d9.dll below. */
    WCHAR chain[MAX_PATH] = L"", ini[MAX_PATH], chain_p[MAX_PATH] = L"";
    path_of(ini, TWE_PRODUCT_W L".ini"); GetPrivateProfileStringW(L"D3D9", L"Chain", L"", chain, MAX_PATH, ini);
    int hand_back = 0;
    if (chain[0] && _wcsicmp(chain, CHAINED) && !wcschr(chain, L'\\') && !wcschr(chain, L'/')) {
        path_of(chain_p, chain);
        HANDLE f = CreateFileW(chain_p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            DWORD n = GetFileSize(f, NULL), got = 0; char *b = malloc(n + 1);
            if (b && ReadFile(f, b, n, &got, NULL)) for (DWORD i = 0; i + 15 <= got && !hand_back; i++) hand_back = !memcmp(b + i, TWE_D3D12_PRODUCT "_Version", 15);
            free(b); CloseHandle(f);
        }
    }
    if (dry) { printf("Dry run: would remove " TWE_PRODUCT " and restore %u saved file(s)%s.\n", nrecs, hand_back ? "; the chained Direct3D 12 layer would become d3d9.dll" : ""); return; }
    if (verbose && !ask("Uninstall " TWE_PRODUCT " now?")) { printf("Cancelled.\n"); exit(0); }
    for (unsigned i = 0; i < nrecs; i++) if (!strcmp(recs[i].kind, "installed")) {
        WCHAR a[MAX_PATH], pa[MAX_PATH]; wide(recs[i].a, a); path_of(pa, a);
        if (exists(pa) && !DeleteFileW(pa)) die("cannot delete an installed file (is the game running?)");
    }
    for (unsigned i = nrecs; i-- > 0;) if (!strcmp(recs[i].kind, "moved") || !strcmp(recs[i].kind, "backup")) {
        WCHAR a[MAX_PATH], b[MAX_PATH], pa[MAX_PATH], pb[MAX_PATH]; wide(recs[i].a, a); wide(recs[i].b, b); path_of(pa, a); path_of(pb, b);
        move_verified(pb, pa, recs[i].sha);
    }
    for (unsigned i = 0; i < nrecs; i++) if (!strcmp(recs[i].kind, "laa")) {
        WCHAR exe[MAX_PATH]; path_of(exe, TWE_EXE_NAME_W); char cur[65], after[65];
        if (!file_sha(exe, cur)) { printf("Note: " TWE_EXE_NAME " could not be read; the 4 GB flag was left as it is.\n"); continue; }
        if (!strcmp(cur, recs[i].b)) continue;                      /* already the original (e.g. restored by Steam) */
        if (strcmp(cur, recs[i].sha)) { printf("Note: " TWE_EXE_NAME " changed since " TWE_PRODUCT " set the 4 GB flag (game update?); it was left as it is.\n"); continue; }
        exe_set_laa(exe, 0, cur, after);
        if (strcmp(after, recs[i].b)) die(TWE_EXE_NAME " does not match its original hash after clearing the 4 GB flag");
        if (verbose) printf("4 GB flag cleared; " TWE_EXE_NAME " is the original file again (verified).\n");
    }
    WCHAR p[MAX_PATH]; path_of(p, L"d3d9.dll");
    if (hand_back && !exists(p)) {
        if (!MoveFileExW(chain_p, p, MOVEFILE_WRITE_THROUGH)) die("cannot rename the chained Direct3D 12 layer to d3d9.dll");
        if (verbose) printf("The Direct3D 12 layer that " TWE_PRODUCT " was loading (%ls) stays installed, now as d3d9.dll.\n", chain);
    }
    path_of(p, BACKUP_DIR); RemoveDirectoryW(p);           /* only if empty */
    path_of(p, TWE_PRODUCT_W L".log"); DeleteFileW(p);
    path_of(p, TWE_PRODUCT_W L"_startup.log"); DeleteFileW(p);
    path_of(p, MANIFEST); DeleteFileW(p);
    if (verbose) printf("Uninstalled; original files restored and verified. Profile reports (" TWE_PRODUCT "_profile_*.txt), if any, were left in place.\n");
}

int wmain(int argc, WCHAR **argv) {
    const WCHAR *cmd = NULL, *path = NULL;
    for (int i = 1; i < argc; i++) {
        if (!wcscmp(argv[i], L"--path") && i + 1 < argc) path = argv[++i];
        else if (!wcscmp(argv[i], L"--yes")) yes = 1;
        else if (!wcscmp(argv[i], L"--dry-run")) dry = 1;
        else if (!wcscmp(argv[i], L"--laa")) want_laa = 1;
        else if (!cmd) cmd = argv[i];
        else { printf("Unknown argument.\n"); return 2; }
    }
    printf(TWE_PRODUCT " %s setup\n", TWE_VERSION);
    load_payload();
    find_game(path);
    if (!cmd) {
        for (unsigned i = 0; i < ntargets; i++) { use_target(i); if (i) printf("\n"); status(); }
        printf("\n[I]nstall, [U]ninstall or [Q]uit? "); fflush(stdout);
        char c = answer();
        cmd = (c == 'i' || c == 'I') ? L"install" : (c == 'u' || c == 'U') ? L"uninstall" : L"quit";
    }
    int rc = 0;
    if (!wcscmp(cmd, L"uninstall") && game_running()) die(TWE_GAME_NAME " is running; close it first");
    for (unsigned i = 0; i < ntargets; i++) {
        use_target(i);
        if (ntargets > 1) printf("%s== %s: %ls\n", i ? "\n" : "", cur->title, dir);
        if (!wcscmp(cmd, L"status")) { if (!status()) rc = 1; }
        else if (!wcscmp(cmd, L"install")) install();
        else if (!wcscmp(cmd, L"uninstall")) uninstall_impl(1);
    }
    return rc;
}

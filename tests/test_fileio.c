/* File-I/O counters (src/fileio.c + src/iat.c), hooked into this test program's own import table the way
   they are hooked into the game's: the data read, the return values and the last-error values must be
   exactly what Windows and the C runtime give without the hooks, and the counters must be exact. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "twe.h"

WCHAR twe_dir[MAX_PATH]; DWORD twe_main_tid;
void twe_log(const char *fmt, ...) { (void)fmt; }

static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

enum { CREATEA, CREATEW, READFILE, SETPTR, FOPEN, FREAD, FSEEK };
static unsigned long long c0[TWE_FIO_NCTR], c1[TWE_FIO_NCTR];
static unsigned long long d(int api, int th, int what) { int k = api * 6 + th * 3 + what; return c1[k] - c0[k]; }
static unsigned long long h(int th, int b) { int k = TWE_FIO_NAPI * 6 + th * TWE_FIO_NHIST + b; return c1[k] - c0[k]; }

static unsigned char data[100000];
static DWORD WINAPI other_thread(void *p) {
    HANDLE f = CreateFileA((const char *)p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    unsigned char b[300]; DWORD got = 0; ReadFile(f, b, sizeof b, &got, NULL); CloseHandle(f);
    return got == sizeof b && !memcmp(b, data, sizeof b);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    twe_main_tid = GetCurrentThreadId();
    for (unsigned i = 0; i < sizeof data; i++) data[i] = (unsigned char)(i * 2654435761u >> 13);
    const char *path = "fileio_test.bin";
    HANDLE w = CreateFileW(L"fileio_test.bin", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); DWORD wr;
    WriteFile(w, data, sizeof data, &wr, NULL); CloseHandle(w);

    CHECK(twe_fileio_snapshot(c0) == 0, "not installed: snapshot reports nothing");
    int n = twe_fileio_install_for(GetModuleHandleW(NULL));
    CHECK(n >= 4, "import slots hooked in the test program (%d)", n);
    CHECK(twe_fileio_install_for(GetModuleHandleW(NULL)) == 0, "second install is a no-op");
    CHECK(twe_fileio_snapshot(c0) == TWE_FIO_NAPI, "installed: snapshot works");

    /* kernel32 path */
    SetLastError(0);
    HANDLE bad = CreateFileA("no_such_file_here.bin", GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
    CHECK(bad == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_NOT_FOUND, "failed CreateFileA: same result and last error (%lu)", GetLastError());
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    CHECK(f != INVALID_HANDLE_VALUE, "CreateFileA opens the file");
    static const DWORD sizes[] = { 10, 64, 65, 500, 5000, 60000, 34361 };
    unsigned char buf[70000]; DWORD pos = 0, total = 0; int same = 1;
    for (unsigned i = 0; i < sizeof sizes / sizeof *sizes; i++) {
        DWORD got = 0; SetLastError(1234);
        BOOL ok = ReadFile(f, buf, sizes[i], &got, NULL);
        if (!ok || got != sizes[i] || memcmp(buf, data + pos, got) || GetLastError() != 1234) same = 0;
        pos += got; total += got;
    }
    CHECK(same && pos == sizeof data, "ReadFile: same bytes, same counts, last error untouched on success");
    DWORD got = 1; BOOL ok = ReadFile(f, buf, 100, &got, NULL);
    CHECK(ok && got == 0, "ReadFile at end of file: TRUE with 0 bytes");
    DWORD np = SetFilePointer(f, 12345, NULL, FILE_BEGIN);
    CHECK(np == 12345, "SetFilePointer: same return value");
    ok = ReadFile(f, buf, 1000, &got, NULL);
    CHECK(ok && got == 1000 && !memcmp(buf, data + 12345, 1000), "ReadFile after seek: same bytes");
    CloseHandle(f);
    SetLastError(0);
    ok = ReadFile(INVALID_HANDLE_VALUE, buf, 10, &got, NULL);
    CHECK(!ok && GetLastError() == ERROR_INVALID_HANDLE, "failed ReadFile: same result and last error (%lu)", GetLastError());

    HANDLE t = CreateThread(NULL, 0, other_thread, (void *)path, 0, NULL); DWORD tr = 0;
    WaitForSingleObject(t, INFINITE); GetExitCodeThread(t, &tr); CloseHandle(t);
    CHECK(tr == 1, "other thread read correctly");

    /* C runtime path */
    FILE *cf = fopen(path, "rb");
    CHECK(cf != NULL, "fopen opens the file");
    size_t r1 = fread(buf, 1, 4000, cf);
    int s1 = fseek(cf, 50000, SEEK_SET);
    size_t r2 = fread(buf + 4000, 10, 300, cf);
    CHECK(r1 == 4000 && s1 == 0 && r2 == 300 && !memcmp(buf, data, 4000) && !memcmp(buf + 4000, data + 50000, 3000), "fread/fseek: same results and bytes");
    fclose(cf);
    CHECK(fopen("no_such_file_here.bin", "rb") == NULL, "failed fopen: NULL");

    twe_fileio_snapshot(c1);
    CHECK(d(CREATEA, 0, 0) == 2 && d(CREATEA, 1, 0) == 1, "CreateFileA calls: 2 main, 1 other (%llu, %llu)", d(CREATEA, 0, 0), d(CREATEA, 1, 0));
    CHECK(d(READFILE, 0, 0) == 10 && d(READFILE, 0, 1) == total + 1000, "ReadFile main: 10 calls, %lu bytes (%llu, %llu)", total + 1000, d(READFILE, 0, 0), d(READFILE, 0, 1));
    CHECK(d(READFILE, 1, 0) == 1 && d(READFILE, 1, 1) == 300, "ReadFile other thread: 1 call, 300 bytes");
    CHECK(d(SETPTR, 0, 0) == 1, "SetFilePointer: 1 call");
    CHECK(d(READFILE, 0, 2) > 0, "ReadFile time accumulated");
    int crt = d(FREAD, 0, 0) > 0;
    if (crt) {
        CHECK(d(FOPEN, 0, 0) == 2 && d(FREAD, 0, 0) == 2 && d(FREAD, 0, 1) == 7000 && d(FSEEK, 0, 0) == 1, "C runtime: 2 fopen, 2 fread (7000 bytes), 1 fseek");
    } else printf("SKIP C runtime counters (this test program does not import fopen/fread by name)\n");
    /* histogram: ReadFile sizes 10,64 | 65,500 | - | 5000,60000,34361? no: 34361 <= 64K ; 1000 <=4K ; 0 (EOF) <=64 ; 0 (failed) <=64 */
    unsigned long long want0 = 4 + (crt ? 0 : 0), want1 = 2, want2 = 1 + (crt ? 2 : 0), want3 = 3 + (crt ? 0 : 0);
    CHECK(h(0, 0) == want0 && h(0, 1) == want1 && h(0, 2) == want2 && h(0, 3) == want3 && h(0, 4) == 0 && h(0, 5) == 0,
          "read-size histogram main: %llu %llu %llu %llu %llu %llu", h(0, 0), h(0, 1), h(0, 2), h(0, 3), h(0, 4), h(0, 5));
    CHECK(h(1, 1) == 1, "read-size histogram other thread: one read <=512");

    DeleteFileW(L"fileio_test.bin");
    printf(failures ? "%d FAILED\n" : "ALL PASSED\n", failures);
    return failures != 0;
}

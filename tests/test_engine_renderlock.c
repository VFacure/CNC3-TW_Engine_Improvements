/* FastRenderLock (src/renderlock.c) on the real engine code: the engine's own lock (0x425013) and
   unlock (0x42AF0E) functions run in place in the engine-image host, first on the kernel mutex,
   then with the call sites redirected. Checks: byte-exact patch, carried-over depth, recursion,
   mutual exclusion across threads, the engine's bookkeeping, timeout and non-owner release
   semantics; and measures the cost of one lock/unlock pair before and after. Skips when the
   sandbox copy of the engine is absent. */
#include <stdio.h>
#include <string.h>
#include "engine_image.h"
#include "twe.h"

void twe_log(const char *fmt, ...) { (void)fmt; }
DWORD twe_main_tid;
int twe_renderlock_install(void);

static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static void (*eng_lock)(void) = (void (*)(void))TWE_S_RL_LOCK_FN;
static unsigned char (*eng_unlock)(void) = (unsigned char (*)(void))TWE_S_RL_UNLOCK_FN;
#define COUNTER (*(volatile LONG *)TWE_S_RL_COUNTER)
#define OWNER   (*(volatile DWORD *)TWE_S_RL_OWNER)

static volatile LONG inside, overlap, shared;
enum { ITER = 20000, THREADS = 4 };
static DWORD WINAPI worker(void *p) {
    (void)p;
    for (int i = 0; i < ITER; i++) {
        eng_lock(); eng_lock();
        if (InterlockedIncrement(&inside) != 1) InterlockedIncrement(&overlap);
        LONG v = shared; YieldProcessor(); shared = v + 1;     /* non-atomic on purpose */
        InterlockedDecrement(&inside);
        eng_unlock(); eng_unlock();
    }
    return 0;
}
static int run_threads(void) {
    HANDLE t[THREADS]; shared = 0; overlap = 0;
    for (int i = 0; i < THREADS; i++) t[i] = CreateThread(NULL, 0, worker, NULL, 0, NULL);
    WaitForMultipleObjects(THREADS, t, TRUE, INFINITE);
    for (int i = 0; i < THREADS; i++) CloseHandle(t[i]);
    return shared == THREADS * ITER && overlap == 0;
}
static double ns_per_pair(void) {
    LARGE_INTEGER f, a, b; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
    for (int i = 0; i < 200000; i++) { eng_lock(); eng_unlock(); }
    QueryPerformanceCounter(&b);
    return (double)(b.QuadPart - a.QuadPart) * 1e9 / (double)f.QuadPart / 200000.0;
}

static HANDLE held_evt, go_evt;
static DWORD WINAPI holder(void *p) { (void)p; eng_lock(); SetEvent(held_evt); WaitForSingleObject(go_evt, INFINITE); eng_unlock(); return 0; }

int main(void) {
    int rc = ei_child(); if (rc >= 0) return rc;
    const char *path = ei_default_path();
    uint8_t *img = ei_load(path);
    if (!img) { FILE *f = fopen(path, "rb"); if (f) { fclose(f); return 1; } return 0; }
    /* call dword ptr [IAT WaitForSingleObject] / [IAT ReleaseMutex] (TW 1.9: 0xA281B8 / 0xA2814C) */
    uint8_t w0[6] = { 0xFF, 0x15 }, r0[6] = { 0xFF, 0x15 };
    uint32_t wi = TWE_S_RL_WAIT_IAT, ri = TWE_S_RL_RELEASE_IAT; memcpy(w0 + 2, &wi, 4); memcpy(r0 + 2, &ri, 4);
    CHECK(!memcmp((void *)TWE_S_RL_WAIT_CALL, w0, 6) && !memcmp((void *)TWE_S_RL_RELEASE_CALL, r0, 6), TWE_GAME_SHORT " call sites at %08x / %08x", TWE_S_RL_WAIT_CALL, TWE_S_RL_RELEASE_CALL);

    /* What the engine does at 0x4379F3..0x437A07: init the critical section, create the mutex, lock. */
    InitializeCriticalSection((CRITICAL_SECTION *)TWE_S_RL_CS);
    *(HANDLE *)TWE_S_RL_HANDLE = CreateMutexA(NULL, FALSE, NULL);
    eng_lock();
    CHECK(COUNTER == 1 && OWNER == GetCurrentThreadId(), "engine lock taken at start-up (depth %ld)", COUNTER);

    double before = ns_per_pair();
    eng_unlock();
    CHECK(run_threads(), "original kernel mutex: %d threads x %d nested pairs, exclusive", THREADS, ITER);
    eng_lock();

    twe_exe_kind = TWE_EXE_GAME;
    CHECK(twe_renderlock_install() == 1, "install with depth 1 held by this thread");
    uint32_t wcell, rcell; memcpy(&wcell, (void *)(TWE_S_RL_WAIT_CALL + 2), 4); memcpy(&rcell, (void *)(TWE_S_RL_RELEASE_CALL + 2), 4);
    CHECK(wcell != TWE_S_RL_WAIT_IAT && rcell != TWE_S_RL_RELEASE_IAT && *(uint8_t *)TWE_S_RL_WAIT_CALL == 0xFF && *(uint8_t *)(TWE_S_RL_WAIT_CALL + 1) == 0x15,
          "only the two 4-byte operands changed");
    CHECK(twe_renderlock_install() == 0, "second install refused (sites already patched)");

    eng_lock();
    CHECK(COUNTER == 2, "recursion under the fast lock (engine counter %ld)", COUNTER);
    CHECK(eng_unlock() == 0 && COUNTER == 1, "inner unlock keeps the lock");
    double after = ns_per_pair();
    CHECK(eng_unlock() == 1 && COUNTER == 0, "outermost unlock frees it (carried depth released)");
    CHECK(run_threads(), "fast lock: %d threads x %d nested pairs, exclusive, no lost update", THREADS, ITER);
    CHECK(COUNTER == 0, "engine bookkeeping balanced after the threads");

    typedef DWORD (WINAPI *WaitFn)(HANDLE, DWORD); typedef BOOL (WINAPI *RelFn)(HANDLE);
    WaitFn fw = *(WaitFn *)(uintptr_t)wcell; RelFn fr = *(RelFn *)(uintptr_t)rcell;
    held_evt = CreateEventA(NULL, FALSE, FALSE, NULL); go_evt = CreateEventA(NULL, FALSE, FALSE, NULL);
    HANDLE th = CreateThread(NULL, 0, holder, NULL, 0, NULL);
    WaitForSingleObject(held_evt, INFINITE);
    DWORD t0 = GetTickCount(); DWORD r = fw(NULL, 60); DWORD dt = GetTickCount() - t0;
    CHECK(r == WAIT_TIMEOUT && dt >= 50 && dt < 1000, "contended wait times out like the mutex (%lu ms)", dt);
    SetLastError(0);
    CHECK(!fr(NULL) && GetLastError() == ERROR_NOT_OWNER, "release by a non-owner fails with ERROR_NOT_OWNER");
    SetEvent(go_evt); WaitForSingleObject(th, INFINITE); CloseHandle(th);
    CHECK(fw(NULL, 60) == WAIT_OBJECT_0 && fr(NULL), "lock free again after the holder released it");

    printf("INFO lock+unlock pair: kernel mutex %.0f ns, fast lock %.0f ns\n", before, after);
    CHECK(after < before, "fast lock is cheaper than the kernel mutex");
    printf(failures ? "FAILED (%d)\n" : "ALL PASSED\n", failures);
    return failures != 0;
}

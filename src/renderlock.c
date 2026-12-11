/* FastRenderLock: the engine guards its Direct3D calls with an unnamed kernel mutex
   (CreateMutexA at 0x4379FC, handle in 0xBE0F24). Lock (0x425013) is WaitForSingleObject(m, 20000),
   unlock (0x42AF0E) is ReleaseMutex(m); each is a WoW64 system call, thousands per frame.
   The handle is referenced in exactly three places (create, wait, release; docs/RENDER_LOCK.md),
   so redirecting the two call sites to a user-mode lock with the same semantics removes the
   kernel round trips without touching anything else:
     - recursive, owned by one thread;
     - wait with a timeout: returns WAIT_OBJECT_0 when acquired, WAIT_TIMEOUT when not;
     - release by a thread that does not own it fails (FALSE, ERROR_NOT_OWNER), like ReleaseMutex.
   Only the operands of the two `call dword ptr [IAT]` instructions change (4 bytes each); the
   engine's own bookkeeping around them (owner, counter, critical section) runs unchanged.
   Rendering-side only: the lock orders D3D calls, it does not feed the simulation. */
#include "twe.h"
#include <string.h>

static CRITICAL_SECTION cs;
static volatile DWORD owner;    /* thread id holding the lock, 0 = free */
static LONG rec;                /* recursion depth of the owner (touched by the owner only) */

static DWORD WINAPI fast_wait(HANDLE h, DWORD ms) {
    (void)h;
    DWORD me = GetCurrentThreadId();
    if (owner == me) { rec++; return WAIT_OBJECT_0; }
    if (!TryEnterCriticalSection(&cs)) {
        if (ms == INFINITE) EnterCriticalSection(&cs);
        else {
            DWORD t0 = GetTickCount(); unsigned spins = 0;
            for (;;) {
                if (TryEnterCriticalSection(&cs)) break;
                if (GetTickCount() - t0 >= ms) return WAIT_TIMEOUT;
                if (++spins < 64) YieldProcessor(); else Sleep(spins < 1024 ? 0 : 1);
            }
        }
    }
    owner = me; rec = 1;
    return WAIT_OBJECT_0;
}

static BOOL WINAPI fast_release(HANDLE h) {
    (void)h;
    if (owner != GetCurrentThreadId()) { SetLastError(ERROR_NOT_OWNER); return FALSE; }
    if (--rec == 0) { owner = 0; LeaveCriticalSection(&cs); }
    return TRUE;
}

/* The call sites read their target through these cells (call dword ptr [cell]). */
static void *cell_wait = (void *)fast_wait;
static void *cell_release = (void *)fast_release;

typedef struct {
    uintptr_t wait_call, release_call;   /* FF 15 <iat> */
    uint32_t  wait_iat, release_iat;
    uintptr_t handle, counter, owner;    /* engine globals */
} Sites;
static const Sites game_sites = { TWE_S_RL_WAIT_CALL, TWE_S_RL_RELEASE_CALL, TWE_S_RL_WAIT_IAT, TWE_S_RL_RELEASE_IAT,
                                  TWE_S_RL_HANDLE, TWE_S_RL_COUNTER, TWE_S_RL_OWNER };

static int site_ok(uintptr_t at, uint32_t iat) {
    const uint8_t *p = (const uint8_t *)at; uint32_t v; memcpy(&v, p + 2, 4);
    return p[0] == 0xFF && p[1] == 0x15 && v == iat;
}
static void put32(uintptr_t at, uint32_t v) {
    DWORD old; VirtualProtect((void *)at, 4, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void *)at, &v, 4);
    VirtualProtect((void *)at, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)at, 4);
}

/* Installs on the calling thread. The engine has already created and taken the kernel mutex
   (it locks right after creating it), so the current holder's depth is carried over: the kernel
   mutex then stays owned by that thread for good and nobody waits on it again.
   Returns 1 installed, 0 skipped (reason logged). */
int twe_renderlock_install(void) {
    const Sites *s = &game_sites;
    if (twe_exe_kind != TWE_EXE_GAME) { twe_log("FastRenderLock: unknown exe, not installed"); return 0; }
    if (!site_ok(s->wait_call, s->wait_iat) || !site_ok(s->release_call, s->release_iat)) {
        twe_log("FastRenderLock: call sites differ from TW 1.9 (already patched?), not installed"); return 0;
    }
    LONG depth = *(volatile LONG *)s->counter; DWORD holder = *(volatile DWORD *)s->owner, me = GetCurrentThreadId();
    if (depth < 0 || (depth > 0 && holder != me)) {
        twe_log("FastRenderLock: lock held by thread %lu (depth %ld), not installed", holder, depth); return 0;
    }
    InitializeCriticalSectionAndSpinCount(&cs, 4000);
    if (depth > 0) { EnterCriticalSection(&cs); owner = me; rec = depth; }
    put32(s->wait_call + 2, (uint32_t)(uintptr_t)&cell_wait);
    put32(s->release_call + 2, (uint32_t)(uintptr_t)&cell_release);
    twe_log("FastRenderLock: installed (carried depth %ld from thread %lu)", depth, holder);
    return 1;
}

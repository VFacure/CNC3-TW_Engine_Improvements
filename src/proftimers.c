/* The profiler's frame-work and tick-cost timers (see proftimers.h). Observation only: the wrapper calls the
   same Sleep import with the same argument, and the tick timer only reads QPC and the logic frame counter. */
#include "proftimers.h"
#include <string.h>

const uint8_t pt_limiter_bytes[PT_LIMITER_LEN] = {
    0x6a, 0x00,                               /* push 0                  */
    0xff, 0x15, 0x0c, 0x82, 0xa2, 0x00,       /* call [Sleep]            */
    0xe8, 0x7a, 0xb6, 0x00, 0x00,             /* call timer (0x63A5BC)   */
    0x8b, 0xd8,                               /* mov ebx, eax            */
    0x2b, 0x05, 0x30, 0x11, 0xc1, 0x00,       /* sub eax, [last]         */
    0x3b, 0xc7,                               /* cmp eax, edi            */
    0x72, 0xe7,                               /* jb loop                 */
};

/* The bytes are compared except the three fields a relink moves (TW 1.10): the Sleep import slot (4..7), the
   timer call's displacement (9..12) and the "last" global (17..20). The caller checks that the slot is Sleep's. */
int pt_limiter_match(const uint8_t *site) {
    for (unsigned i = 0; i < PT_LIMITER_LEN; i++)
        if (!((i >= 4 && i <= 7) || (i >= 9 && i <= 12) || (i >= 17 && i <= 20)) && site[i] != pt_limiter_bytes[i]) return 0;
    return 1;
}

int pt_limiter_patch(uint8_t *site, void *wrapper, void ***iat_slot) {
    if (!pt_limiter_match(site)) return 0;
    if (iat_slot) *iat_slot = *(void ***)(site + 4);
    uint8_t *call = site + 2;
    int32_t rel = (int32_t)((uintptr_t)wrapper - ((uintptr_t)call + 5));
    uint8_t p[6] = { 0xe8, 0, 0, 0, 0, 0x90 };
    memcpy(p + 1, &rel, 4);
    memcpy(call, p, 6);
    return 1;
}

/* ---- limiter wait ---- */
static void **sleep_slot;
static volatile LONG64 wait_acc;
static volatile LONG cur_seq;
static LONG last_seq;
static LONGLONG last_ret;
static LONGLONG qpc(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }

void pt_set_sleep_slot(void **slot) { sleep_slot = slot; }

void WINAPI pt_sleep_wrapper(DWORD ms) {
    LONG seq = cur_seq;
    LONGLONG t0 = qpc();
    /* the loop's own timer read between two Sleep calls of the same wait counts as waiting too */
    if (last_ret && last_seq == seq) InterlockedAdd64(&wait_acc, t0 - last_ret);
    typedef void (WINAPI *SleepFn)(DWORD);
    SleepFn s = sleep_slot && *sleep_slot ? (SleepFn)*sleep_slot : Sleep;
    s(ms);
    LONGLONG t1 = qpc();
    InterlockedAdd64(&wait_acc, t1 - t0);
    last_ret = t1; last_seq = seq;
}

LONGLONG pt_take_wait(void) {
    InterlockedIncrement(&cur_seq);
    return InterlockedExchange64(&wait_acc, 0);
}

/* ---- tick cost ---- */
#define RING 4096
static SRWLOCK ring_lock = SRWLOCK_INIT;
static LONGLONG ring[RING];
static unsigned ring_head, ring_tail;
static LONGLONG grp_ticks;     /* time of the phase calls of the open group */
static int grp_open, grp_advanced;

static void push_tick(LONGLONG t) {
    AcquireSRWLockExclusive(&ring_lock);
    if (ring_head - ring_tail < RING) ring[ring_head++ % RING] = t;
    ReleaseSRWLockExclusive(&ring_lock);
}

void pt_logic_call(int phase, LONGLONG t0, LONGLONG t1, uint32_t frame_before, uint32_t frame_after) {
    if (phase == 1) {
        if (grp_open && grp_advanced) push_tick(grp_ticks);
        grp_open = 1; grp_advanced = 0; grp_ticks = 0;
    }
    if (!grp_open) return;     /* joined mid-tick: wait for the next phase 1 */
    grp_ticks += t1 - t0;
    if (frame_after != frame_before) grp_advanced = 1;
}

unsigned pt_take_ticks(LONGLONG *out, unsigned cap) {
    unsigned n = 0;
    AcquireSRWLockExclusive(&ring_lock);
    while (ring_tail != ring_head && n < cap) out[n++] = ring[ring_tail++ % RING];
    ReleaseSRWLockExclusive(&ring_lock);
    return n;
}

void pt_reset(void) {
    InterlockedExchange64(&wait_acc, 0);
    InterlockedIncrement(&cur_seq);
    AcquireSRWLockExclusive(&ring_lock); ring_tail = ring_head; ReleaseSRWLockExclusive(&ring_lock);
    /* grp_* belong to the main thread; the open group simply completes */
}

/* The profiler's two engine timers (proftimers.c), kept free of the rest of the DLL so tests can drive them:
   - frame work: the time each render frame spends in the engine's frame limiter (its Sleep(0) spin) is measured
     by a wrapper called from the limiter's call site; work = frame interval - limiter wait;
   - tick cost: GameLogic::update(phase) is timed per call and the six phase calls of one simulation tick are
     summed (a tick starts with its phase-1 call; a group counts only if the logic frame counter advanced in it,
     so a paused game, where phase 1 runs without advancing the counter, records nothing). */
#pragma once
#include <windows.h>
#include <stdint.h>

/* The limiter's wait loop (TW 1.9 0x62EF35..0x62EF4E): push 0; call [Sleep]; call timer; ...; jb loop.
   The 6-byte call [Sleep] at +2 becomes call rel32 <wrapper>; nop. */
#define PT_LIMITER_LEN 25
extern const uint8_t pt_limiter_bytes[PT_LIMITER_LEN];
int pt_limiter_match(const uint8_t *site);   /* the limiter code, relinked fields masked */
/* Patches site (the push 0 of the loop) when it holds pt_limiter_bytes; returns 1 on success, 0 if the bytes differ.
   The caller makes the memory writable. *iat_slot receives the Sleep import slot the original call used. */
int pt_limiter_patch(uint8_t *site, void *wrapper, void ***iat_slot);

/* Limiter wrapper state: called with the original Sleep argument on the limiter's thread. */
void WINAPI pt_sleep_wrapper(DWORD ms);
void pt_set_sleep_slot(void **slot);
/* Called once per presented frame: returns the QPC ticks the limiter waited since the previous call. */
LONGLONG pt_take_wait(void);

/* Tick timer: called around each GameLogic::update(phase) call. */
void pt_logic_call(int phase, LONGLONG t0, LONGLONG t1, uint32_t frame_before, uint32_t frame_after);
/* Pops completed ticks (QPC ticks each) into out (up to cap); returns how many. */
unsigned pt_take_ticks(LONGLONG *out, unsigned cap);
/* Resets both timers (capture start). */
void pt_reset(void);

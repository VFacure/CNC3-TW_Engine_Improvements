/* The single-player gate (src/spgate.c). Every feature that may change the simulation (not bit-exact) calls
   twe_sp_only_active() and acts only when it returns 1. */
#pragma once
#include <stdint.h>

/* 1 only in a single-player skirmish or campaign that is being played (not a replay); 0 in a multiplayer game
   (LAN or online), during replay playback, before a game exists, on an unrecognised build, and whenever unsure.
   Cheap (a few loads), callable from any thread at any rate. Each change of the answer or of the state it reads is logged. */
int twe_sp_only_active(void);

/* The decision itself, from the raw state (tests): have_logic = TheGameLogic exists, mode = its game mode,
   have_rec = TheRecorder exists, rec_mode = its mode. */
int twe_sp_decide(int have_logic, uint32_t mode, int have_rec, uint32_t rec_mode);

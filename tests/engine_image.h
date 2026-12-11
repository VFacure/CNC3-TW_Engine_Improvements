/* Maps the engine image (cnc3game.dat) at its preferred base 0x400000 inside a test process so that
   original engine functions can be called in place and compared with replacements (differential
   tests). Imports resolve to the same-named system DLL export (MSVCR80 -> msvcrt) when it exists;
   any other import becomes a trap that reports its name and exits. TLS and static initialisers are
   not run, so only functions that do not depend on them can be exercised.
   The test executable must be linked away from 0x400000 (build.ps1 passes --image-base). */
#pragma once
#include <windows.h>
#include <stdint.h>

/* Returns the mapped base (0x400000) or NULL; prints a reason on failure. */
uint8_t *ei_load(const char *path);
/* Number of imports bound to real functions / to traps. */
extern unsigned ei_bound, ei_trapped;
/* Default engine path: env TWENG_EXE, else ..\sandbox\exe\cnc3game.dat relative to the test exe. */
const char *ei_default_path(void);
/* Call first in main(): relaunches the test as a suspended child, reserves the engine range in it
   before its loader runs, and returns the child's exit code; returns -1 inside the child. */
int ei_child(void);

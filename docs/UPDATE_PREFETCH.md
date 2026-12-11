# E7 UpdatePrefetch (`src/updprefetch.c`, toggle `[Engine] UpdatePrefetch`, ON from 0.5.0)

## Why
Inside GameLogic::update (`0x5BFADD`), phases 3-6 walk three arrays of update-module pointers (`this+0xD4/+0xE0/+0xEC`,
12-byte vectors). The forward loop (`0x5C02B7`) loads each module's wake-up frame (`module+4`) and compares it with
the logic frame (`GameLogic+0x38`); most modules sleep, so the loop mostly touches one scattered cache line per
module. The instruction after that load is the scheduler's hottest (0.72 % of the main thread, 8-AI capture 124213);
the backward removal loop (`0x5C03A5`, phases 4-6) checks `module+4` again (0.24 %).

## What it does
Two stubs replace the first instructions of each loop iteration (`0x5C02E1`, 5 bytes; `0x5C03A5`, 6 bytes), execute
the same instructions and issue one `prefetcht0 [slot[i±16]+4]`.

## Why it is behaviour-neutral
- The array slot read by the stub is bounded by the vector's current size (forward) or by zero (backward), so the
  stub reads only slots the loop itself reads; the prefetched address is never dereferenced (prefetch has no
  architectural effect and never faults, even for NULL or stale pointers).
- Registers restored; the flags the stub writes are dead (next instruction after the resume point is `test`); no
  memory written except the stub's own pushes below esp; no floating-point state touched.
- Gated on the canonical exe hash and the SHA-256 of the per-list loop `0x5C027F..0x5C0419` (`d50f09ac…`); no branch
  targets the patched bytes except the loop heads themselves.

## Test (`tests/test_engine_updprefetch.c`, engine-image host)
GameLogic::update cannot run in the host, so each patched sequence runs alone: the harness loads every register,
jumps to the site, and a capture jump at the resume point records them. Original bytes, then patched: eax-edi, ebp,
esp and all memory identical in 6481 cases (vectors of 0-80 slots; real, NULL and garbage pointers; every index).
Synthetic cold-cache pattern (400 000 modules in 256 MB, 6 % awake doing dependent work): 21-22 -> 18.6-18.9 ns per
module (with no work between loads the CPU overlaps the misses by itself and the gain vanishes: 13.7 -> 13.3).

## Expected in game
A fraction of the ~1 % spent on those loads: roughly 0.2-0.4 % of the main thread. Small; shipped because it is
exact and cheap. Unmeasured in game.

## Rollback
`UpdatePrefetch=0`, or uninstall.

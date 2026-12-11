# E3 PartitionPrefetch (`src/partquery.c`, toggle `[Engine] PartitionPrefetch`, ON from 0.3.0)

## Why
8-AI captures (`docs/profiles/ANALYSIS_2026-11-13_8ai.md`): the PartitionManager range query is 16-20 % of the main
thread (exclusive), concentrated on three dependent loads per visited object (node -> entry -> position/geometry).
Callers: weapon splash damage (DamageNugget), AttributeModifierNugget, area-effect behaviours, AI scans.

## What it does
Patches the per-cell list loop of `0x98E360` at its head `0x98E383` (5-byte jmp to a stub) and turns the
first-iteration skip `0x98E381` into `jmp +0`, so every iteration enters the stub. The stub saves all registers,
calls `twe_pq_step(cell, node)`, restores them, re-executes the two displaced instructions and resumes at
`0x98E388`. The helper only issues prefetches:
- a lookahead ring along the live list (nodes 8 ahead, entries 4 ahead, positions/geometry 2 ahead);
- a per-cell memory (8192 hashed slots, first 64 nodes) of the addresses seen on the previous walk of that cell,
  so several nodes are requested at once instead of one dependent load at a time.
Other threads get a one-node prefetch only.

## Why it is behaviour-neutral (by construction)
- The loop body, the distance callbacks, the filters and the result insert run unchanged, in the same order.
- Prefetch instructions have no architectural effect. The helper's own loads (`node+0x14`, `node+4`, `entry+4`)
  read memory that the original loop reads during the same query; the callbacks reachable from the loop (distance
  functions at `0xBC6194`, Object partition getters `0x72D8FC`/`0x72D907`, `PartitionFilter::allow` chains, the
  result `push_back` `0x98B6E9`) do not modify partition lists. Remembered addresses are used only as prefetch hints.
- No floating-point state is touched (pushal/popal, no x87/SSE arithmetic in the helper).
- Gated on the canonical exe hash and on the SHA-256 of the 268 loop bytes (`0x98E373`..`0x98E47F`).

## Test (`tests/test_engine_partquery.c`, engine-image host)
Runs the engine's own `0x98E360` on synthetic cells built like the engine's (real Object partition vtable
`0xAAB244`, real distance functions, real filter-chain walker), 15 scenarios (all 4 distance modes, box queries,
filters, NaN positions, 0..20000 nodes, consecutive cells) plus the non-main-thread path. The full sequence of
filter calls and inserts (object, distance bits) is identical with and without the patch (82 596 events).

Cache-cold timing in the host (2026-11-13, i7-7700), ns per visited node:
| layout | mode | original | prefetch |
|---|---|---|---|
| one list of 60 000 scattered objects | 2D dist-radius + filters | 86.5 | 65.7 |
| same | 3D dist-radius | 101.3 | 72.0 |
| 2000 cells x 30 objects | 2D dist-radius + filters | 88.5 | 54.7 |
| same | 3D dist-radius | 102.9 | 55.4 |

Expected in game: a share of the 16-20 % (the host is fully cache-cold, the game partly warm). Unmeasured in game.

## Rollback
`PartitionPrefetch=0` in `TWEngine.ini` (or `Enabled=0`), or uninstall.

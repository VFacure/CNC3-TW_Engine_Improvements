# PartitionQueryFast (`src/partfast.c`, toggle `[Engine] PartitionQueryFast`, ON)

## Why
With BroadphasePairHash on, the largest simulation cost left in the late-game test battle is the
PartitionManager's map search (0x98E000-0x98F700, about 20 % of the main thread in
`profiles/2026-12-13_late/pairhash_1.txt`). Most of it is one query: "the closest object within this radius that
passes these filters" (0x98A782 -> 0x98ED1F). One AI caller (0x7D1BBD, in the special-power AI) accounts for
about 16 % of the main thread through it. In that battle all eight players are allies, so the filters reject
nearly everything and each query visits every object in its radius. Exclusive costs, % of the main thread:

| part | address | share |
|---|---|---|
| the search's priority queue (Dinkumware heap: push 0x98E5C2, adjust 0x98E60B, push_heap 0x98E6BF, pop_heap 0x98E6F3) | 0x98E576-0x98E800 | 4.4 |
| the search's per-object loop | 0x98ED1F-0x98F1F7 | 5.3 |
| the distance callbacks (table 0xBC6194), mostly from that loop | 0x98E100-0x98E230 | 6.5 |
| the scan over every object (0x98F3C2) | 0x98F3C2-0x98F440 | 4.0 |

The queue moves its 24-byte entries with `rep movsd` (slow for six dwords) and divides by 24 with `idiv`. The
loops wait on node -> entry -> position loads that miss the cache. The cell routine 0x98E360 that
PartitionPrefetch speeds up is only 0.03 % in this battle.

## What it does
1. Replaces the four heap routines with C versions of the same algorithm: the same comparisons of the same int
   keys, the same tie handling (on equal children the left one), so the queue pops the same entries in the same
   order and leaves the same layout.
2. Calls a prefetch helper at the top of the search's per-object loop (0x98EF93, replacing
   `fld [ebp+0xC]; push ecx; fstp [esp]`) and of the all-objects scan (0x98F3E3, replacing
   `mov ecx,[esi+4]; mov eax,[ecx]`). The helper walks ahead along the same list (next pointer at +0x14 and
   +0x0C) and asks for the nodes 8 ahead, their entries and geometry 4 ahead and their positions 2 ahead. Main
   thread only.

## Why it cannot change the game
The heap replacement is the same algorithm on the same integers. Prefetches have no architectural effect, and
the helper only reads what the loop itself reads during the same query (node->next, node->entry,
entry->position); nothing the loops call (distance functions, the entry's getters, the filters) changes the
lists. The stubs keep every register, and the flags are dead at both points. Bit-exact; no single-player gate
needed.

## Test (`tests/test_engine_partfast.c`, engine-image host)
- Five random sequences of 5 000 to 60 000 pushes and pops (1 to 100 000 distinct keys, so many ties) run on the
  engine's heap routines, then on the replacements: the whole queue is byte-identical after every operation and
  the same entries come out.
- Both stubs run 3 618 times on synthetic lists (cut short, restarted, list ends). Every register, esp, the float
  the search pushes and the values the scan loads are exactly what the original instructions give.

## Measured in game
One run each on the late-game save `ab_team_40`, D3D12 off, engine on (`tools/bench/run_load.ps1`, 360 s window).
The run without it is `pairhash_1` (BroadphasePairHash on, no RelationCache); the like-for-like run is
`profiles/2026-12-13_late/partfast_norelcache_1.txt`.

| | without (`pairhash_1`) | with PartitionQueryFast |
|---|---|---|
| tick | 126.5 ms | 112.9 ms |
| logic ticks/s | 6.05 | 6.60 |
| fps | 12.11 | 13.20 |
| map search code (0x98E000-0x98F700), exclusive % of main thread | 20.5 | 4.9 |
| priority queue (heap) | 4.4 | 0.3 |
| distance callbacks | 6.5 | 1.2 |
| all-objects scan loop | 4.0 | 0.0 |

The search's own code got about 4x cheaper, not just its share. What is left of the closest-object query
(19.7 % inclusive) is mostly the filters and getters it calls in game code. A second run with RelationCache on
(`partfast_1.txt`) gave a 121.7 ms tick with the same drop in the search code (20.5 -> 4.3 %). Per-run spread on
this save is a few ms; the 126.5 -> 112.9 ms is one run each.

Compared with the original engine (`profiles/2026-12-12_ab/off_*`, 146.7 ms), BroadphasePairHash and
PartitionQueryFast together take the tick to 112.9 ms (-23 %, 5.41 -> 6.60 ticks/s).

`src/partquery.c` (PartitionPrefetch) stays as it is: it targets the cell routine 0x98E360, a different
path (0.03 % here), and does not overlap with this feature.

## Kane's Wrath 1.2
Kane's Wrath 1.2 has the same search code: heap routines at `0x951387` (push up), `0x9513D0` (adjust), `0x951484`
(push_heap), `0x9514B8` (pop_heap), loop tops at `0x951C3E` (closest search) and `0x95208E` (all-objects scan), with the
same node layout; only the entry's geometry offset differs (`+0xB4`, from `sites_kw12.h`). The test runs on both engine
images and passes on both.

## Rollback
`PartitionQueryFast=0` in `TWEngine.ini` (or `Enabled=0`), or uninstall.

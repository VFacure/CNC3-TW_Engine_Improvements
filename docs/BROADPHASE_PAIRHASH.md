# BroadphasePairHash (`src/pairhash.c`, toggle `[Engine] BroadphasePairHash`, ON)

## Why
In the late-game test battle (the saved game in `docs/BENCHMARKS.md`, several hundred units, 7 Brutal AIs) the
collision broadphase's pair table was about 11 % of the main thread: 0x99017E alone 9.3 %, 0x990322 1.5 %
(`profiles/2026-12-12_ab/off_{1,2,3}.txt`). The earlier analyses counted this code as part of the range query
because it sits in the same address range (0x98FAF8-0x990700); it is a different thing.

The broadphase (manager constructed at 0x99075C, updated by 0x9907EA) is sweep and prune: every object's box
has six endpoints in three sorted lists. Each pair of objects whose boxes overlap on at least one axis has an
entry (0x34 bytes) in a chained hash table at manager+0x18: 11131 buckets, key `(idA << 16) + idB`, chain link at
entry+0x30, back pointer at entry+0x2C. When an object moves, 0x98FA78 drops all its pairs and the update
rebuilds them while it re-sorts the object's endpoints, looking each pair up in the table. Ground units all
overlap on the height axis, so the table holds roughly every pair of nearby objects: far more entries than
buckets, long chains, one cache miss per entry walked.

## What it does
Gives each table 2^18 buckets in a separate 1 MB array; the entries, the free list and the update's code stay.
- The five places in the update that turn a key into a bucket (`xor edx,edx; mov edi,11131; div edi` at
  0x98FCB0, 0x98FE90, 0x99016C, 0x990313, 0x9904DC) call a stub instead. It returns in edx the index for which
  the next instruction's `[ebx+edx*4+0x18]` is the right bucket of the big array (32-bit address arithmetic
  wraps; both addresses are 4-aligned), and leaves eax and edi as the div did.
- The three helpers that touch every bucket are replaced by versions doing the same work on both arrays:
  construct 0x98F721, clear 0x98F747 (every entry to the free list), destroy 0x98FA0C (frees every chain through
  the engine's own 0x990716). Removing one entry (0x98F77A) uses the entry's back pointer and needs no change.
- Up to 8 tables get a big array (a table seen for the first time with entries already in its own buckets has
  them moved over); beyond that, or if memory is short, a table keeps its own buckets.

## Why it cannot change the game
A lookup returns the one entry with that key (keys are unique), in whichever bucket it hangs. Nothing walks
this table in bucket order except clear and destroy, which only move entries to the free list or free them.
So the pairs, their counters, the hand-over to the overlap table (manager+0xAE10, unchanged) and the callbacks
to the objects happen in the same order. Bit-exact; no single-player gate needed.

## Test (`tests/test_engine_pairhash.c`, engine-image host)
Runs the engine's own manager (constructor, partition-data constructor 0x98ACD1, mark-dirty 0x98AED0, update
0x9907EA) on fake owners with the vtable slots the manager calls, 40 to 2000 moving boxes, with and without the
feature. Every collision callback (slot, own id, other id) matches in order (up to 19 165 per scenario), and so
do the pair count after clear (up to 1.3 million pairs) and the blocks freed by destroy. Host timing of the
update: 10 to 15 times faster in the crowded scenarios.

## Measured in game (2026-12-13, the late-game save, D3D12 off, engine on)
One run, `profiles/2026-12-13_late/pairhash_1.txt`, against the three engine-off runs of 2026-12-12:

| | off (mean of 3, range) | engine without it (mean of 3) | with BroadphasePairHash |
|---|---|---|---|
| simulation tick, ms | 146.7 (144.4-148.4) | 144.8 | 126.5 |
| logic ticks per second | 5.41 | 5.46 | 6.05 |
| fps | 10.8 | 10.9 | 12.1 |
| pair-table walks, % of main thread | 10.8 | | 0.6 |

About 14 % less time per tick. The game is still well under its 15 ticks per second here; the range query
(0x98E000-0x98F700, about 20 % now) is the next largest cost.

## Kane's Wrath 1.2
Kane's Wrath 1.2 has the same broadphase code (the whole update matches TW's byte for byte apart from addresses):
the five bucket divisions are at `0x952978`, `0x952B58`, `0x952E34`, `0x952FDB`, `0x9531A4`, the helpers at `0x9523CC`
(construct), `0x9523F2` (clear), `0x9526D4` (destroy), the same table layout and the same 11131 buckets. Both games'
addresses and checked bytes come from `src/sites_<game>.h`; the test runs on both engine images and passes on both.

## Rollback
`BroadphasePairHash=0` in `TWEngine.ini` (or `Enabled=0`), or uninstall.

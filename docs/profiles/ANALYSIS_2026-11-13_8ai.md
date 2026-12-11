# 8-AI FFA analysis (live test #2, captures 124213 and 124707)

Setup recorded in the reports: TWEngine 0.2.0 (`Enabled=1 FastRenderLock=on ParticleBucketScan=on`), renderer Direct3D 12 (D3D9On12), 2560x1080, vanilla, 7 Brutal AIs, Minimap Rotator with the 30-frame VirtualQuery fix (its share fell from 20 % to 0.3-0.6 %).

## Headline (proven from the reports)
- fps 16.7 / 14.2, logic 8.3 / 7.1 Hz (target 15): the game runs at about half speed. p99 frame 148-151 ms.
- Render frames are exactly 2 per logic frame in every second of the timeline, so the whole loop is the unit; Present is 0.1-0.2 %, the frame limiter's Sleep 0-2 %. The main thread is CPU-saturated (94 % of a core; process 112 %).
- Logic step (`0x62EA46`, stack-scan inclusive) about 61 % of the main thread; W3DDisplay about 21 %.
- The profile is flat except for one cluster: the **PartitionManager range query**, 0x989000-0x990000, **19.8 % / 15.5 % exclusive**, about 23 % inclusive.

## The range query (static analysis)
- `0x98A89C` / `0x98A873` / `0x98A8C6` (PartitionManager wrappers; `this+0x1C` is the spatial index) -> `0x98F1F7` (computes the cell range) -> `0x98ED1F` (loops over 21 layers selected by a mask) -> `0x98E360` (per-cell routine: walks the cell's linked list and recurses into the quadrant children with halved sizes).
- Per node (`next = node+0x14`, `entry = node+4`): distance callback `[q+0x14]` from the table at `0xBC6194` (`0x98E109` 2D dist^2, `0x98E129` 2D dist minus radius, `0x98E1A2` 3D dist^2, `0x98E1CE` 3D dist minus radius; the last two call the entry's vtable slot 0 for its geometry); compare with `q+4`; `entry->vtbl[2]()` gives the Object; optional filter chain `0x98A92E`; insert into the result with `0x98B6E9`.
- Hot instructions are the loads right after `node+4`, `entry->vtbl`, and the position: the cost is **cache misses of three dependent pointer loads per visited object**, not arithmetic.
- Main callers (inclusive): `DamageNugget::v6` via `0x73D3EC` (weapon splash damage) 11.7 %, `AttributeModifierNugget::v6` via `0x6FAEFE` 7.8 %, `0x6E9130` (area-effect behaviour) 3.5 %, AI `0x7DF7FC` 1.4 %.

## Other costs
- ntdll 5.5-6.7 %: uncontended critical sections around the engine's allocator (`0x94E75A`, `0x89C7F6`, about 3.4 %), heap. win32u 3.4-3.8 % (D3D9On12 submission). d3d9/d3dx9 about 5 %.
- Next single engine functions are 1-3 % each (`0x45AE8D`, `0x5DF9E1`, `0x5C026A`, `0x5452EA`, `0x656726`).

## Consequence
The only concentrated simulation target is the range query. A bit-exact replacement of `0x98E360` (same callbacks, same order, same arithmetic by calling the original distance functions) that hides the pointer-chasing latency (prefetching the next nodes and entries) can be proven identical by differential tests. Expected gain: a fraction of the 16-20 %, so this alone cannot restore 15 Hz; it is the first step.
- Pathfinding (2026-11-13, `tools/class_share.py`): Pathfinder classes 1.5 / 2.3 % inclusive (lower bound), locomotors ~0, AI path states 0.2 %: not a target.

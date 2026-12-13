# Late game: the smaller targets (sub_45AE8D, audio events, rendering)

The late-game battle (`docs/BENCHMARKS.md`; the saved 40-minute game, player + 7 Brutal AIs on one team) is
dominated by the partition range query. The three next-largest items in the profile were checked one by one.
Measurements below are single 360 s runs on the save (D3D12 off, engine on), captured 15 s after the battle resumes.

## Measurement noise
The same setup varies by a few percent between runs (12-12: engine runs 10.77/10.99/11.02 fps, off runs
10.73/10.76/10.97). On 2026-12-13 other work shared the machine during the runs: Windows Defender used about one
core and other jobs ran, so consecutive runs drifted (11.17, 10.43, 9.64 fps over three runs; a second baseline
gave 10.61). Single-run fps
differences under about 8 % are therefore not evidence. Where a feature's effect is small, the profile's own sample
shares are used instead: how much of the main thread's samples moved out of the engine function and into our DLL.

## sub_45AE8D (about 3.2 % exclusive): the engine's int->int hash map lookup
`key % buckets` (a `div`), then a chain walk. Samples: about 1.0 % on the division, 0.5 % on the bucket load and
1.5 % on the first node's key (cache misses). About 90 % of its cost comes from `Player::getRelationship(Team)`,
which the partition queries call for every candidate object (about 1.5 million calls a second).
Addressed by RelationCache (`docs/RELATION_CACHE.md`): it takes the chain from about 4.1 % to 2.2 % of the main
thread's samples, but that 2 % does not show in frames per second through the noise. No measurable fps gain.

## Audio events ("AudioEventInfo, about 7 % inclusive"): not real
The 7 % is one return address, `0x649710`, inside a two-instruction vtable thunk (`0x649706`) whose callee only
copies a reference-counted pointer. Neither has a single exclusive sample in any of the late-game runs. The stack
scan finds that address as a stale value in a caller's frame, mostly while the frame is being drawn (7.02 % is half
of W3DDisplay's 14.04 %). There is no audio work to speed up here.

## Rendering (W3DDisplay, about 14 % inclusive)
The scene work is spread over many small functions (RTS3DScene 1.0 %, the height map 0.4 %, and so on), with no single
hot spot to patch. The lever is how often a frame is drawn. The engine draws two frames per logic tick, and
`RenderOncePerTick` (`docs/RENDER_ONCE.md`, off by default) draws one while the game is behind.

| Run (2026-12-13) | Render fps | Logic ticks/s | Tick cost mean / p95 (ms) |
|---|---|---|---|
| Engine on (baseline, first run) | 11.17 | 5.57 | 141.7 / 205.3 |
| Engine on (baseline, second run) | 10.61 | 5.30 | 149.4 / 228.6 |
| + RelationCache (run just before) | 9.64 | 4.80 | 165.4 / 261.8 |
| + RelationCache + RenderOncePerTick | 6.06 | 6.06 | 146.1 / 239.6 |

The game itself runs 9 to 14 % faster than the two baselines (26 % faster than the run just before it), with every
tick rendered once. The visible frame rate drops from about 10 to 6. The mode was in effect
for the whole capture (`renderonce_ticks` 2181, `renderonce_normal_ticks` 0). It already acts only in skirmish and
campaign (game mode 0 or 2), so replay playback (game mode 3) and multiplayer are excluded, as with
`twe_sp_only_active()`. Whether to turn it on by default is a trade between game speed and smoothness: the owner's
call. It stays off.

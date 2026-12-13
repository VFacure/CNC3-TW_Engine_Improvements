# RelationCache (`src/relcache.c`, toggle `[Engine] RelationCache`, default off, single-player only)

## Why
In the late-game battle the hottest engine function outside the partition query is `sub_45AE8D` (about 3.3 %
exclusive): the engine's int->int hash map lookup (`key % buckets`, then a chain walk). Its samples sit on the
division (about 1.0 %) and on two cache misses: the bucket (0.5 %) and the first node's key (1.5 %). Chains are
almost always one node long. Nearly all of it comes from one path:

- `Player::getRelationship(const Team *)` (`0x5762E9`) looks up the team's id in the player's team-override map
  (`Player+0x134`). If nothing is there, it takes the team's controlling player (`0x56A305`) and looks up that
  player's index in the player-override map (`Player+0x130`, `0x57221A`). Without an override the answer is
  neutral (1). The partition queries ask this for every candidate object.
- With every player on one team (the test battle) the override maps are not empty, so both lookups run every time.
  The whole chain is about 4 % of the main thread.

## What it does
It hooks `0x5762E9` (MinHook). Inside a single-player game (`twe_sp_only_active()`, `docs/SP_GATE.md`) and on the
main thread, it keeps the answer per (player, team id) for the current logic frame in a 2048-entry table. A new
frame (or a new game) empties the table implicitly by advancing a stamp. Other threads, multiplayer and replay
playback call the engine as before.

## Not bit-exact (why it is behind the single-player gate)
Within one logic frame, the cached answer differs from the engine's only if a relationship, or a team's owner,
changes in the middle of that frame and the same pair is asked again later in the same frame. The change then
takes effect from the next frame (1/15 s later). Scripts and diplomacy change relationships rarely, so the game
plays the same, but the simulation is not guaranteed bit-identical: a replay or a multiplayer peer could diverge.
Hence the gate.

## Gate
The build's code layout plus the exact bytes of `0x5762E9` (69 bytes, the whole function), `0x57221A` (50 bytes)
and `0x56A305` (12 bytes). Any difference leaves it off with a log line. The profiler's `[engine_counters]` report
`relcache_hits`, `relcache_misses` and `relcache_passthrough`.

## Test
`tests/test_engine_relcache.c` runs on the engine image: refusal on an unknown exe and on one changed byte, then
`Player::getRelationship(Team)` called in place through the hook with fake Player/Team objects and the engine's
own hash maps. It checks the engine's three answers (owner's relationship, team override, no team), that a repeat
comes from the cache, that a mid-frame change is seen from the next frame, and that LAN and replay playback go
straight to the engine.

## Measured (the 40-minute 8-player save, D3D12 off, engine on, 360 s per run)
| Run (2026-12-13, in order) | RelationCache | Render fps | Logic ticks/s | Tick mean / p95 (ms) | sub_45AE8D samples | whole chain |
|---|---|---|---|---|---|---|
| 1 | off | 11.17 | 5.57 | 141.7 / 205.3 | 3.15 % | |
| 2 | on | 10.43 | 5.21 | 153.5 / 236.9 | 1.94 % | |
| 3 | on | 9.64 | 4.80 | 165.4 / 261.8 | 1.97 % | |
| 4 | off | 10.61 | 5.30 | 149.4 / 228.6 | 3.25 % | 4.08 % |
| 5 | on (right after 4) | 10.43 | 5.22 | 153.1 / 247.8 | 1.97 % | 2.15 % |

The cache works as designed: about 1.5 million calls a second, 99.9 % answered from the table, and the
relationship chain (the lookup plus the three functions above) drops from about 4.1 % to 2.2 % of the main thread's
samples in every run. Our DLL's own share does not grow measurably. **The frame rate shows no gain:** a 2 % saving is
below the run-to-run noise on this machine (other work shared it; runs of one setup varied by 5 to 14 %), and the
back-to-back pair (runs 4 and 5) is a 2 % loss, which is also within that noise. In short, the profile shows a saving
of about 2 % of the main thread, and I could not show it in frames per second. Since it is not exact and shows no
gain, it is **off by default**; `[Engine] RelationCache=1` turns it on for single-player games.

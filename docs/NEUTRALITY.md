# Behaviour neutrality of every TWEngine switch (as of 0.9.0-dev)

Rule: default-ON only if the simulation stays identical to a player without
TWEngine (lockstep, saves, replays). Everything else is OFF and labelled. "Proven" below means a test runs the
game's own code (engine-image host, `docs/DECISIONS.md` 7) or the real DLL and compares outputs exactly; the
default-on switches have since been played in live games.

| Switch (TWEngine.ini) | Default | Side | Why it cannot change the simulation | Test (exact comparison) | Doc |
|---|---|---|---|---|---|
| `[Engine] FastRenderLock` | ON | rendering | Replaces the kernel mutex that orders Direct3D calls with a user-mode lock of the same semantics (recursive, owner, timeout, not-owner release fails). Orders rendering only. | `test_engine_renderlock`: semantics incl. timeout and ERROR_NOT_OWNER | RENDER_LOCK.md |
| `[Engine] ParticleBucketScan` | ON | rendering | Finds each GPU particle buffer's particles through an index; vertex data and order byte-identical. Client-side particles. | `test_engine_particlescan`: engine's own fill, vertex bytes identical | PARTICLE_SCAN.md |
| `[Engine] PartitionPrefetch` | ON | simulation, no result change | Only prefetch instructions (no architectural effect); the engine's loop, callbacks, filters and inserts run unchanged in the same order; no FP state touched. | `test_engine_partquery`: 82 596 filter/insert events identical, 15 scenarios | PARTITION_QUERY.md |
| `[Engine] FastBitFlags` | ON | simulation, no result change | Six flag-set tests replaced by vector code with identical answers (pure functions of the bits). | `test_engine_bitsets`: 28 425 inputs vs the engine's functions | BITSETS.md |
| `[Engine] FastConditionEvents` | ON | simulation, no result change | Same entries, same order, same tests inline, incl. scripts adding events during the scan. | `test_engine_condevents`: 3000 differential scenarios | CONDITION_EVENTS.md |
| `[Engine] UpdatePrefetch` | ON | simulation, no result change | Prefetches only, same instructions on the same data. | `test_engine_updprefetch`: 6481 cases instruction-level identical | UPDATE_PREFETCH.md |
| `[Engine] BroadphasePairHash` | ON | simulation, no result change | The collision broadphase's pair table gets 2^18 buckets instead of 11131; entries, free list and the update's code are unchanged, lookups return the same unique entry, nothing walks the table in bucket order except clear/destroy. | `test_engine_pairhash`: every collision callback identical, 4 scenarios up to 2000 moving boxes | BROADPHASE_PAIRHASH.md |
| `[Engine] AISpecialPowerThrottle` | ON (4), single player only | simulation, CHANGES results | The computer players evaluate their units' special powers 4x less often, so they use them up to a few seconds later. Not neutral by design: it acts only while the single-player gate (spgate.c) says a single-player game is being played, and is inert in multiplayer and replay playback. | `test_engine_aithrottle`: the engine's own tail with and without the patch, gate on and off | AI_THROTTLE.md |
| `[Engine] D3DThread` | OFF (experimental) | rendering | Direct3D calls executed in order on a worker thread; game logic cannot observe it. OFF because it has never run in the game. | `test_d3dthread`: pixel-identical (native and 9On12), x87 state of the game thread unchanged | D3D9_THREAD.md |
| `[Engine] RenderOncePerTick` | OFF (experimental) | frame scheduling | Runs the same logic phases in the same order but changes how many frames are drawn per tick; client code between phases could touch state, so online neutrality is not provable; acts only in skirmish/campaign. | `test_engine_renderskip` (scheduler logic); replay check in live test #3 C | RENDER_ONCE.md |
| `[CrashReport] Enabled`, `OutOfMemory`, `RecentFiles` | ON | diagnostics | Run only when the process is crashing or the allocator has already failed; the game's own handlers still run with the same arguments; file hooks forward unchanged (same results, last error). | `test_crashreport`, `test_crash_early`, `test_fileio`, `test_engine_image` (site bytes) | CRASH_REPORT.md |
| `[Profiler] Enabled`, `FileIO` | ON (idle until Scroll Lock) | diagnostics | Observation only (suspends the main thread briefly to sample while a capture runs; never writes engine memory). Timing changes cannot alter lockstep results (the engine is tick-driven). | `test_profiler`, `test_fileio` | PROFILER.md |
| `[Plugins] Enabled`, `ModPlugins` | OFF | extension | Runs third-party native code that may change anything; a simulation-changing plugin desyncs unless all players have it (stated in the README). Script functions (API v2) can only add new globals, never replace the game's. | `test_plugins` (byte-gated patch API), `test_engine_script` (real Lua) | PLUGINS.md |
| Installer `--laa` | opt-in | executable header | One header bit (address-space limit); no code or data changes; recognised by TWEngine either way. | `test_setup.ps1` (known hashes both ways) | INSTALLER.md |

Saves and replays: no switch writes save or replay data; the default-ON simulation-side switches change no
simulation value, order or random-number use, so saves and replays are byte-for-byte the same as without TWEngine.
Online: identical to a player without TWEngine for every default-ON switch; RenderOncePerTick switches itself
off in LAN and online games; D3DThread is rendering-only.

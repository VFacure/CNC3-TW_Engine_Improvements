# Benchmarks

## Protocol (owner's machine: i7-7700, RX 580)
Skirmish, vanilla TW 1.9 unless stated, 8-player map, 7 Brutal AIs + the player, same map, resolution and settings each time. Measured with the TWEngine profiler (`docs/PROFILER.md`): render fps (mean and percentiles), logic frames per second, main-thread CPU, time inside Present. Capture A: about minute 1, 60 s. Capture B: at the worst lag, 180 s.

## Results
| Date | Build | Scenario | Capture | fps avg | frame ms p50/p99 | logic fps | main thread CPU | Notes |
|---|---|---|---|---|---|---|---|---|
| 2026-11-13 | none (profiler 0.1.0) | 1v1 vs 1 Brutal, 2560x1080, Minimap Rotator 1.0.2 + Zoom | 111011 (180 s) | 30.00 | 33.2 / n.a. | 15.00 | 96.8 % | VirtualQuery 20 %, Sleep headroom 19 % |
| 2026-11-13 | none (profiler 0.1.0) | same | 111603 (101 s) | 26.02 | 36.9 / n.a. | 13.01 | 95.7 % | VirtualQuery 22.6 % |
| 2026-11-13 | none (profiler 0.1.0) | same | 111918 (90 s) | 24.98 | 38.7 / n.a. | 12.49 | 96.1 % | VirtualQuery 21.3 % |
| 2026-11-13 | none (profiler 0.1.0) | same | 112207 (36 s) | 26.05 | 37.3 / 54.9 | 13.03 | 97.1 % | VirtualQuery 22.0 % |
| 2026-11-13 | TWEngine 0.2.0 + TWD3D12 0.1.0 (D3D12), Minimap Rotator with 30-frame fix | 1v1 vs 1 Brutal, same settings | 123119 (180 s) | 30.18 | 33.1 / 44.7 | 15.09 | 116 % (process) | at the cap; Sleep headroom 48 % (was 24-28 %); VirtualQuery 0.6 % |
| 2026-11-13 | same | 1v1 vs 1 Brutal | 123505 (156 s) | 29.15 | 33.5 / 52.8 | 14.58 | 125 % (process) | Sleep headroom 21 % |
| 2026-11-13 | same | 8-player FFA, 7 Brutal AIs | 124213 (172 s) | 16.65 | 48.0 / 148.2 | 8.33 | 93.9 % main | simulation-bound; Sleep 2 %; partition range query 19.8 % |
| 2026-11-13 | same | 8-player FFA, 7 Brutal AIs | 124707 (137 s) | 14.19 | 57.4 / 151.3 | 7.10 | 93.8 % main | Sleep 0 %; partition range query 15.5 % |

Analysis: 1v1 `docs/profiles/ANALYSIS_2026-11-13_1v1.md`; 8-AI `docs/profiles/ANALYSIS_2026-11-13_8ai.md`.

**Deployment verified (2026-11-13):** all four suite reports carry `improvements=Enabled=1 FastRenderLock=on ParticleBucketScan=on` and `renderer=Direct3D 12 (D3D9On12)`; `TWEngine.log` shows both hooks installed on the canonical 1.9 hash; `TWD3D12.log` shows the D3D12 path created.
**What made 1v1 smooth (honest attribution):** the 1v1 frame went from 25-30 fps with 24-28 % idle to 29-30 fps with 21-48 % idle. Most of the freed time is the Minimap Rotator fix (VirtualQuery 20-22 % -> 0.6 %, the KW maintainer's change, deployed the same day); FastRenderLock and ParticleBucketScan were estimated at about 1.7 % and 0.6-3.8 %. Whether D3D12 itself helped is **not separable**: no switches-off replay A/B was run, the old captures used plain D3D9 with the old Minimap build, and Present is 0.1-0.2 % of the frame either way (the driver cost lives in the draw calls: d3d9+d3dx9+D3D9On12+win32u about 9 % in the 8-AI captures). It does no harm and the owner reports no glitches; the package stays as it is.

The player's baseline: about 10 fps with 8 Brutal AIs (not yet measured with the profiler).

## Headless measurements of 0.3.0 improvements (engine-image host, i7-7700; not game measurements)
| Improvement | Test | Before | After |
|---|---|---|---|
| PartitionPrefetch | cache-cold walk, 2000 cells x 30 objects, ns per node | 88.5-111.8 | 54.7-65.7 |
| PartitionPrefetch | one list of 60 000 objects, ns per node | 86.5-122.0 | 63.4-72.0 |
| FastBitFlags | condition-table test 0x5DF9E1, warm cache, ns per call | 7.1 | 4.3 |
Expected in game: 8-12 % less main-thread work in the 8-AI case (unmeasured).

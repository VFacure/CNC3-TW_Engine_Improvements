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

## Late-game test: engine and D3D12 on and off (2026-12-13)
I wanted a plain answer to "does it do anything?", so I measured all four combinations on the same battle, three times each.

**The battle.** Bordertown Beatdown, me and 7 Brutal AIs all on one team, 40000 starting credits, normal speed, no crates. With everyone allied the match never ends, so I let it run for 40 minutes of game time with both mods off, saved it from the pause menu, and loaded that save for every run. By then there are several hundred units on the map and the game runs at about 11 fps. The mod DLL was the same in all 12 runs (only the two switches changed), at 2560x1080 full screen, i7-7700, RX 580.

**Each run.** Set `Enabled` in `TWEngine.ini` and `TWD3D12.ini`, start the game, load the save, wait 15 seconds after the battle resumes, then record 360 seconds with the profiler. Every report lists the improvements and renderer that were really active, and I checked that against the setup before using it. No run crashed and none was thrown out. The raw reports are in `profiles/2026-12-12_ab/` and `tools/ab_summary.py` builds the tables below from them.

| Setup | Run | fps mean | frame ms p50 | p99 | work ms/frame | logic tick ms | logic fps | peak MB |
|---|---|---|---|---|---|---|---|---|
| off | 1 | 10.8 | 83.2 | 298.9 | 93.0 | 147.4 | 5.38 | 1106 |
| off | 2 | 10.7 | 85.9 | 227.4 | 93.2 | 148.4 | 5.36 | 1103 |
| off | 3 | 11.0 | 80.7 | 268.1 | 91.1 | 144.4 | 5.49 | 1108 |
| engine | 1 | 10.8 | 83.5 | 289.1 | 92.8 | 147.4 | 5.37 | 1105 |
| engine | 2 | 11.0 | 84.1 | 219.3 | 90.9 | 143.4 | 5.50 | 1112 |
| engine | 3 | 11.0 | 83.8 | 236.2 | 90.7 | 143.7 | 5.51 | 1111 |
| d3d12 | 1 | 10.4 | 88.1 | 263.3 | 95.9 | 150.7 | 5.21 | 1195 |
| d3d12 | 2 | 10.6 | 85.4 | 248.9 | 94.5 | 148.9 | 5.29 | 1188 |
| d3d12 | 3 | 10.9 | 84.9 | 204.8 | 92.0 | 143.7 | 5.44 | 1189 |
| both | 1 | 10.6 | 87.3 | 241.1 | 94.0 | 147.2 | 5.32 | 1196 |
| both | 2 | 10.7 | 82.8 | 257.5 | 93.2 | 145.9 | 5.37 | 1196 |
| both | 3 | 10.6 | 84.8 | 286.3 | 94.0 | 148.2 | 5.32 | 1194 |

Means of the three runs, with the lowest and highest run in brackets:

| Setup | fps | frame ms p50 | p99 | work ms/frame | logic tick ms | logic fps | peak MB |
|---|---|---|---|---|---|---|---|
| off | 10.8 (10.7-11.0) | 83.3 (80.7-85.9) | 264.8 (227.4-298.9) | 92.4 (91.1-93.2) | 146.7 (144.4-148.4) | 5.41 | 1105 |
| engine | 10.9 (10.8-11.0) | 83.8 (83.5-84.1) | 248.2 (219.3-289.1) | 91.5 (90.7-92.8) | 144.8 (143.4-147.4) | 5.46 | 1109 |
| d3d12 | 10.6 (10.4-10.9) | 86.1 (84.9-88.1) | 239.0 (204.8-263.3) | 94.1 (92.0-95.9) | 147.8 (143.7-150.7) | 5.31 | 1191 |
| both | 10.7 (10.6-10.7) | 84.9 (82.8-87.3) | 261.6 (241.1-286.3) | 93.7 (93.2-94.0) | 147.1 (145.9-148.2) | 5.32 | 1195 |

**What it shows.** In this battle none of the four setups is measurably faster than another. The differences are about 1 to 2 percent, which is the same size as the spread between runs of one setup. Every second of every run is under 29 fps. The game is limited by the unit simulation here (one logic update takes about 145 ms), and the improvements in the engine DLL don't touch enough of that to show. D3D12 costs about 85 MB more memory and no speed in this scenario.

This test says nothing about lighter games. The earlier 1v1 and 8-player runs above were not taken with the mods switched on and off in turn, so they don't show what the mods gained either. This battle is the heaviest situation I could build. I only have one machine, one map and one saved battle, so treat the numbers as mine and nobody else's.

### The same battle with the late-game features on (2026-12-13)

After that test I added four features aimed at exactly this situation: a bigger pair table for the collision check, a faster "closest object" search, and two that make the computer players evaluate their special powers less often (the last two only act in single player; the game's multiplayer and replay modes switch them off). I ran the same save once more with the engine on and all of them at their defaults (D3D12 off, same 15 s offset and 360 s window). `RelationCache` and `RenderOncePerTick` stayed off, because I measured no gain from either.

| Setup | Run | fps mean | frame ms p50 | p99 | work ms/frame | logic tick ms | logic fps | peak MB |
|---|---|---|---|---|---|---|---|---|
| off (mean of 3) | | 10.8 | 83.3 | 264.8 | 92.4 | 146.7 | 5.41 | 1105 |
| engine, first version (mean of 3) | | 10.9 | 83.8 | 248.2 | 91.5 | 144.8 | 5.46 | 1109 |
| engine, late-game features on | 1 | 16.5 | 55.1 | 175.2 | 60.6 | 82.0 | 8.25 | 1106 |

That is one run, so the usual caution applies: the three runs of any one setup above differ by 1 to 2 percent, and a change this size is far outside that. The logic tick went from 146.7 ms to 82.0 ms (44 percent less) and the game ran 53 percent more frames per second. Memory is unchanged. Single steps measured on their own, one run each: the pair table alone took the tick to 126.5 ms, adding the search to 112.9 ms; the remaining drop to 82.0 ms came with the two special-power features switched on, and I did not time those two separately in this run. The game still does not reach 29 fps in this battle.

The faster search and the pair table give the same results as the code they replace (checked against the game's own routines in the tests). The special-power features change when the computer players decide, so a game with them on is not the same game as one with them off; they are off in multiplayer and replays.

### The same battle on the 2025 update (1.10, 2026-12-13)

TWEngine 1.2.0 runs on 1.10 as well. Version 1.10 loads the same 40-minute save (it resumes at the same logic frame), so I ran it once with the engine off and once with everything on, D3D12 off, same 15 s offset and 360 s window, with the 4 GB flag set in both runs. Version 1.10 has no Direct3D 12 package of its own yet, so there's no D3D12 row.

| Build | Setup | Run | fps mean | frame ms p50 | p99 | work ms/frame | logic tick ms | logic fps | peak MB |
|---|---|---|---|---|---|---|---|---|---|
| 1.10 | off | 1 | 10.8 | 84.7 | 237.1 | 92.8 | 147.1 | 5.39 | 1105 |
| 1.10 | engine 1.2.0, everything on | 1 | 15.8 | 55.2 | 242.6 | 63.2* | 88.0 | 7.91 | 1124 |
| 1.9 | off (mean of 3, above) | | 10.8 | 83.3 | 264.8 | 92.4 | 146.7 | 5.41 | 1105 |
| 1.9 | engine, late-game features on (above) | 1 | 16.5 | 55.1 | 175.2 | 60.6 | 82.0 | 8.25 | 1106 |

On 1.10 the plain game runs exactly as fast as 1.9 here, and the engine takes the logic tick from 147.1 ms to 88.0 ms (40 percent less), giving 47 percent more frames per second. That's a little less than on 1.9, but it's one run each, so treat the difference between the two builds as noise until I've measured more. *The "on" run used a build whose profiler couldn't yet time the frame limiter on 1.10, so its work ms/frame is just the frame interval. The released 1.2.0 times it, as the "off" run shows (limiter_hook=on). Nothing else in the two DLLs differed. Reports: `profiles/2026-12-13_tw110/`.

### The same kind of battle on Kane's Wrath 1.2 (2026-12-13)

Kane's Wrath can't load the Tiberium Wars save, so I built its own the same way: Bordertown Beatdown, me and 7 Brutal AIs all on team 1, 40000 credits, normal speed, me idle, saved at 40 minutes of game time with the engine off. I ran it once with the engine off and once with everything on at its defaults, D3D12 off, same 15 s offset and 360 s window, full screen 2560x1080, with the same build of the DLL in both runs (only `Enabled` differed).

| Game | Setup | Run | fps mean | frame ms p50 | p99 | work ms/frame* | logic fps | peak MB |
|---|---|---|---|---|---|---|---|---|
| KW 1.2 | off | 1 | 14.2 | 66.3 | 129.6 | 70.2 | 7.12 | 1205 |
| KW 1.2 | engine, everything on | 1 | 18.6 | 51.5 | 107.7 | 53.8 | 9.30 | 1207 |

That's 31 percent more frames per second and 31 percent more simulation steps per second (7.12 to 9.30), with memory unchanged. One run each, so the usual 1 to 2 percent run-to-run spread applies. This battle is lighter than the Tiberium Wars one (7.1 against 5.4 logic fps with everything off), so the two games' gains aren't directly comparable. *The profiler has no tick or frame-limiter timing on Kane's Wrath yet, so there's no logic tick ms column and work ms/frame is just the frame interval. Reports: `profiles/2026-12-13_kw12_late/` in the Kane's Wrath repository.

### Kane's Wrath 1.3 (2026-12-13)

1.3 can't load the 1.2 save, so it got its own: the same setup (Bordertown Beatdown, me and 7 Brutal AIs all on team 1, 40000 credits, normal speed, me idle, engine off), saved at 26 minutes of game time instead of 40 to keep the session short. Two 180 s captures, same 15 s offset, full screen 2560x1080, D3D12 off, the same DLL in both runs.

| Game | Setup | Run | fps mean | frame ms p50 | p99 | logic fps |
|---|---|---|---|---|---|---|
| KW 1.3 | off | 1 | 22.2 | 43.2 | 88.6 | 11.04 |
| KW 1.3 | engine, everything on | 1 | 25.1 | 36.9 | 89.2 | 12.57 |

13 percent more frames per second and 14 percent more simulation steps. The battle is 14 minutes younger and much lighter than the 1.2 one (11.0 against 7.1 logic fps with everything off), and the late-game features gain most when the game is crawling, so the two Kane's Wrath rows aren't comparable.

New skirmishes on 1.3 first crashed the moment they started, at cnc3ep1.dat+0x24d7b9, with or without the engine. The cause was a leftover mod entry in that PC's 1.3 configuration file (`add-config Patch103\config.txt` in `CNC3EP1_english_1.3.SkuDef`, which loaded an old mod's AI scripts and data). Without that line 1.3 plays normally.

# Release history

The notes of every public release, newest first. Only the newest release stays on the GitHub releases page.

## 1.2.0 (2026-12-13)

This release brings everything to the 2025 update (1.10), the version Steam and the EA app install by default. Until now 1.10 only got crash reports.

**Install**
1. Close the game.
2. Download `TWEngineSetup.exe` below.
3. Run it and press **I**. It finds both `RetailExe\1.9` and `RetailExe\1.10` and puts the right `d3d9.dll` into each. It replaces an older TWEngine. To uninstall, run it again and press **U**.

**What changed**
- Tiberium Wars 1.10 gets every improvement 1.9 has, including the late-game ones and the two single-player AI switches.
- On the same 40-minute battle loaded in 1.10, the game ran at 15.8 fps instead of 10.8, and the simulation at 7.9 updates per second instead of 5.4. One run each on my PC (i7-7700, RX 580), single player.
- In some countries 1.10 closes at start-up with "Failed to fetch Steam App Name!", with or without TWEngine. The game asks the Steam store for its own name and gets no answer where the store doesn't sell it. The installer adds a small `dinput8.dll` to the 1.10 folder that asks for the US entry instead. It changes nothing else. `AppNameRegionFix=0` under `[Steam]` in `TWEngine.ini` turns it off.
- The 4 GB flag option now covers 1.10 too.

1.9 gets the same improvements as in 1.1.0.

`README-TWEngine.txt` explains every switch. The SDK zip has the plugin header and a sample plugin. `SHA256SUMS.txt` lists the checksums of the files below. The installer puts `d3d9.dll` SHA-256 `b9c4d104446366f50d1e62419ae10399417d820ce0672f849b7f6c0d962a432e` into the 1.9 folder, and `d3d9.dll` `ec205d4d1857ae7bc3b858074187239dabd1d37a5b41b791a5158f35d40a9b0e` plus `dinput8.dll` `5d477a248c1a2694121635f33243f2ee3ae6399e3e9507ed67ae4d111f3e73c7` into the 1.10 folder.

## 1.1.0 (2026-12-13)

This release is for big late-game skirmishes. In my heaviest test, a 40-minute battle with 7 Brutal AIs, the game ran at 16.5 fps instead of 10.8, and the simulation at 8.3 updates per second instead of 5.4 (about 50 % faster). That's one run on my PC (i7-7700, RX 580) in single player; small games gain much less.

**Install**
1. Close the game.
2. Download `TWEngineSetup.exe` below.
3. Run it and press **I**. It replaces an older TWEngine. To uninstall, run it again and press **U**.

**What changed**
- Collision check: its pair table gets enough room for a crowded late game. Same results as before.
- "Closest unit in range" searches: less waiting on memory. Same results as before.
- `AISpecialPowerThrottle` (single player only, default 4): computer players check whether to use their units' special powers a quarter as often, so they use them a little less eagerly. Values 1 to 16; 1 restores the original.
- `AIBuffScanShare` (single player only, default 15): a computer player's units share one "nowhere to cast this buff" answer for a second instead of each searching the map.
- The two single-player switches turn themselves off in LAN and online games and while you watch a replay. A replay recorded with them on won't play back correctly; set both to 0 before a game you want to keep as a replay.
- The installer can set the 4 GB memory flag if your game doesn't have it (it asks, or use `--laa`), so you don't need a separate 4 GB patch.

Tiberium Wars 1.9 gets everything. On the 2025 update (1.10) only the crash reports work and the game plays normally. I measured no fps gain from the separate Direct3D 12 package in this battle.

`README-TWEngine.txt` explains every switch. The SDK zip has the plugin header and a sample plugin. `SHA256SUMS.txt` lists the checksums of the files below. The `d3d9.dll` the installer puts in your game folder has SHA-256 `63ac90327eb8c6cd07f07e92a812b55801989d04d4a607f9f8ca6edf05866dac`.

## 1.0.2 (2026-12-11), the first public release

Smoother big battles in Command & Conquer 3: Tiberium Wars, with every result unchanged.

TWEngine speeds up some of the slowest parts of the engine while the game runs: particle effects that slowed down as a match went on, a Windows lock paid thousands of times a frame, and simulation steps that waited on memory. Each improvement is proven to give the game's own answers, so saves, replays and online games are safe. It also writes a crash report if the game crashes, and gives modders native plugins and a profiler. Two experimental switches are off by default.

Works on Tiberium Wars 1.9 from any store. On the 2025 update (1.10) the improvements stay off and the game plays normally.

**Install**
1. Close the game.
2. Download `TWEngineSetup.exe` below.
3. Run it and press **I**. To uninstall, run it again and press **U**.

`README-TWEngine.txt` explains every switch. The SDK zip has the plugin header and a sample plugin. `SHA256SUMS.txt` lists the checksums, including the `d3d9.dll` inside the installer.


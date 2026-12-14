# Engine Improvements for C&C 3: Tiberium Wars (TWEngine)

TWEngine is a `d3d9.dll` that sits beside the game and speeds up some of the slowest parts of the Tiberium Wars
engine while it runs. It's made for big late-game skirmishes against several computer players, where the game
usually crawls.

In my heaviest test, a 40-minute battle with 7 Brutal AIs, the game ran about 50 % faster with it. It also writes a
crash report when the game crashes, and the installer can set the 4 GB memory flag for you, so you don't need a
separate 4 GB patch. It works on 1.9 and on the 2025 update (1.10), and with mods that run on either.

Two of its speed-ups change how the computer players behave, so they only work in single player. They switch
themselves off online, in LAN games and in replays. Everything else gives the game's exact results.

## Supported versions

- Tiberium Wars 1.9 from any store (retail, The First Decade, Origin, Steam), with or without the 4 GB patch: everything.
- The 2025 update (1.10), the default for the base game on Steam and the EA app: everything.

Steam keeps each version in its own folder (`RetailExe\1.9`, `RetailExe\1.10`). The installer finds both and puts the
right `d3d9.dll` into each. Any other version installs too, but the speed-ups stay off on it (`TWEngine.log` says so).
- Kane's Wrath has its own edition: [Engine Improvements for Kane's Wrath](https://github.com/VFacure/CNC3-KW_Engine_Improvements).

## Evidence

I loaded the same saved battle (Bordertown Beatdown, me and 7 Brutal AIs, 40 minutes in, several hundred units)
and recorded 360 seconds with the built-in profiler, at 2560x1080 on an i7-7700 with an RX 580.

| Setup | fps | Simulation updates per second |
|---|---|---|
| 1.9 without TWEngine (mean of 3 runs) | 10.8 | 5.4 |
| 1.9 with TWEngine 1.1.0 (1 run) | 16.5 | 8.3 |
| 1.10 without TWEngine (1 run) | 10.8 | 5.4 |
| 1.10 with TWEngine 1.2.0 (1 run) | 15.8 | 7.9 |

Those are single runs with TWEngine on my one PC, in single player, so take it as my number and not a promise. Runs of the
same setup differ by 1 to 2 %. Part of the gain comes from the two single-player AI switches. Small games and 1v1s
gain much less. I can't show any fps gain from the separate Direct3D 12 package in this battle. The full tables
are in [`docs/BENCHMARKS.md`](docs/BENCHMARKS.md).

Some players tell me the game crashes less with TWEngine and the 4 GB flag. That's their experience; I haven't
measured it.

## Install

1. Close the game.
2. Download `TWEngineSetup.exe` from [Releases](https://github.com/VFacure/CNC3-TW_Engine_Improvements/releases/latest).
3. Run it and press I to install. If it doesn't find your game, run
   `TWEngineSetup.exe install --path "<game folder>"`.
4. If the game can only use 2 GB of memory, the installer asks whether to set the 4 GB flag (or pass `--laa`).
   Big 8-player battles need more than 2 GB.

To uninstall, close the game, run `TWEngineSetup.exe` and press U. It puts back every file it replaced, including
the original game executable if it set the 4 GB flag. It never touches your saves, replays or game data.

An existing `d3d9.dll`, such as the [Direct3D 12 package](https://github.com/VFacure/CNC3-TW_D3D12), is kept and
loaded through TWEngine.

### "Failed to fetch Steam App Name!"

In some countries the 2025 update closes right at start-up with this message, with or without TWEngine. The game
asks the Steam store for its own name, and where the store doesn't sell the game it gets no answer. For 1.10 the
installer also adds a small `dinput8.dll` that asks the store for the US entry instead. It changes nothing else
and logs what it did in `TWEngine_startup.log`. To turn it off, set `AppNameRegionFix=0` under `[Steam]` in
`TWEngine.ini`. If another mod already uses `dinput8.dll`, the installer keeps it and loads it through the fix.

## Single player and replays

`AISpecialPowerThrottle` (default 4) makes the computer players check whether to use their units' special powers a
quarter as often, so they use them a little less eagerly. `AIBuffScanShare` lets a computer player's units share one
"nowhere to cast this buff" answer for a second instead of each searching the map. Both act only in single player.

A replay you record with them on won't play back correctly. If you want to keep a replay, set both to 0 in
`TWEngine.ini` before the game. `AISpecialPowerThrottle` takes 1 to 16; 1 restores the original behaviour.

Online play with friends who don't have TWEngine works: the switches that stay on there give the game's own results.

## Reporting bugs

Open an issue with the crash report (`TWEngine_crash_*.txt` beside `cnc3game.dat`) and `TWEngine.log`. They say
whether TWEngine, a mod, a driver or the game crashed.

## What it does

- Faster lookups in the collision check's pair table, and a faster "closest unit in range" search.
- The AI's special-power checks, less often (single player only).
- Particle buffers refilled through an index instead of a rescan of every particle.
- A cheaper lock around Direct3D calls.
- Less waiting on memory in the simulation's unit lists and update schedule.
- Faster unit-flag and condition-event checks.
- Crash and out-of-memory reports.
- A profiler (Scroll Lock) and native plugins for modders.

Every switch is in `TWEngine.ini`, explained line by line in `README-TWEngine.txt`. Two experimental ones (a second
drawing thread, and one frame per tick when the game falls behind) are off by default.

Goes well with [Minimap Rotator](https://github.com/VFacure/CNC3-TW_Minimap_Rotator) and
[Zoom Limit Remover](https://github.com/VFacure/CNC3-TW_Zoom_LimitRemover).

## Credits

- Hooks by [MinHook](https://github.com/TsudaKageyu/minhook) (Tsuda Kageyu, BSD licence; see `third_party/minhook`).
- Command & Conquer 3 is a trademark of Electronic Arts. This mod is not affiliated with or endorsed by EA.

---

## For modders / building from source

### What the DLL does

`d3d9.dll` loads beside `cnc3game.dat` as a Direct3D 9 proxy. It forwards Direct3D to Windows (or to the next
wrapper in the chain) and installs its improvements in memory with MinHook. It never writes the game executable,
the `.big` archives, saves or replays. It runs no background service and contains no network code. Its only file
output is `TWEngine.log`, the crash reports, and profiler reports when you ask for one.

It recognises the 1.9 engine by its code, not by one exact file. Every engine address it uses lives in the generated
site headers (`src/sites_tw19.h`), and each improvement checks the bytes it patches before touching them. If they
differ, that improvement stays off and the log says why.

### Plugins and profiler

- **Plugins** (`[Plugins]` in `TWEngine.ini`, on by default): native DLLs in `RetailExe\<version>\TWEnginePlugins` (or a
  mod's own `TWEnginePlugins` folder with `ModPlugins=1`) can run code every frame and every logic tick, patch the
  game where its bytes match, and add new Lua functions for map and mod scripts. The `sdk/` folder has the C header
  and a sample plugin, and [`docs/PLUGINS.md`](docs/PLUGINS.md) has the details. A plugin that changes the simulation
  desyncs online games unless every player has it.
- **Profiler** (`[Profiler]`, armed by default): press **Scroll Lock** in game to record up to three minutes, then
  read `TWEngine_profile_<date>_<time>.txt` beside the game. It records nothing until you press the key.

### How each improvement was proven

Each one has a write-up in `docs/` with the measurement that led to it and its test (for the exact ones, the test
that proves it changes no result): [`RENDER_LOCK.md`](docs/RENDER_LOCK.md), [`PARTICLE_SCAN.md`](docs/PARTICLE_SCAN.md),
[`PARTITION_QUERY.md`](docs/PARTITION_QUERY.md), [`BITSETS.md`](docs/BITSETS.md),
[`CONDITION_EVENTS.md`](docs/CONDITION_EVENTS.md), [`UPDATE_PREFETCH.md`](docs/UPDATE_PREFETCH.md),
[`BROADPHASE_PAIRHASH.md`](docs/BROADPHASE_PAIRHASH.md), [`PARTITION_QUERY_FAST.md`](docs/PARTITION_QUERY_FAST.md),
the single-player ones [`AI_THROTTLE.md`](docs/AI_THROTTLE.md) and their gate [`SP_GATE.md`](docs/SP_GATE.md), and for
the experimental ones [`D3D9_THREAD.md`](docs/D3D9_THREAD.md) and [`RENDER_ONCE.md`](docs/RENDER_ONCE.md).
[`NEUTRALITY.md`](docs/NEUTRALITY.md) lists every switch with its default and whether it can change the simulation.
The engine tests load the real game file as an image (they never run the game) and compare the game's own code
with the improved path.

### Build

On Windows, install [Zig 0.13.0](https://ziglang.org/download/0.13.0/), then:

```powershell
.\build.ps1 -ZigPath C:\Tools\zig\zig.exe
$env:TWENG_EXE = 'C:\Games\CNC3\RetailExe\1.9\cnc3game.dat'   # or copy it to sandbox\exe\
.\test.ps1
```

`build.ps1` writes `build\d3d9.dll`, the test programs, `build\TWEngineSetup.exe` and a player package in
`dist-dev\`. With `-Release` it also writes `dist\TWEngine-<version>`, which is never overwritten once it exists.
The version is in `src/game.h`.

This repository is also the shared source of the Kane's Wrath edition:
[CNC3-KW_Engine_Improvements](https://github.com/VFacure/CNC3-KW_Engine_Improvements) builds it with
`build.ps1 -Game KW` from a checkout of this repository beside it.

No game files are stored here.

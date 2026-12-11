# Engine Improvements for C&C 3: Tiberium Wars (TWEngine)

**Big battles, less stutter. Same game.**

Eight armies on the field, particles everywhere, and the frame rate sinks just when the fight gets good. TWEngine
fixes some of the slowest parts of the Tiberium Wars engine while the game runs, so large late-game battles play
more smoothly. Every unit, shot and result stays exactly as it was.

## What you get

- **Smoother big battles.** Particle effects no longer get slower and slower as a match goes on. Drawing calls stop
  paying for a Windows lock thousands of times a frame. The simulation spends less time waiting on memory, and its
  unit-flag and condition-event checks run faster.
- **Exactly the same results.** Each improvement is proven against the game's own code to give identical answers, so
  saves, replays and online games are safe. You can play online with friends who don't have it.
- **Crash reports that help.** If the game crashes, TWEngine writes a short report (what failed, where, and which
  DLLs were loaded) beside the game, so you can tell whether the game, a mod or a driver was at fault.
- **Works with your mods.** It sits beside the base game, so every mod that runs on Tiberium Wars 1.9 gets it too.
- **Easy to undo.** The installer backs up anything it replaces and restores it byte for byte on uninstall. It never
  changes your saves, replays or game data.

Two experimental switches (a second drawing thread, and drawing one frame per tick when the game falls behind) are
**off by default**. Leave them off unless you want to try them.

## Install

1. Close the game.
2. Download `TWEngineSetup.exe` from [Releases](https://github.com/VFacure/CNC3-TW_Engine_Improvements/releases/latest).
3. Run it and press **I** to install. It finds your game; if it doesn't, run
   `TWEngineSetup.exe install --path "<game folder>"`.

**Uninstall:** close the game, run `TWEngineSetup.exe` and press **U**.

The installer can also set the usual "4 GB patch" flag on the game, if it isn't set already. Big 8-player battles
need more than 2 GB of memory. Uninstall puts the original file back.

## Compatibility

- **Tiberium Wars 1.9** from any store (retail, The First Decade, Origin, Steam), with or without the 4 GB patch,
  gets every improvement. Most mods run on 1.9.
- On the **2025 update (1.10)**, the default for the base game on Steam and the EA app, the engine improvements stay
  off and `TWEngine.log` says so. Crash reports still work, and the game plays normally.
- Works alongside other Direct3D wrappers, such as the
  [Direct3D 12 package](https://github.com/VFacure/CNC3-TW_D3D12): the installer keeps an existing `d3d9.dll` and
  loads it through TWEngine.
- Playing **Kane's Wrath**? Get [Engine Improvements for Kane's Wrath](https://github.com/VFacure/CNC3-KW_Engine_Improvements).
- Goes well with [Minimap Rotator](https://github.com/VFacure/CNC3-TW_Minimap_Rotator) and
  [Zoom Limit Remover](https://github.com/VFacure/CNC3-TW_Zoom_LimitRemover).

Every switch is in `TWEngine.ini` beside the game, explained line by line in `README-TWEngine.txt`.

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

- **Plugins** (`[Plugins]` in `TWEngine.ini`, on by default): native DLLs in `RetailExe\1.9\TWEnginePlugins` (or a
  mod's own `TWEnginePlugins` folder with `ModPlugins=1`) can run code every frame and every logic tick, patch the
  game where its bytes match, and add new Lua functions for map and mod scripts. The `sdk/` folder has the C header
  and a sample plugin, and [`docs/PLUGINS.md`](docs/PLUGINS.md) has the details. A plugin that changes the simulation
  desyncs online games unless every player has it.
- **Profiler** (`[Profiler]`, armed by default): press **Scroll Lock** in game to record up to three minutes, then
  read `TWEngine_profile_<date>_<time>.txt` beside the game. It records nothing until you press the key.

### How each improvement was proven

Each one has a write-up in `docs/` with the measurement that led to it and the test that proves it changes no
result: [`RENDER_LOCK.md`](docs/RENDER_LOCK.md), [`PARTICLE_SCAN.md`](docs/PARTICLE_SCAN.md),
[`PARTITION_QUERY.md`](docs/PARTITION_QUERY.md), [`BITSETS.md`](docs/BITSETS.md),
[`CONDITION_EVENTS.md`](docs/CONDITION_EVENTS.md), [`UPDATE_PREFETCH.md`](docs/UPDATE_PREFETCH.md), and for the
experimental ones [`D3D9_THREAD.md`](docs/D3D9_THREAD.md) and [`RENDER_ONCE.md`](docs/RENDER_ONCE.md).
[`NEUTRALITY.md`](docs/NEUTRALITY.md) lists every switch with its default and why it cannot change the simulation.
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

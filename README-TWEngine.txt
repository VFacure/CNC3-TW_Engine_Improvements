TWEngine 1.2.0 - engine improvements for Command & Conquer 3: Tiberium Wars
=============================================================================================

WHAT IT IS
A small d3d9.dll placed beside the game executable. When the game starts it applies
improvements in memory. It never changes the game executable, the game data, saves or replays.
It installs on any build of the game. Its engine improvements need the engine code of Tiberium Wars
1.9 or of the 2025 update (1.10, the default for the base game on Steam and the EA app), and it
recognises that code itself, not one exact file: either build from any store, with or without the
4 GB patch, gets every improvement. Steam keeps each build in its own folder (RetailExe\1.9,
RetailExe\1.10); the installer finds both and puts the right d3d9.dll into each. On any other build
each improvement stays off, TWEngine.log says so, and the rest still works: Direct3D passes through
(and chains TWD3D12 or another wrapper), crash reports are written.
It works with mods that use the stock executable of either build.

HOW MUCH FASTER
In my heaviest test, a 40-minute skirmish with 7 Brutal AIs and several hundred units on Bordertown
Beatdown, the game ran at 10.8 fps without TWEngine and 16.5 fps with 1.1.0, and the simulation went
from 5.4 to 8.3 updates per second (about 50 % faster). That is one run on my PC (i7-7700, RX 580), in
single player. The same battle on the 2025 update (1.10) went from 10.8 to 15.8 fps and from 5.4 to
7.9 updates per second with 1.2.0. Part of that comes from the two AI switches below, which only work in single player.
Small games and 1v1s gain much less, because they weren't slow in these places to begin with.

THE IMPROVEMENTS (TWEngine.ini, section [Engine]; 1 = on, 0 = off)
  Enabled=1             Master switch. 0 turns every improvement below off (the profiler still
                        works), which is how you measure "before".
  FastRenderLock=1      The game wraps its Direct3D calls in a Windows kernel lock and pays a
                        system call for each of thousands of calls per frame. This swaps it for an
                        equivalent lock that stays in the program (about 9 times cheaper per call,
                        measured). Rendering only. Risk: low; it behaves identically except if the
                        game were already hung for 20 seconds.
  ParticleBucketScan=1  To refill each particle vertex buffer, the game rescanned every particle in
                        the scene, so the cost grew with the square of the number of particles
                        (the later the match, the worse). This finds each buffer's particles
                        through an index instead. The vertex data and its order are identical
                        (proven by tests running the game's own code). Rendering only. Risk: low.
  PartitionPrefetch=1   Every "what is near this point" question of the simulation (splash damage,
                        area effects, AI scans) walks long lists of objects scattered in memory, and
                        the CPU waits for each one. This asks the CPU to fetch the next objects in
                        advance. The game's own code still does every step, in the same order, with
                        the same numbers: only the waiting is shorter (proven identical by tests on
                        the game's own code). Simulation-side, but it changes no result. Risk: low.
  FastBitFlags=1        The game describes units and states with sets of 672 yes/no flags and tests
                        them constantly (for example to choose which condition rule applies). Its
                        tests used slow, old-style CPU string instructions; this replaces six of them
                        with modern vector instructions that give exactly the same answers (checked
                        on about 28 000 inputs against the game's own code). Risk: low.
  FastConditionEvents=1 Each time a unit changes state, the game checks every scripted
                        "model condition" event to see which ones start now. This does the same
                        check, entry by entry in the same order, with the tests written inline
                        (proven identical by tests on the game's own code, including scripts that
                        add events while the check runs). Small gain. Risk: low.
  UpdatePrefetch=1      Every game tick the game looks at each unit's update schedule to see what is
                        due; the schedules are scattered in memory. This asks the CPU to fetch them a
                        few entries in advance. Same instructions on the same data. Small gain.
                        Risk: low.
  BroadphasePairHash=1  The collision check keeps a table of every pair of objects that are close to
                        each other. In a crowded late game that table is far too small for the number of
                        pairs, and looking pairs up in it took about a tenth of the game's busy thread.
                        This gives it more room. Same pairs, same collisions, same order (proven by tests
                        on the game's own code). In my late-game test save each game tick took 14 % less
                        time. Risk: low.
  AISpecialPowerThrottle=4
                        SINGLE PLAYER ONLY. In big late games the computer players spend about a
                        quarter of the game's time deciding whether to use their units' special
                        powers, and every check searches the map around the unit. With 4 they check
                        a quarter as often, so they use their powers a little less eagerly, up to a
                        few seconds later. This changes how the AI plays, so it switches itself off
                        in online and LAN games and when watching a replay. Values 1 to 16;
                        1 restores the original behaviour.
  AIBuffScanShare=15     SINGLE PLAYER ONLY. To decide where to cast an area buff, every unit of a computer
                        player that has one searches around all of that player's units, and nearly always
                        finds nothing. With this, when one unit finds nothing, the same player's other units
                        with that buff take that answer for 15 game frames (one second) instead of searching
                        again. Switches itself off online, in LAN games and in replays. 0 = off.
  PartitionQueryFast=1  The computer players ask the map "what is the closest unit within this range" many
                        times per second. This answers the same questions with less waiting on memory and
                        a faster queue. Same answers (proven by tests against the game's own code).
  D3DThread=0           EXPERIMENTAL, OFF by default. The game waits for the Direct3D runtime and the
                        graphics driver on its one busy thread (about 6 % of it in an 8-AI game, more in
                        big battles). With 1, the drawing commands go to a second thread that talks to
                        Direct3D while the game carries on. The picture is the same (pixel for pixel in
                        tests on native Direct3D 9 and on Direct3D 12) and the game's logic cannot be
                        affected, but it has not been played yet: if the game crashes or shows glitches
                        with it, set it back to 0. 2 = only count Direct3D calls for the profiler report.
  RenderOncePerTick=0   EXPERIMENTAL, OFF by default. The game always draws two frames for every
                        game tick, even when it cannot keep up (8 Brutal AIs: the game runs at half
                        speed and half of each frame is drawing). With 1, when the game has been
                        behind for a few ticks it draws one frame per tick instead, so the game itself
                        runs faster while the frame rate is lower; it switches back when there is time
                        again and never runs faster than normal speed. The game's logic runs the same
                        steps in the same order, but this cannot be proven safe for online games,
                        so it acts only in campaign and skirmish and switches itself off in LAN and
                        online games. Animations may look less smooth while it is active.
Every switch that is on by default gives the game's exact results, except AISpecialPowerThrottle and
AIBuffScanShare. Those two change how the computer players play, so they only work in single player:
they switch themselves off in LAN and online games and while you watch a replay. A replay you record
with them on won't play back correctly (it stops early or goes its own way); set both to 0 before
recording a game you want to keep as a replay. Online play with friends who don't have TWEngine works.

CRASH REPORTS (TWEngine.ini, section [CrashReport]; on)
When the game crashes, TWEngine writes TWEngine_crash_<date>_<time>_<id>.txt beside cnc3game.dat (what
went wrong, at which address in which file, the call stack and the loaded DLLs) and a small .dmp file
for debuggers, then hands the crash to the game's own crash handling exactly as before. Nothing runs
while the game is healthy. Keep=10 keeps the last ten reports; MiniDump=0 skips the .dmp file.
Please send these files with any crash report: they say whether TWEngine, a mod, a driver or the game
itself crashed.
The game's own "Out of memory" message is not a crash, so OutOfMemory=1 adds a report for it too
(TWEngine_crash_..._oom1.txt): how much memory was requested and how full and fragmented the game's
memory was at that moment. The message then appears exactly as before.

PLUGINS FOR MODDERS (TWEngine.ini, section [Plugins]; on by default)
Enabled=1 (the default) loads native plugin DLLs from RetailExe\<version>\TWEnginePlugins (nothing is loaded if
that folder does not exist; Enabled=0 turns plugins off); ModPlugins=1 also loads them
from the TWEnginePlugins folder of the mod you start. Plugins can run code every frame and every logic
tick and patch the game, but only where the game's bytes are exactly what the plugin expects. A plugin
that changes the simulation will desync online games unless every player has it. Only install plugins
you trust: a plugin DLL runs native code inside the game. The SDK folder has the C header and a sample plugin.
Plugins can also add new functions to the game's Lua scripting (for map and mod scripts). They
can never replace the game's own script functions. A mod whose scripts call such functions needs the
plugin on every player's machine.

PROFILER (TWEngine.ini, section [Profiler])
Enabled=1 by default (armed). While armed it records nothing until you press Scroll Lock (a chime), and
stops by itself after 3 minutes (another sound) or when you press Scroll Lock again. The report
TWEngine_profile_<date>_<time>.txt appears beside cnc3game.dat and says which improvements and
which renderer were active. With FileIO=1 it also counts the game's file reads (for a capture of a
loading screen); it only counts, files are read exactly as before.

INSTALL / UNINSTALL
Close the game. Run TWEngineSetup.exe and press I to install or U to uninstall
(or: TWEngineSetup.exe install | uninstall | status, optionally --path "<game folder>").
- It installs on any build of the game; status says whether the engine improvements apply to yours.
  It refuses only a cnc3game.dat that is not a Windows game executable, and then changes nothing.
- 4 GB flag (optional): if your cnc3game.dat can use only 2 GB of memory, install asks whether to set
  the usual "4 GB patch" flag (or use: install --laa). Big 8-player battles need more than 2 GB.
  This is offered on the 1.9 and 1.10 engines only, where it is tested; another build's file is left as it is.
  It is one bit in cnc3game.dat; uninstall puts the original file back (checked byte for byte). Other
  tools that check the exact file hash of cnc3game.dat may not recognise it while the flag is on.
- An existing d3d9.dll (another wrapper, or the separate TWD3D12 package) is kept and loaded
  through TWEngine; uninstall puts it back exactly.
- 2025 update only: in some countries 1.10 closes at start-up with "Failed to fetch Steam App Name!"
  (with or without TWEngine): the game asks the Steam store for its own name, and where the store
  doesn't sell the game it gets no answer. The installer also adds a small dinput8.dll to RetailExe\1.10
  that asks the store for the US entry instead ([Steam] AppNameRegionFix=1 in TWEngine.ini; 0 = off).
  It changes nothing else and logs what it did in TWEngine_startup.log. An existing dinput8.dll (another
  mod) is kept and loaded through it; uninstall puts it back exactly.
- Uninstall restores every file it replaced and checks each one byte for byte.
- Leaving TWEngine installed with Enabled=0 is the same as the plain game plus an idle profiler.

KNOWN LIMITS
- The improvements are verified with automated tests on the game's own code and have been played
  in a live game. Please report crashes, missing or flickering particles, or any visual change.

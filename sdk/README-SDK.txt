TWEngine plugin SDK (API version 2)
===================================
A plugin is a 32-bit Windows DLL exporting  int __cdecl TWE_PluginInit(const TWE_Api *api).
twengine_plugin.h documents every API call and the rules; sample_plugin.c is a complete example
(counts frames and logic ticks and logs them; it changes nothing in the game).

Build the sample with Zig 0.13.0 (any 32-bit C compiler works):
  zig cc -target x86-windows-gnu -shared -O2 -I. sample_plugin.c -o sample_plugin.dll

Install: copy the DLL into RetailExe\1.9\TWEnginePlugins (or <your mod>\TWEnginePlugins), and set
[Plugins] Enabled=1 (and ModPlugins=1 for the mod folder) in TWEngine.ini. TWEngine.log lists what loaded.

What the API gives you: TWEngine and executable identity, logging, byte-checked patching and function
hooking (refused unless the target bytes are exactly the ones you expect and the executable is a known
version), a callback before every rendered frame, a callback after every logic tick, and the GameLogic
object and logic frame number.
Version 2 (TWEngine 0.9.0) adds script functions: script_register("Name", fn) makes a new global
function available to the game's Lua scripts (map scripts and mod scripts), with helpers to read the
arguments and push results. Existing names (the game's own script functions) cannot be replaced.
Script functions run inside the simulation: they must be deterministic, and a mod whose scripts call
them needs the plugin on every player's machine. Check api->size >= TWE_API_V2_SIZE before using them.

Determinism: online play, saves and replays require every player's simulation to be identical. A plugin
that changes anything the simulation reads must be installed by every player in the game, or the game
will desync. Observing (reading state, drawing, logging) is safe.

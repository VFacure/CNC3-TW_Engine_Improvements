# Plugin loader (`src/plugins.c`, `sdk/`, toggle `[Plugins] Enabled` / `ModPlugins`, both OFF)

New capability for modders (owner, 2026-11-13: "hooks or an extension API that mods can use").
- Loads `RetailExe\1.9\TWEnginePlugins\*.dll` and, with `ModPlugins=1`, `<mod folder>\TWEnginePlugins\*.dll`
  (mod folder = folder of the `-modConfig` .skudef on the command line), in name order, on the main thread at
  TWEngine init (first `Direct3DCreate9`, after the engine improvements). `TWE_PluginInit` returning 0 unloads.
- API v1 (`sdk/twengine_plugin.h`): identity, log, byte-gated `patch` and MinHook `hook` (refused on unknown
  exe, mismatched bytes, unmapped memory), `on_frame` (before each outer Present, outside the profiler's Present
  timing), `on_logic_tick` (lazy MinHook on GameLogic::update 0x5BFD87, gated on its 9 prologue bytes; fires when
  the logic frame counter changed), `game_logic` / `logic_frame`.
- Default OFF: with Enabled=0 nothing is loaded and the only cost is an empty loop per Present.
- Risk: plugins are native code; mod plugins are a new code-execution path for downloaded mods, hence the separate
  `ModPlugins` switch. Plugins that change the simulation desync online games unless every player has them.
- Tests (`tests/test_plugins.c`): load from a folder, junk file skipped, init and logging, frame callbacks, patch
  and hook refusals and success, original callable after hooking. **Not verified in game:** the logic-tick hook
  (bytes checked against the image; the callback path needs a live game).

## E11 Script functions for plugins (API v2, TWEngine 0.9.0)
TW 1.9 embeds **Lua 4.0.1** (`$Lua: Lua 4.0.1` string at 0xAD13E8); its C API is statically linked in lapi.c order:
`lua_gettop 0x8A8471`, `lua_settop 0x8A8484`, `lua_type 0x8A859A`, `lua_tonumber 0x8A8802` (returns double),
`lua_tostring 0x8A8883`, `lua_pushnil 0x8A89E3`, `lua_pushnumber 0x8A8A5A` (double), `lua_pushstring 0x8A8AEA`,
`lua_pushcclosure 0x8A8B3B`, `lua_getglobal 0x8A8BCD`, `lua_setglobal 0x8A8E97`, `lua_open 0x8B0DA9`,
`lua_dobuffer 0x8ABB3D` (all cdecl). TheLuaScriptEngine is `[0xC0E0D4]`, its `lua_State*` at +0x18; `0x60F6DC`
creates the state when it is null and registers the game's 36 script functions (`_ALERT`, `GetFrame`,
`EvaluateCondition`, `ExecuteAction`, `Object*`, `GetRandomNumber`, ...). Every site is checked by its first 16
bytes (`src/lua_sites.h`, generated from the image; also checked in `test_engine_image`).
`src/scriptapi.c`: `script_register(name, fn)` validates the name (identifier, <= 63 chars, no duplicates);
registrations are added to each new state right after the game's own (MinHook on 0x60F6DC, installed only when a
plugin registers) and at once to an existing state. A name that is already a global is refused when applied, so
the game's script functions can never be replaced. Accessors call the game's own API. Nothing runs unless a plugin
registers a function; script functions run in the simulation and must be deterministic (SDK header and README).
Test: `tests/test_engine_script.c` (engine-image host): the engine's `lua_open` creates a real state, plugin
functions are registered, a chunk compiled and run by the engine's `lua_dobuffer` calls them (numbers, strings,
numeric-string conversion, argument types, multiple results, 1000 calls in a loop), an existing global keeps its
value, invalid/duplicate/long names are refused. `test_plugins`: refused cleanly on an unknown executable.
Not verified in game: the init hook's timing in a real match (the sample plugin's `TWE_SampleSum` is the probe).

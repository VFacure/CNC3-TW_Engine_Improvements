/* TWEngine plugin API, version 2 (version 1 fields unchanged; version 2 appends script functions).
   A plugin is a 32-bit DLL that exports
       int __cdecl TWE_PluginInit(const TWE_Api *api);
   TWEngine loads plugins when [Plugins] Enabled=1 in TWEngine.ini:
     - every *.dll in the folder TWEnginePlugins beside TWEngine's d3d9.dll (RetailExe\1.9), and
     - with [Plugins] ModPlugins=1, every *.dll in <mod folder>\TWEnginePlugins of the mod the game was
       started with (-modConfig "...\Mod.skudef"); these run native code shipped with a mod, so only
       enable this for mods you trust.
   Plugins load in name order on the game's main thread, before the first frame, after TWEngine has
   identified the executable and applied its own improvements. Return nonzero from TWE_PluginInit to stay
   loaded; zero unloads the plugin.

   Rules for plugins (TWEngine cannot enforce them; breaking them breaks online play, saves and replays):
   - Anything that changes the simulation must be identical on every player's machine, or games desync.
   - Callbacks run on the main thread inside the game loop: keep them short, never block.
   - The logic-tick callback runs right after a logic tick, with the engine's floating-point mode
     (x87 single precision, round to nearest). Restore any FP or SSE control state you change.
   - Patch and hook only through the API below: it refuses to write unless the bytes at the address are
     exactly the ones you expect, so a plugin built for one executable cannot damage another. */
#pragma once
#include <stdint.h>

#define TWE_PLUGIN_API_VERSION 2

enum { TWE_EXE_UNKNOWN_KIND = 0, TWE_EXE_TW19_KIND = 1 };

typedef void (__cdecl *TWE_TickFn)(uint32_t logic_frame, void *ctx);   /* after each logic tick */
typedef void (__cdecl *TWE_FrameFn)(void *ctx);                         /* before each Present */

typedef struct TWE_Api {
    uint32_t api_version;            /* TWE_PLUGIN_API_VERSION of the loading TWEngine */
    uint32_t size;                   /* sizeof(TWE_Api) of the loading TWEngine */
    const char *engine_version;      /* e.g. "0.4.0" */
    int exe_kind;                    /* TWE_EXE_TW19_KIND, or TWE_EXE_UNKNOWN_KIND (then patch/hook refuse) */
    const char *exe_sha256;          /* canonical SHA-256 of the game executable (LAA bit cleared), hex */
    uint32_t main_thread_id;
    void (__cdecl *log)(const char *fmt, ...);   /* one line into TWEngine.log */

    /* Overwrites n bytes at `at` with `bytes` if the current bytes equal `expect`. 1 = done, 0 = refused. */
    int (__cdecl *patch)(uintptr_t at, const void *expect, const void *bytes, uint32_t n);
    /* Detours the function at `at` to `detour` (MinHook) if its first n bytes equal `expect` (n >= 5).
       *original receives a callable pointer to the original function. 1 = done, 0 = refused. */
    int (__cdecl *hook)(uintptr_t at, const void *expect, uint32_t n, void *detour, void **original);

    /* Callbacks (up to 16 each). 1 = registered. */
    int (__cdecl *on_logic_tick)(TWE_TickFn fn, void *ctx);
    int (__cdecl *on_frame)(TWE_FrameFn fn, void *ctx);

    /* Engine state (0 when unknown): the GameLogic object and its logic frame counter. */
    void *(__cdecl *game_logic)(void);
    uint32_t (__cdecl *logic_frame)(void);

    /* ---- version 2 (TWEngine 0.9.0): script functions. Check api->size >= TWE_API_V2_SIZE first. ----
       script_register adds a global function to the game's Lua 4.0 scripting (the language of the game's
       scripts and of mod scripts), available from the next time the game creates its script state (and at
       once if one exists). The name must be a plain identifier (letters, digits, _; at most 63 characters)
       and must not already exist: the game's own script functions can never be replaced. 1 = accepted.
       A script function receives the script state `L`; read arguments with script_argc/type/number/string
       (index 1 = first argument), push results with script_push_*, and return how many results it pushed.
       Script functions run inside the game's simulation: they must give the same results on every
       player's machine (no clocks, no randomness of your own, no files that differ between players), or
       online games and replays desync. Mods that call them need this plugin on every player's machine. */
    int (__cdecl *script_register)(const char *name, int (__cdecl *fn)(void *L));
    int (__cdecl *script_argc)(void *L);
    int (__cdecl *script_type)(void *L, int idx);       /* TWE_SCRIPT_* */
    double (__cdecl *script_number)(void *L, int idx);  /* 0 if not a number (or a numeric string) */
    const char *(__cdecl *script_string)(void *L, int idx);   /* NULL if not a string or number */
    void (__cdecl *script_push_nil)(void *L);
    void (__cdecl *script_push_number)(void *L, double v);
    void (__cdecl *script_push_string)(void *L, const char *s);
} TWE_Api;

enum { TWE_SCRIPT_NONE = -1, TWE_SCRIPT_USERDATA = 0, TWE_SCRIPT_NIL = 1, TWE_SCRIPT_NUMBER = 2, TWE_SCRIPT_STRING = 3,
       TWE_SCRIPT_TABLE = 4, TWE_SCRIPT_FUNCTION = 5 };
#define TWE_API_V2_SIZE ((uint32_t)(sizeof(TWE_Api)))

#ifndef TWE_HOST
#ifdef __cplusplus
extern "C"
#endif
__declspec(dllexport) int __cdecl TWE_PluginInit(const TWE_Api *api);
#endif

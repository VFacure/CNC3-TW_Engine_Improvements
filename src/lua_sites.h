/* The game's Lua 4.0.1 C API (statically linked, lapi.c order) and the script-engine init used by the plugin
   script API (scriptapi.c); every site is checked by its first 16 bytes, also against the real image in
   tests/test_engine_image.c. Addresses and bytes come from the generated sites_*.h (game.h). */
#pragma once
#include <stdint.h>
#include <string.h>
#include "game.h"

typedef struct { const char *name; uintptr_t at; uint8_t head[16]; } TweLuaSite;
static const TweLuaSite twe_lua_sites[] = { TWE_S_LUA_SITES };
enum { TWE_LUA_GETTOP, TWE_LUA_SETTOP, TWE_LUA_TYPE, TWE_LUA_TONUMBER, TWE_LUA_TOSTRING, TWE_LUA_PUSHNIL, TWE_LUA_PUSHNUMBER,
       TWE_LUA_PUSHSTRING, TWE_LUA_PUSHCCLOSURE, TWE_LUA_GETGLOBAL, TWE_LUA_SETGLOBAL, TWE_LUA_OPEN, TWE_LUA_DOBUFFER,
       TWE_LUA_ENGINE_INIT, TWE_LUA_NSITES };
_Static_assert(sizeof twe_lua_sites / sizeof *twe_lua_sites == TWE_LUA_NSITES, "one site per API function");
#define TWE_LUA_ENGINE_GLOBAL TWE_S_LUA_ENGINE_GLOBAL   /* TheLuaScriptEngine* */
#define TWE_LUA_STATE_OFFSET  0x18u       /* lua_State* in the engine object (same in TW and KW: engine_init head) */

static inline int twe_lua_sites_ok(void) {
    for (int i = 0; i < TWE_LUA_NSITES; i++) if (memcmp((const void *)twe_lua_sites[i].at, twe_lua_sites[i].head, 16)) return 0;
    return 1;
}

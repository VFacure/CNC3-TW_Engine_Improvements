/* Script functions for plugins (plugin API v2; sdk/twengine_plugin.h). TW 1.9 embeds Lua 4.0.1 (lapi.c
   functions statically linked; addresses and gate bytes in lua_sites.h). The script engine object
   (TheLuaScriptEngine, [0xC0E0D4]) creates its lua_State at +0x18 in 0x60F6DC and registers the game's
   script functions there (lua_pushcclosure + lua_setglobal). Plugins register extra functions with
   script_register; they are added to every new script state right after the game's own registration
   (MinHook on 0x60F6DC, installed only when a plugin registers something) and at once to a state that
   already exists. A name that is already a global is refused, so no game function can be replaced.
   Nothing here runs unless a plugin calls script_register. */
#define TWE_HOST
#include "twe.h"
#include "../sdk/twengine_plugin.h"
#include "lua_sites.h"
#include "MinHook.h"
#include <string.h>

typedef int (__cdecl *ScriptFn)(void *L);
typedef int (__cdecl *GetTop)(void *L);
typedef void (__cdecl *SetTop)(void *L, int idx);
typedef int (__cdecl *TypeFn)(void *L, int idx);
typedef double (__cdecl *ToNumber)(void *L, int idx);
typedef const char *(__cdecl *ToString)(void *L, int idx);
typedef void (__cdecl *PushNil)(void *L);
typedef void (__cdecl *PushNumber)(void *L, double v);
typedef void (__cdecl *PushString)(void *L, const char *s);
typedef void (__cdecl *PushCClosure)(void *L, ScriptFn fn, int n);
typedef void (__cdecl *GetGlobal)(void *L, const char *name);
typedef void (__cdecl *SetGlobal)(void *L, const char *name);
#define LUA(i) ((void *)twe_lua_sites[i].at)

enum { MAXFN = 64 };
static struct { char name[64]; ScriptFn fn; } reg[MAXFN];
static int nreg, sites_checked, sites_ok, hooked;

static int check_sites(void) {
    if (!sites_checked) {
        sites_checked = 1;
        sites_ok = twe_exe_kind == TWE_EXE_GAME && twe_lua_sites_ok();
        if (!sites_ok) twe_log("plugin scripts: Lua code differs from " TWE_GAME_SHORT " (or unknown exe); script functions unavailable");
    }
    return sites_ok;
}
static int valid_name(const char *s) {
    if (!s || !*s || strlen(s) > 63) return 0;
    if (!((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z') || *s == '_')) return 0;
    for (const char *p = s; *p; p++)
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_')) return 0;
    return 1;
}

/* Adds registration i to state L unless the name already exists there. 1 = added. */
static int add_one(void *L, int i) {
    ((GetGlobal)LUA(TWE_LUA_GETGLOBAL))(L, reg[i].name);
    int t = ((TypeFn)LUA(TWE_LUA_TYPE))(L, -1);
    ((SetTop)LUA(TWE_LUA_SETTOP))(L, -2);                          /* pop it */
    if (t != TWE_SCRIPT_NIL) { twe_log("plugin scripts: %s already exists in the game's scripts; not replaced", reg[i].name); return 0; }
    ((PushCClosure)LUA(TWE_LUA_PUSHCCLOSURE))(L, reg[i].fn, 0);
    ((SetGlobal)LUA(TWE_LUA_SETGLOBAL))(L, reg[i].name);
    return 1;
}
/* Adds every registration to L (exposed for tests). Returns how many were added. */
int twe_script_apply(void *L) {
    int k = 0;
    if (L && check_sites()) for (int i = 0; i < nreg; i++) k += add_one(L, i);
    if (nreg) twe_log("plugin scripts: %d of %d function(s) added to a new script state", k, nreg);
    return k;
}

static void *current_state(void) {
    uintptr_t eng = *(volatile uintptr_t *)TWE_LUA_ENGINE_GLOBAL;
    return eng ? *(void *volatile *)(eng + TWE_LUA_STATE_OFFSET) : NULL;
}

typedef void (__fastcall *InitFn)(void *self, void *edx);
static InitFn orig_init;
static void __fastcall init_hook(void *self, void *edx) {
    void *before = *(void **)((uint8_t *)self + TWE_LUA_STATE_OFFSET);
    orig_init(self, edx);
    void *after = *(void **)((uint8_t *)self + TWE_LUA_STATE_OFFSET);
    if (after && after != before) twe_script_apply(after);
}

/* hook_engine = 0 in tests (no game running). */
int twe_script_register_impl(const char *name, ScriptFn fn, int hook_engine) {
    if (!fn || !valid_name(name)) { twe_log("plugin scripts: register refused (invalid name or function)"); return 0; }
    if (!check_sites()) return 0;
    for (int i = 0; i < nreg; i++) if (!strcmp(reg[i].name, name)) { twe_log("plugin scripts: %s registered twice; refused", name); return 0; }
    if (nreg >= MAXFN) { twe_log("plugin scripts: more than %d functions; %s refused", MAXFN, name); return 0; }
    if (hook_engine && !hooked) {
        MH_STATUS s = MH_CreateHook(LUA(TWE_LUA_ENGINE_INIT), (void *)init_hook, (void **)&orig_init);
        if (s == MH_OK) s = MH_EnableHook(LUA(TWE_LUA_ENGINE_INIT));
        if (s != MH_OK) { twe_log("plugin scripts: script-engine hook failed: %s", MH_StatusToString(s)); return 0; }
        hooked = 1;
        twe_log("plugin scripts: script-engine hook installed");
    }
    strcpy(reg[nreg].name, name); reg[nreg].fn = fn; nreg++;
    twe_log("plugin scripts: %s registered", name);
    if (hook_engine) { void *L = current_state(); if (L) add_one(L, nreg - 1); }
    return 1;
}

/* The API functions handed to plugins (valid only with the L a script function received). */
static int __cdecl api_register(const char *name, int (__cdecl *fn)(void *L)) { return twe_script_register_impl(name, fn, 1); }
static int __cdecl api_argc(void *L) { return ((GetTop)LUA(TWE_LUA_GETTOP))(L); }
static int __cdecl api_type(void *L, int idx) { return ((TypeFn)LUA(TWE_LUA_TYPE))(L, idx); }
static double __cdecl api_number(void *L, int idx) { return ((ToNumber)LUA(TWE_LUA_TONUMBER))(L, idx); }
static const char *__cdecl api_string(void *L, int idx) { return ((ToString)LUA(TWE_LUA_TOSTRING))(L, idx); }
static void __cdecl api_push_nil(void *L) { ((PushNil)LUA(TWE_LUA_PUSHNIL))(L); }
static void __cdecl api_push_number(void *L, double v) { ((PushNumber)LUA(TWE_LUA_PUSHNUMBER))(L, v); }
static void __cdecl api_push_string(void *L, const char *s) { ((PushString)LUA(TWE_LUA_PUSHSTRING))(L, s); }

void twe_script_fill_api(TWE_Api *a) {
    a->script_register = api_register; a->script_argc = api_argc; a->script_type = api_type;
    a->script_number = api_number; a->script_string = api_string; a->script_push_nil = api_push_nil;
    a->script_push_number = api_push_number; a->script_push_string = api_push_string;
}

/* Plugin script functions (src/scriptapi.c) on the game's own Lua 4.0.1, in the engine-image host: a real
   script state from the engine's lua_open, plugin functions registered through the API, a chunk compiled
   and run by the engine's lua_dobuffer, results read back through the engine's API. Also: an existing global
   is never replaced, invalid and duplicate names are refused. Skips without the sandbox engine image. */
#include <stdio.h>
#include <string.h>
#define TWE_HOST
#include "engine_image.h"
#include "twe.h"
#include "../sdk/twengine_plugin.h"
#include "lua_sites.h"

void twe_log(const char *fmt, ...) { (void)fmt; }
DWORD twe_main_tid;
int twe_script_register_impl(const char *name, int (__cdecl *fn)(void *L), int hook_engine);
int twe_script_apply(void *L);
void twe_script_fill_api(TWE_Api *a);

static int failures;
#define CHECK(c, ...) do { if (c) printf("PASS "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static TWE_Api api;
static int __cdecl f_add(void *L) {                 /* sum of all numeric arguments */
    double s = 0; int n = api.script_argc(L);
    for (int i = 1; i <= n; i++) s += api.script_number(L, i);
    api.script_push_number(L, s); return 1;
}
static int __cdecl f_cat(void *L) {                 /* concatenation of the string forms */
    char b[256] = ""; int n = api.script_argc(L);
    for (int i = 1; i <= n; i++) { const char *s = api.script_string(L, i); if (s) strncat(b, s, sizeof b - strlen(b) - 1); }
    api.script_push_string(L, b); return 1;
}
static int __cdecl f_types(void *L) {               /* digits of each argument's type, then a nil result */
    char b[64] = ""; int n = api.script_argc(L);
    for (int i = 1; i <= n && i < 60; i++) { int t = api.script_type(L, i); size_t l = strlen(b); b[l] = (char)('0' + t); b[l + 1] = 0; }
    api.script_push_string(L, b); api.script_push_nil(L); return 2;
}
static int __cdecl f_never(void *L) { api.script_push_number(L, -1); return 1; }

typedef void *(__cdecl *OpenFn)(int stack);
typedef int (__cdecl *DoBuf)(void *L, const char *b, size_t n, const char *name);
typedef void (__cdecl *GetGlobal)(void *L, const char *name);
typedef double (__cdecl *ToNumber)(void *L, int idx);
typedef const char *(__cdecl *ToString)(void *L, int idx);
typedef int (__cdecl *TypeFn)(void *L, int idx);
typedef void (__cdecl *SetTop)(void *L, int idx);
static void *Ls;
static int run(const char *code) { return ((DoBuf)twe_lua_sites[TWE_LUA_DOBUFFER].at)(Ls, code, strlen(code), "test"); }
static double gnum(const char *name, int *type) {
    ((GetGlobal)twe_lua_sites[TWE_LUA_GETGLOBAL].at)(Ls, name);
    *type = ((TypeFn)twe_lua_sites[TWE_LUA_TYPE].at)(Ls, -1);
    double v = ((ToNumber)twe_lua_sites[TWE_LUA_TONUMBER].at)(Ls, -1);
    ((SetTop)twe_lua_sites[TWE_LUA_SETTOP].at)(Ls, -2); return v;
}
static void gstr(const char *name, char *out, size_t cap) {
    ((GetGlobal)twe_lua_sites[TWE_LUA_GETGLOBAL].at)(Ls, name);
    const char *s = ((ToString)twe_lua_sites[TWE_LUA_TOSTRING].at)(Ls, -1);
    snprintf(out, cap, "%s", s ? s : "(null)");
    ((SetTop)twe_lua_sites[TWE_LUA_SETTOP].at)(Ls, -2);
}

int main(void) {
    int rc = ei_child(); if (rc >= 0) return rc;
    const char *path = ei_default_path();
    uint8_t *img = ei_load(path);
    if (!img) { FILE *f = fopen(path, "rb"); if (f) { fclose(f); return 1; } return 0; }
    setvbuf(stdout, NULL, _IONBF, 0);
    twe_exe_kind = TWE_EXE_GAME;
    CHECK(twe_lua_sites_ok(), "Lua API and script-engine init bytes match the " TWE_GAME_SHORT " image (%d sites)", (int)TWE_LUA_NSITES);
    twe_script_fill_api(&api);

    Ls = ((OpenFn)twe_lua_sites[TWE_LUA_OPEN].at)(0x100);
    CHECK(Ls != NULL, "engine lua_open created a script state");
    if (!Ls) return 1;
    CHECK(run("Existing = 7\n") == 0, "engine lua_dobuffer ran a chunk");

    CHECK(twe_script_register_impl("TWE_Add", f_add, 0) == 1, "register TWE_Add");
    CHECK(twe_script_register_impl("TWE_Cat", f_cat, 0) == 1, "register TWE_Cat");
    CHECK(twe_script_register_impl("TWE_Types", f_types, 0) == 1, "register TWE_Types");
    CHECK(twe_script_register_impl("Existing", f_never, 0) == 1, "register Existing (accepted now, refused when applied)");
    CHECK(twe_script_register_impl("TWE_Add", f_never, 0) == 0, "duplicate name refused");
    CHECK(twe_script_register_impl("1abc", f_never, 0) == 0 && twe_script_register_impl("a b", f_never, 0) == 0 &&
          twe_script_register_impl("", f_never, 0) == 0 && twe_script_register_impl("TWE_Add", NULL, 0) == 0, "invalid names and null function refused");
    char longname[80]; memset(longname, 'a', 70); longname[70] = 0;
    CHECK(twe_script_register_impl(longname, f_never, 0) == 0, "name longer than 63 characters refused");
    CHECK(twe_script_apply(Ls) == 3, "three functions added; the existing global was not replaced");

    int t;
    CHECK(run("x = TWE_Add(2, 3.5)\n"
              "s = TWE_Cat('ab', 'cd', 12)\n"
              "ty, second = TWE_Types(nil, 1, 'a', {}, TWE_Add)\n"
              "e = Existing\n"
              "n = TWE_Add('4', 1)\n"
              "z = TWE_Add()\n") == 0, "chunk calling the plugin functions ran");
    double x = gnum("x", &t); CHECK(t == TWE_SCRIPT_NUMBER && x == 5.5, "TWE_Add(2, 3.5) = %g", x);
    char s[512]; gstr("s", s, sizeof s); CHECK(!strcmp(s, "abcd12"), "TWE_Cat('ab','cd',12) = '%s'", s);
    gstr("ty", s, sizeof s); CHECK(!strcmp(s, "12345"), "argument types nil, number, string, table, function = '%s'", s);
    gnum("second", &t); CHECK(t == TWE_SCRIPT_NIL, "second result is nil (type %d)", t);
    double e = gnum("e", &t); CHECK(e == 7, "Existing kept its value 7 (%g)", e);
    double n = gnum("n", &t); CHECK(n == 5, "numeric string argument converted: TWE_Add('4', 1) = %g", n);
    double z = gnum("z", &t); CHECK(z == 0 && t == TWE_SCRIPT_NUMBER, "no arguments: TWE_Add() = %g", z);
    CHECK(run("for i = 1, 1000 do q = TWE_Cat(q or '', 'x') end\n") == 0, "1000 calls in a loop ran");
    gstr("q", s, sizeof s); CHECK(strlen(s) == 255, "the loop's string result is capped by the plugin buffer (len %u)", (unsigned)strlen(s));

    printf(failures ? "FAILED (%d)\n" : "ALL PASSED\n", failures);
    return failures != 0;
}

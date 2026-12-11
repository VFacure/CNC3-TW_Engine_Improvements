/* Sample TWEngine plugin: logs a line, counts rendered frames and logic ticks, and writes the counts
   into TWEngine.log every 300 frames. Build (Zig 0.13.0):
     zig cc -target x86-windows-gnu -shared -O2 -I.. sample_plugin.c -o sample_plugin.dll
   Copy the DLL into RetailExe\1.9\TWEnginePlugins and set [Plugins] Enabled=1 in TWEngine.ini.
   It only observes (and adds the script function TWE_SampleSum, which nothing calls unless a script does). */
#include "twengine_plugin.h"

static const TWE_Api *g;
static uint32_t frames, ticks;

static void __cdecl on_frame(void *ctx) {
    (void)ctx;
    if (++frames % 300 == 0) g->log("sample: %u frames, %u logic ticks, logic frame %u", frames, ticks, g->logic_frame());
}
static void __cdecl on_tick(uint32_t f, void *ctx) { (void)f; (void)ctx; ticks++; }

/* A script function (API v2): TWE_SampleSum(a, b, ...) returns the sum of its numeric arguments. It is
   deterministic (same arguments, same result on every machine), as every script function must be. */
static int __cdecl sample_sum(void *L) {
    double s = 0; int n = g->script_argc(L);
    for (int i = 1; i <= n; i++) if (g->script_type(L, i) == TWE_SCRIPT_NUMBER) s += g->script_number(L, i);
    g->script_push_number(L, s);
    return 1;
}

__declspec(dllexport) int __cdecl TWE_PluginInit(const TWE_Api *api) {
    if (api->api_version < 1 || api->size < sizeof(TWE_Api)) return 0;   /* older TWEngine: decline */
    g = api;
    api->log("sample: hello from the sample plugin (TWEngine %s, exe kind %d)", api->engine_version, api->exe_kind);
    api->on_frame(on_frame, 0);
    if (!api->on_logic_tick(on_tick, 0)) api->log("sample: no logic-tick callbacks on this executable");
    if (!api->script_register("TWE_SampleSum", sample_sum)) api->log("sample: no script functions on this executable");
    return 1;
}

/* For the TWEngine test only. */
__declspec(dllexport) uint32_t __cdecl SamplePlugin_Frames(void) { return frames; }
__declspec(dllexport) const TWE_Api *__cdecl SamplePlugin_Api(void) { return g; }

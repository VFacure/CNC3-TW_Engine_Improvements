/* TWEngine: shared declarations. */
#pragma once
#include <windows.h>
#include <stdint.h>
#include "game.h"


extern HMODULE twe_module;          /* this DLL */
extern WCHAR   twe_dir[MAX_PATH];   /* folder of this DLL, with trailing backslash */
extern DWORD   twe_main_tid;        /* thread that loaded the DLL (the engine's main thread) */
extern char    twe_improvements[256];  /* what [Engine] installed, for the log and reports */

void twe_log(const char *fmt, ...);
int  twe_ini_int(const WCHAR *section, const WCHAR *key, int def);
void twe_ini_str(const WCHAR *section, const WCHAR *key, WCHAR *out, DWORD cap);
void twe_init_once(void);           /* first Direct3DCreate9 call; outside the loader lock */

/* Executable identity (identity.c): TWE_EXE_GAME means the build's code layout (every engine address of
   sites_<game>.h holds its bytes), whatever the file's hash. The canonical hash is SHA-256 of the file with the LAA
   bit cleared; it is kept for logs and crash reports. */
extern int  twe_exe_kind;
extern char twe_exe_sha_canon[65];
extern char twe_exe_sha_file[65];
void twe_identify(void);
void twe_sha256(const void *data, size_t n, uint8_t out[32]);
void twe_hex(const uint8_t *in, size_t n, char *out);

/* Per-version engine addresses (zero when the exe is unknown). */
typedef struct {
    uintptr_t the_game_logic;     /* address of the GameLogic* global */
    uint32_t  logic_frame_offset; /* GameLogic frame counter */
} TweAddrs;
extern TweAddrs twe_addr;
int twe_identify_file(const WCHAR *path, char canon[65], char file[65], TweAddrs *addr);
int twe_layout_ok(const uint8_t *img, size_t img_size);   /* img = the image at its preferred base 0x400000 */
int twe_layout_anchors(void);                             /* anchors in the build's table (0: recognition by hash only) */

/* Profiler (profiler.c). */
void prof_start(void);
void prof_present(LONGLONG t_begin, LONGLONG t_end);
void prof_note_device(const char *text);

/* D3D hooks (d3dhooks.c). */
void *d3dhooks_wrap_d3d9(void *d3d9);   /* IDirect3D9* in, same pointer out */

/* D3DThread (d3dthread.c): device hook layer (phase 1: count and forward). */
int d3dthread_attach(void *device);
int d3dthread_census(const char *const **names, const unsigned long long **counts);
/* resource calls: counts[kind * 24 + slot], kind < return value, slot < nslots[kind] */
void d3dthread_stats(unsigned long long *queued, unsigned long long *drains_waited, unsigned long long *renamed);
int d3dthread_res_census(const char *const *const **names, const unsigned **nslots, const unsigned long long **counts);

/* Import-table patch (iat.c): every slot of fn in module m -> repl; first previous value to *orig. */
int twe_patch_iat(HMODULE m, const char *fn, void *repl, void **orig);

/* File-I/O counters (fileio.c; [Profiler] FileIO=1): forwarding import hooks, counts for the report. */
enum { TWE_FIO_NAPI = 7, TWE_FIO_NHIST = 6, TWE_FIO_NCTR = TWE_FIO_NAPI * 2 * 3 + 2 * TWE_FIO_NHIST };
int twe_fileio_install(void);
int twe_fileio_install_for(HMODULE game);
/* c[api*6 + thread*3 + {calls, bytes, qpc ticks}], then c[NAPI*6 + thread*NHIST + bucket]; thread 0 = main.
   Returns the number of APIs (0 when not installed). Read sizes: <=64, <=512, <=4K, <=64K, <=1M, more. */
int twe_fileio_snapshot(unsigned long long c[TWE_FIO_NCTR]);
const char *twe_fileio_name(int api);
int twe_fileio_recent(char *out, int cap);   /* last file names opened, newest last */

/* CrashReport (crashreport.c): report + minidump when the game is already crashing. */
int twe_crash_install(void);
void twe_crash_early(void);         /* from DllMain (loader-lock safe) */
int twe_crash_install_for(HMODULE game, const WCHAR *dir, int dump, int keep);
int twe_oom_install_for(uintptr_t mgr_global, unsigned field, uintptr_t expected);

/* Plugins (plugins.c). */
void twe_plugins_start(void);
void twe_plugins_frame(void);

/* Engine improvements (each switched in TWEngine.ini [Engine]). */
int twe_renderlock_install(void);   /* renderlock.c */
int twe_particlescan_install(void); /* particlescan.c */
void twe_particlescan_stats(unsigned long long *fills, unsigned long long *builds);
int twe_bitsets_install(void);      /* bitsets.c */
int twe_renderskip_install(void);   /* renderskip.c (experimental) */
void twe_renderskip_stats(unsigned long long *once_ticks, unsigned long long *normal_ticks);
int twe_partquery_install(void);    /* partquery.c */
void twe_partquery_stats(unsigned long long *steps, unsigned long long *restarts);
int twe_pairhash_install(void);     /* pairhash.c (Tiberium Wars) */
void twe_pairhash_stats(unsigned long long *tables, unsigned long long *migrated, unsigned long long *fallback);
int twe_partfast_install(void);     /* partfast.c (Tiberium Wars) */
void twe_partfast_stats(unsigned long long *closest_steps, unsigned long long *scan_steps);
int twe_condevents_install(void);  /* condevents.c */
int twe_updprefetch_install(void); /* updprefetch.c */
int twe_aithrottle_install(int factor); /* aithrottle.c (single player only; changes the simulation) */
void twe_ait_stats(unsigned long long *scaled, unsigned long long *passed);
int twe_aibuffshare_install(int frames); /* aibuffshare.c (single player only; changes the simulation) */
void twe_abs_stats(unsigned long long *hit, unsigned long long *miss, unsigned long long *pass);
int twe_issueguard_install(void);  /* issueguard.c (KW only; a crash guard, not a speed-up) */
void twe_issueguard_stats(unsigned long *dead, unsigned long *overrun);
int twe_researchclock_install(void);  /* researchclock.c (KW only; a command-bar reader fix) */
void twe_researchclock_stats(unsigned long *default_hits);
void twe_condevents_stats(unsigned long long *calls, unsigned long long *entries, unsigned long long *fired);

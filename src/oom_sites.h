/* Code sites the out-of-memory report relies on (crashreport.c); also checked against the real engine image
   by tests/test_engine_image.c. Addresses and bytes come from the generated sites_*.h (game.h). */
#pragma once
#include <stdint.h>
#include <string.h>
#include "game.h"

#define TWE_OOM_MGR_GLOBAL TWE_S_OOM_MGR_GLOBAL   /* memory manager object pointer (TW 0xBDAB88, KW 0xBD7708) */
#define TWE_OOM_CB_FIELD   0x4ACu                 /* callback field in that object (+0x4B0: user value); same in TW and KW */
#define TWE_OOM_GAME_CB    TWE_S_OOM_GAME_CB      /* the game's callback: "Out of memory" message, returns false */

/* Registration: mov ecx,[manager]; push ebx; push game_cb; call setter. */
static const uint8_t twe_oom_reg[] = TWE_S_OOM_REG_BYTES;
/* Setter: this+0x4AC = arg1 (this+0x4B0 = arg2). */
static const uint8_t twe_oom_set[] = TWE_S_OOM_SET_BYTES;
/* Allocator: push [m+0x4B0]; push size+64; push size; push m; call [m+0x4AC]; add esp,16. */
static const uint8_t twe_oom_use[] = TWE_S_OOM_USE_BYTES;

static inline int twe_oom_sites_ok(void) {
    return !memcmp((const void *)TWE_S_OOM_REG_AT, twe_oom_reg, sizeof twe_oom_reg) &&
           !memcmp((const void *)TWE_S_OOM_SET_AT, twe_oom_set, sizeof twe_oom_set) &&
           !memcmp((const void *)TWE_S_OOM_USE_AT, twe_oom_use, sizeof twe_oom_use);
}

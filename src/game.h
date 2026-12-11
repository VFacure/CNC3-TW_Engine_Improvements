/* Game profile: the one place where the shared source chooses its game.
   Default: Tiberium Wars 1.9 (TWEngine). Built with -DTWE_GAME_KW: Kane's Wrath 1.2 (KWEngine, the KW
   edition in ..\CNC3-KW_Engine_Improvements). Every engine address lives in the generated sites_*.h. */
#pragma once

/* Product versions (build.ps1 reads them from here). */
#define TWE_TW_VERSION "1.0.2"
#define TWE_KW_VERSION "1.1.1"

#ifdef TWE_GAME_KW
#  include "sites_kw12.h"
#  define TWE_PRODUCT      "KWEngine"
#  define TWE_PRODUCT_W    L"KWEngine"
#  define TWE_GAME_SHORT   "KW 1.2"
#  define TWE_GAME_TITLE   "Kane's Wrath 1.2"
#  define TWE_GAME_NAME    "Kane's Wrath"
#  define TWE_D3D12_PRODUCT "KWD3D12"
#  define TWE_EXE_NAME     "cnc3ep1.dat"
#  define TWE_EXE_NAME_W   L"cnc3ep1.dat"
#  define TWE_EXE_SUBDIR_W L"RetailExe\\1.2"
#  define TWE_EXE_SUBDIR   "RetailExe\\1.2"
#  define TWE_REG_KEY_W    L"Command and Conquer 3 Kanes Wrath"
#  define TWE_EXE_GAME     TWE_EXE_KW12
#  define TWE_VERSION      TWE_KW_VERSION
#else
#  include "sites_tw19.h"
#  define TWE_PRODUCT      "TWEngine"
#  define TWE_PRODUCT_W    L"TWEngine"
#  define TWE_GAME_SHORT   "TW 1.9"
#  define TWE_GAME_TITLE   "Tiberium Wars 1.9"
#  define TWE_GAME_NAME    "Tiberium Wars"
#  define TWE_D3D12_PRODUCT "TWD3D12"
#  define TWE_EXE_NAME     "cnc3game.dat"
#  define TWE_EXE_NAME_W   L"cnc3game.dat"
#  define TWE_EXE_SUBDIR_W L"RetailExe\\1.9"
#  define TWE_EXE_SUBDIR   "RetailExe\\1.9"
#  define TWE_REG_KEY_W    L"Command and Conquer 3"
#  define TWE_EXE_GAME     TWE_EXE_TW19
#  define TWE_VERSION      TWE_TW_VERSION
#endif

/* Executable kinds (identity.c). A build recognises only its own game's executable. */
enum { TWE_EXE_UNKNOWN = 0, TWE_EXE_TW19 = 1, TWE_EXE_KW12 = 2 };

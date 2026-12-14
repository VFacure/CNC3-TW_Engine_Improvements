/* Game profile: the one place where the shared source chooses its game and build.
   Default: Tiberium Wars 1.9 (TWEngine). Built with -DTWE_GAME_KW: Kane's Wrath 1.2 (KWEngine, the KW
   edition in ..\CNC3-KW_Engine_Improvements). With -DTWE_BUILD_2025 (build.ps1 -Build 2025): the same game's
   2025 update, TW 1.10 or KW 1.3, a relink of the same code; one DLL per build, the installer puts each into its
   own RetailExe folder. Every engine address lives in the generated sites_*.h; site names are the same in
   every build, only the values differ. */
#pragma once

/* Product versions (build.ps1 reads them from here). */
#define TWE_TW_VERSION "1.2.0"
#define TWE_KW_VERSION "1.1.1"

#ifdef TWE_GAME_KW
#  define TWE_PRODUCT      "KWEngine"
#  define TWE_PRODUCT_W    L"KWEngine"
#  define TWE_GAME_NAME    "Kane's Wrath"
#  define TWE_D3D12_PRODUCT "KWD3D12"
#  define TWE_EXE_NAME     "cnc3ep1.dat"
#  define TWE_EXE_NAME_W   L"cnc3ep1.dat"
#  define TWE_REG_KEY_W    L"Command and Conquer 3 Kanes Wrath"
#  define TWE_VERSION      TWE_KW_VERSION
/* The classic build (1.2) and the 2025 update (1.3): the installer handles both folders. */
#  define TWE_CLASSIC_SUBDIR_W L"RetailExe\\1.2"
#  define TWE_CLASSIC_TITLE    "Kane's Wrath 1.2"
#  define TWE_U2025_SUBDIR_W   L"RetailExe\\1.3"
#  define TWE_U2025_TITLE      "Kane's Wrath 1.3 (2025 update)"
#  define TWE_SANDBOX_CLASSIC  "exe"
#  define TWE_SANDBOX_2025     "exe13"
#  ifdef TWE_BUILD_2025
#    include "sites_kw13.h"
#    define TWE_GAME_SHORT   "KW 1.3"
#    define TWE_EXE_GAME     TWE_EXE_KW13
#  else
#    include "sites_kw12.h"
#    define TWE_GAME_SHORT   "KW 1.2"
#    define TWE_EXE_GAME     TWE_EXE_KW12
#  endif
#else
#  define TWE_PRODUCT      "TWEngine"
#  define TWE_PRODUCT_W    L"TWEngine"
#  define TWE_GAME_NAME    "Tiberium Wars"
#  define TWE_D3D12_PRODUCT "TWD3D12"
#  define TWE_EXE_NAME     "cnc3game.dat"
#  define TWE_EXE_NAME_W   L"cnc3game.dat"
#  define TWE_REG_KEY_W    L"Command and Conquer 3"
#  define TWE_VERSION      TWE_TW_VERSION
#  define TWE_CLASSIC_SUBDIR_W L"RetailExe\\1.9"
#  define TWE_CLASSIC_TITLE    "Tiberium Wars 1.9"
#  define TWE_U2025_SUBDIR_W   L"RetailExe\\1.10"
#  define TWE_U2025_TITLE      "Tiberium Wars 1.10 (2025 update)"
#  define TWE_SANDBOX_CLASSIC  "exe"
#  define TWE_SANDBOX_2025     "exe110"
#  ifdef TWE_BUILD_2025
#    include "sites_tw110.h"
#    define TWE_GAME_SHORT   "TW 1.10"
#    define TWE_EXE_GAME     TWE_EXE_TW110
#  else
#    include "sites_tw19.h"
#    define TWE_GAME_SHORT   "TW 1.9"
#    define TWE_EXE_GAME     TWE_EXE_TW19
#  endif
#endif
/* This build's own folder, title and test image (sandbox\<dir>\<exe>). */
#ifdef TWE_BUILD_2025
#  define TWE_EXE_SUBDIR_W TWE_U2025_SUBDIR_W
#  define TWE_GAME_TITLE   TWE_U2025_TITLE
#  define TWE_SANDBOX_EXE  TWE_SANDBOX_2025
#else
#  define TWE_EXE_SUBDIR_W TWE_CLASSIC_SUBDIR_W
#  define TWE_GAME_TITLE   TWE_CLASSIC_TITLE
#  define TWE_SANDBOX_EXE  TWE_SANDBOX_CLASSIC
#endif

/* Executable kinds (identity.c). A build recognises only its own game's executable. */
enum { TWE_EXE_UNKNOWN = 0, TWE_EXE_TW19 = 1, TWE_EXE_KW12 = 2, TWE_EXE_TW110 = 3, TWE_EXE_KW13 = 4 };

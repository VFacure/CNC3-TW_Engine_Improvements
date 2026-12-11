# E5 RenderOncePerTick (`src/renderskip.c`, toggle `[Engine] RenderOncePerTick`, EXPERIMENTAL, OFF)

## Mechanism (proven from the code)
- `0x61C965` (per render frame) advances the engine phase counter `GameEngine+0x40` and calls GameEngine slot 37
  `0x62EA46(phase)`; when the counter passes 6 a new tick starts with phase 1. `0x62EA46` runs GameLogic::update for
  phases `phase .. bound-1`, bound from ratio `[0xB89854]/[0xB89850]` = 30/15 = 2: phases 1-3 in one render frame,
  4-6 in the next. Interpolation fraction `GameEngine+0x48` = phase/6.
- With ratio 1 at phase 1 the bound is 7: all six phases run in one render frame, the counter ends at 6, and the
  next render frame starts the next tick. Same phases, same order; one render per tick.
- The 30 constant is also read by ~50 client functions (`0x47FD2C`...), so the constant itself is not changed: only
  the 13-byte ratio computation at `0x62EB2E` is replaced (gated on its exact bytes).

## Policy
Enter after 3 consecutive ticks longer than 110 % of the nominal period; in that mode a tick never starts earlier than
one nominal period after the previous (sleep + spin), because the engine's limiter paces render frames, not ticks;
leave after 3 consecutive ticks with more than 30 % spare.

## Risk (why OFF)
Fewer rendered frames while behind (estimated +15-20 % logic rate in the 8-AI case, fps lower meanwhile);
per-render-frame client work (animation steps, input sampling) runs half as often then; vanilla always renders exactly
two frames per tick, so a client-side read of logic random numbers or similar cannot be excluded: not for online games.
Game-mode gate (0.4.0): acts only when `TheGameLogic+0x11C` is 0 or 2 (campaign, skirmish: inferred from SAGE's enum and paired checks such as 0x583BFA). LAN = 1 and internet = 5 are proven (GameLogic::isInMultiplayerGame `0x456A65` returns mode==1||mode==5; mode 5 gates the FESL/GameSpy disconnect handler `0x68C35E`). Replays (mode not 0/2) are left alone too.

## Test (`tests/test_engine_renderskip.c`)
Gate and patch on the image; the patched site run in place (eax = 2, edx = 0, ecx/ebx/esi/edi kept); decision
sequences (enter, pace, leave, ratio-1 passthrough); real 120 ms ticks: ratio 1 in skirmish, always 2 in modes 1 and 5 and without GameLogic. **Not verified in game.**

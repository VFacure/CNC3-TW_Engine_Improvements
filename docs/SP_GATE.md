# Single-player gate (`src/spgate.c`, `src/spgate.h`)

Some late-game features may change the simulation: their results are not bit-exact with the stock game, so a
multiplayer game would desync and a replay would play back differently. Each such feature calls
`twe_sp_only_active()` and acts only when it returns 1, so it switches itself off in multiplayer and during
replay playback. Bit-exact features don't need the gate.

## The decision
`twe_sp_only_active()` returns 1 only when all of these hold, and 0 otherwise (including when unsure):

| State | Where | On when |
|---|---|---|
| A game exists | `TheGameLogic` (`[0xC0CA7C]`) | not NULL |
| Game mode | `GameLogic+0x11C` | 0 or 2 (skirmish, campaign). 1 (LAN) and 5 (online) are what `GameLogic::isInMultiplayerGame` (`0x456A65`) tests. |
| Recorder mode | `TheRecorder` (`[0xC11180]`) `+0x18` | 0 or 2 (recording, none). Playback start (`0x6363BA`) stores 1, and the phase driver tests it (`0x62EAD8`). |

The gate is checked once: the build's code layout plus the exact bytes of `0x456A65`, `0x6363D2` and `0x62EAD8`.
On any other build, and in Kane's Wrath (no sites), it always answers 0.

Cost: four loads and two compares, callable from any thread at any rate. Each change of the answer is written
to `TWEngine.log` (`spgate: non-exact features ON|OFF (game mode m, recorder mode r)`). The gate is evaluated
once per presented frame, so the log shows the state even when no feature asks.

## Verification
- Headless: `tests/test_engine_spgate.c` covers the decision table, and the gate on the engine image with fake
  GameLogic/Recorder objects (skirmish, campaign, LAN, online, playback, no game; one log line per change).
- In game: see the table below (filled in from `TWEngine.log` of real launches).

| Launch | Game mode | Recorder mode | Gate |
|---|---|---|---|
| (pending) | | | |

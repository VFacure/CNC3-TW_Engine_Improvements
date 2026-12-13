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
The addresses above are Tiberium Wars 1.9's. Kane's Wrath 1.2 has the same code with other addresses: `TheGameLogic`
`[0xC09AF0]`, game mode at `+0x120` (`isInMultiplayerGame` `0x4563E5`), `TheRecorder` `[0xC0D25C]` `+0x18`, playback
store `0x65DE12`, phase-driver test `0x656036`. Every build's values and checked bytes come from its `sites_<game>.h`;
a build without them always answers 0.

Cost: four loads and two compares, callable from any thread at any rate. Each change of the answer, or of the
state it reads, is written to `TWEngine.log` (`spgate: non-exact features ON|OFF (game mode m, recorder mode r)`). The gate is evaluated
once per presented frame, so the log shows the state even when no feature asks.

## Verification
- Headless: `tests/test_engine_spgate.c` covers the decision table, and the gate on the engine image with fake
  GameLogic/Recorder objects (skirmish, campaign, LAN, online, playback, no game; one log line per change).
- In game: see the table below (filled in from `TWEngine.log` of real launches).

| Launch (2026-12-13, TW 1.9) | Game mode | Recorder mode | Gate |
|---|---|---|---|
| Main menu (shell), every launch | 9 | 2 | OFF |
| Replay playback, `-replayGame ab_heavy.CNC3Replay`: menu, then playback starts | 9, then 3 | 2, then 1 | OFF |
| Skirmish, saved game loaded (the 40-minute 8-player battle) | 2 | 2 | ON |
| Back to the menu after that skirmish | 9 | 2 | OFF |
| 4-player free-for-all (me and 3 Brutal AIs, each on its own team, 10000 credits), recorded with the features on, 5 min 16 s of game time | 2 | 0 | ON |
| Playback of that recording (`-replayGame`), features on in the ini | 3 | 1 | OFF |

Not seen live: a LAN or online game. Starting one needs a network session, so here the gate relies on the engine's
own `isInMultiplayerGame` values (1, 5); any value other than 0 and 2 is OFF anyway, which also covers the shell
(9) and replay playback (3). A freshly started skirmish records its replay (recorder mode 0), which counts as ON.

| Launch (2026-12-13, KW 1.2) | Game mode | Recorder mode | Gate |
|---|---|---|---|
| Main menu (shell) | 9 | 2 | OFF |
| Skirmish, Bordertown Beatdown, me and 7 Brutal AIs on one team, started from the menu (recording its replay) | 2 | 0 | ON |
| Back to the menu | 9 | 2 | OFF |
| Playback of that skirmish's replay (Replays > Load): menu, then playback | 9, then 3 | 1 | OFF |

The Kane's Wrath launch used the KWEngine build with these features; in the skirmish `AISpecialPowerThrottle` logged its
first delayed evaluation about a minute in.


**Replays, checked 2026-12-13.** A replay recorded with the features on does not play back: it stopped by itself after 1 min 38 s of game time (logic frame about 1470 of about 4750) and returned to the results screen; the same match recorded with `Enabled=0` played back to its end (5 min 19 s) without a problem. I did not catch the on-screen "Out of Synch" message itself, only the early stop, which is what a desync looked like in earlier tests. One recording each, so treat the 1 min 38 s as an example, not a fixed point: the features change the match from the first AI decisions, and a replay only records my own orders, so a replay made with them on is not playable and the gate cannot make it so.

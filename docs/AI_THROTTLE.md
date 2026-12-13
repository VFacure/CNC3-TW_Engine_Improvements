# AISpecialPowerThrottle (`src/aithrottle.c`, toggle `[Engine] AISpecialPowerThrottle`, default 4, single player only)

## Why
In the 40-minute late-game battle (`profiles/2026-12-12_ab/off_*.txt`, see the late-game section of `BENCHMARKS.md`)
the PartitionManager range query is about half of the main thread. Most of the queries do not come from weapons or
movement: they come from the computer players deciding whether to use their units' special powers.

- `AISpecialPowerUpdate::update` (`0x6B7A4F`) is about 23 % of the main thread, inclusive. Every unit with an
  AI-usable power carries this update module.
- Each run asks the unit's `AISpecialPower*` object whether to use the power now (`0x7CC500`, then the type's
  evaluator). `AISpecialPowerAoEBuff` (`0x7D1AB4`) alone is about 15 %. It walks a list of candidate objects and runs
  one range query around each.
- Callers of the query's iterate entry `0x98A782` (18.7 % inclusive) are all AI special-power evaluators:
  `0x7D1AB4` 14.8 %, `0x7D1E1D` 3.4 % and three small ones. The box/filter entry `0x98A904` (4.9 %) is mostly the
  same family (`0x7D1E1D` 3.3 %). The weapon, movement and other AI callers are below 0.5 % each in this battle.
- After an evaluation the module goes to sleep for the power's own scan interval: vtable slot 4 of the power object,
  which converts seconds from its data to logic frames.

## What it does
It patches the evaluation path's tail at `0x6B7B73` (`mov ecx,[esi+18h]; mov eax,[ecx]; call [eax+10h]; jmp 0x6B7BA9`,
10 bytes) with a jump to a stub. The stub makes the same call and passes the returned sleep through `twe_ait_sleep()`.
In a single-player game that function multiplies the sleep by the ini value (default 4, accepted range 1 to 16), so
each unit evaluates its powers a quarter as often. The other return paths stay as they were: power not ready,
module disabled, and "sleep forever". A sleep of 0, a negative sleep, or one that would overflow passes through
unchanged.

## It changes the simulation, and only in single player
The AI uses its powers later: up to three scan intervals later with factor 4. That makes it a little slower to react,
and the game's results differ from a game without the switch. The owner allowed this for the late-game work on
condition that the change never applies online or in replays. Every call therefore asks the single-player gate
(`twe_sp_only_active()`, `src/spgate.c`). It applies only while a single-player skirmish or campaign is being
played. In a multiplayer game, during replay playback, before a game exists, and whenever the gate is unsure, the
sleep is returned unchanged and the game runs exactly as without the DLL. A replay recorded with the switch on does
not play back identically, because playback runs the original timing. That is the price of this switch.

The patch is gated on the code it changes: the SHA-256 of the whole update function (`0x6B7A4F` to `0x6B7BAE`), plus
the layout anchors. It exists only for Tiberium Wars 1.9.

## Test (`tests/test_engine_aithrottle.c`, engine-image host)
The test runs the engine's own tail and epilogue in a harness frame with a fake power object. It covers 15 sleep
values (ordinary values, 0, negative, forever, overflow). On the original bytes, the power object reaches its slot 4
in `ecx`, and the callee-saved registers and the stack come back intact. With the patch and the gate off, every
result is identical to the original. With the gate on, ordinary sleeps are multiplied by 4 and the special values
pass through. The install is refused on an unknown exe and on already-patched code.

## Measured in the game
I ran one run on 2026-12-13 on the late-game save, the same one as in `BENCHMARKS.md` (D3D12 off, engine on, factor
4), with `tools/bench/run_load.ps1`. The report is `profiles/2026-12-13_aithrottle/aithrottle_1.txt`. The log showed
the gate switch on when the loaded skirmish started (`game mode 2`) and the throttle delaying evaluations from then on.

| Setup | fps | frame ms p50 | work ms/frame | logic tick ms | logic fps |
|---|---|---|---|---|---|
| off (mean of 3, 2026-12-12) | 10.8 | 83.3 | 92.4 | 146.7 (144.4-148.4) | 5.41 |
| engine (mean of 3, 2026-12-12) | 10.9 | 83.8 | 91.5 | 144.8 (143.4-147.4) | 5.46 |
| engine + AISpecialPowerThrottle=4 (1 run) | 12.0 | 76.4 | 83.1 | 125.3 | 6.00 |

One logic tick took 14.6 % less time than with everything off, and 13.5 % less than with the engine on. That
difference is several times the spread between runs of one setup (about 3 %). Time per tick, from the profile's
inclusive shares times the tick time:

| | engine (mean of 3) | with the throttle | change |
|---|---|---|---|
| `AISpecialPowerUpdate` evaluation (`0x7CC500`) | 33.3 ms | 8.9 ms | -73 % |
| range query, iterate entry (`0x98A782` -> `0x98ED1F`) | 26.5 ms | 7.3 ms | -72 % |
| range query, box/filter entry (`0x98A857` -> `0x98F3C2`) | 7.1 ms | 2.7 ms | -62 % |
| partition upkeep (`0x9907EA` -> `0x98FAF8`), not touched | 20.2 ms | 21.3 ms | same |

The AI's searches fell by about three quarters, as intended. The rest of the tick did not shrink, so the whole
tick lost about 15 %. This is one run on one machine and one battle. Whether the AI plays noticeably worse was
not measured: it uses each power up to a few seconds later.

## Rollback
Set `AISpecialPowerThrottle=0` (or `1`) in `TWEngine.ini`, or `Enabled=0`, or uninstall.

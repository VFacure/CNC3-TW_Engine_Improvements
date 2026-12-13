# Fewer AI map searches: AISpecialPowerThrottle and AIBuffScanShare (single player only)

Two switches, both in `[Engine]`, both on by default and active only in single-player games:
`AISpecialPowerThrottle` (`src/aithrottle.c`, default 4) and `AIBuffScanShare` (`src/aibuffshare.c`, default 15 frames).
The second is described after the first.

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

## AIBuffScanShare (`src/aibuffshare.c`, toggle `[Engine] AIBuffScanShare`, default 15 frames)

### Why
With the throttle on, the AoE-buff evaluator (`AISpecialPowerAoEBuff`, vtable slot 11, `0x7D1AB4`) was still the
largest search caller among the AI's own routines (5.5 ms per tick). It walks the AI player's list of candidate
objects and runs a range query around each, looking for a place worth buffing. Its answer depends only on the
evaluating unit's controlling player (it uses the unit for nothing else), the power's template data and the game
state. Nearly every evaluation answers "nowhere", and every unit of that player with the same power repeats the same
scan.

### What it does
The class's vtable slot is pointed at a wrapper. No engine code bytes change. In a single-player game a "nowhere"
answer is remembered per (player, template) for 15 logic frames (one second at normal speed). During that time the
same player's other units with that power get "nowhere" without scanning. A positive answer (the unit is about to
cast) is never shared, and it clears the remembered answer. The cache is per GameLogic and frame, so a new game
starts empty. On other threads, in multiplayer and in replay playback, the wrapper calls the evaluator unchanged.
Gated on the slot holding `0x7D1AB4` and on the SHA-256 of the evaluator (`0x7D1AB4` to `0x7D1C1E`).

Effect on the game: a computer player can see a new buff opportunity up to a second later than without the switch.

### Test (`tests/test_engine_aibuffshare.c`, engine-image host)
The evaluator needs a running game, so the test swaps it for a counting fake. Everything else is the engine's: the
install check on its vtable slot and bytes, the call through the patched slot with its thiscall convention (the stack
argument popped by the callee), and the engine's own Object -> controlling-player getter (`0x6A00A6` -> `0x56A305`)
on fake objects. With the gate off and on other threads every call runs the evaluator. With the gate on a "nowhere"
answer is shared for exactly 15 frames, never across players, templates or a new game. A positive answer is never
shared.

### Measured in the game
One run on the same save, D3D12 off, engine on with both switches (RelationCache, which is on by default in this
build, was switched off so that only my two switches differ from the earlier runs). Report:
`profiles/2026-12-13_aithrottle/buffshare_1.txt`. The log showed 1024 scans shared for 126 run, so about 89 % of the
evaluations were skipped.

| Setup | fps | frame ms p50 | work ms/frame | logic tick ms | logic fps |
|---|---|---|---|---|---|
| off (mean of 3) | 10.8 | 83.3 | 92.4 | 146.7 | 5.41 |
| engine + AISpecialPowerThrottle=4 (1 run) | 12.0 | 76.4 | 83.1 | 125.3 | 6.00 |
| engine + both switches (1 run) | 14.1 | 67.1 | 70.9 | 103.5 | 7.02 |

The direct saving is proven: the AoE-buff evaluator's searches went from 5.5 to 0.3 ms per tick, and the
special-power evaluation as a whole from 8.9 to 3.2 ms. The rest of the 21.8 ms drop is spread thinly over the
whole simulation: partition upkeep -4.0 ms, unit AI updates -3.2 ms, audio events -2.5 ms and many smaller items.
Once the AI casts fewer buffs, the battle takes a different course from the same save, so a single run cannot say
how much of that is the switch and how much is this particular course of the battle. Count on about 5 ms (4 %) per
tick from this switch. The 103.5 ms is what this run measured, not a promise.

## What else I looked at
- `0x5C026A` is not an AI routine: it is the return address of the logic tick's update-module scheduler
  (`GameLogic::update`), so its 38 % is every update module of every object, including the special-power update
  above.
- `HordeAIUpdate`/`AIUpdateInterface` (11-13 % inclusive) are the units' order and state machines (`0x6E7611` builds
  an AI command and dispatches it). They issue almost no range queries in this battle: each of their call sites into
  the query is below 0.5 % of the main thread. Throttling them would delay unit orders, not searches, so I left them
  alone.
- The largest remaining search cost is the partition's own upkeep (`0x9907EA` -> `0x98FAF8`, about 17 % of the main
  thread). That is the query structure itself, not one of its callers.

## Kane's Wrath 1.2
Both switches work the same way in Kane's Wrath 1.2. `AISpecialPowerUpdate::update` is `0x6E0700` there: 0x17A bytes
instead of 0x15F, because KW adds one check on its not-ready path, but the evaluation path's sleep tail (`0x6E0836`,
returning through `0x6E0875`) is the same ten bytes. The AoE-buff evaluator is `0x7FC780`, slot 11 of the vtable at
`0xAA67B0`, the same 0x16A bytes apart from addresses; the Object -> player getter reads the team at `+0x348` instead of
`+0x33C`. Both tests run on both engine images and pass on both, and in a KW skirmish the throttle logged its first
delayed evaluation about a minute in (single-player gate ON).

## Rollback
Set `AISpecialPowerThrottle=0` (or `1`) and/or `AIBuffScanShare=0` in `TWEngine.ini`, or `Enabled=0`, or uninstall.

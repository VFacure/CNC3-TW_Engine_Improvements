# E6 FastConditionEvents (`src/condevents.c`, toggle `[Engine] FastConditionEvents`, ON from 0.5.0)

## Why
8-AI captures: the hottest flag-set function `0x5DF9E1` (match21) is reached almost only from `0x60E5E3`
(3.39 % + 1.07 % inclusive at its two call sites). That function belongs to TheLuaScriptEngine (`0xC0E0D4`):
whenever an object's condition set changes (`0x6AC6CB`, call at `0x6AD167`), it walks every registered
model-condition event (vector of 0xB0-byte entries at `this+0x13C..0x140`; required flags at `+8`, forbidden at
`+0x5C`, 21 dwords each) and fires the Lua handler `0x60676A` for each entry that matches the new set and did not
match the old one (`object+0x290`). Events are registered at run time by `0x6041C4` (push_back after a duplicate
check), so the table can grow while a scan runs.

## What it does
A 5-byte jmp at `0x60E5E3` to a thunk (saves xmm0-7, converts __thiscall to cdecl) and a C loop with both tests
inlined as SSE2 integer code.

## Why it is behaviour-neutral
- Same visiting order; begin pointer read once, end pointer re-read before every entry (as the original).
- Both tests read the entry and the mask at the same point of the loop as the original (a handler may change
  the object's old set or later entries) and compute the same boolean: `(F & M) == 0 && (R & ~M) == 0`.
- Firing entries get the same calls with the same arguments: `0x4B7616` (parameter constructor), `0x60676A(entry,
  object, &params)` on the same `this`, `0x4B764F` (destructor). Only the stack address of the parameter buffer
  differs. No x87 instruction in the compiled code (checked in the `-S` output); integer SSE2 does not touch MXCSR.
- eax/ecx/edx/flags are dead after the only call site (`0x6AD16F` reloads eax). Gated on the canonical exe hash
  and the SHA-256 of the whole function (0x61 bytes, `04db34a5…`); no branch targets its first 5 bytes.
- Rejected alternative: an index of entries by flag bit would skip most entries but needs proof that no code
  edits an entry's masks in place (entries are reachable through `0x5C8FAA` by key from 9 call sites); not proven.

## Test (`tests/test_engine_condevents.c`, engine-image host)
The engine's own `0x60E5E3` runs with its three callees redirected to recorders; 3000 scenarios (0-400 entries,
sparse/dense masks; handlers that flip bits in the old set, edit later entries, append entries, cut the table
short, write elsewhere): call sequence, `this`, entry, object, parameter contents and final memory identical with
the replacement (19 805 fires). ebx/esi/edi/ebp and xmm0-7 preserved.
Warm cache, 300 entries, ns per entry: original 21.1, original with FastBitFlags 5.9, replacement 3.6.

## Expected in game
The scan was about 4.5 % of the main thread before FastBitFlags; FastBitFlags already removes most of it (0.4.0),
this removes about 40 % of what is left: roughly **0.5 % of the main thread**. Small; shipped because it is exact.
Unmeasured in game.

## Rollback
`FastConditionEvents=0`, or uninstall.

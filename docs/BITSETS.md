# E4 FastBitFlags (`src/bitsets.c`, toggle `[Engine] FastBitFlags`, ON from 0.3.0)

## Why
8-AI captures: about 6 % of the main thread (exclusive) is in six tiny flag-set functions (672-bit sets of 21
dwords, and a 160-bit variant). The hottest, `0x5DF9E1` "matches(required at T+8, forbidden at T+0x5C)", is called
twice per entry by the condition-table scan `0x60E5E3` (entries of 0xB0 bytes) and copies the mask to the stack with
`rep movsd` and compares with `repe cmpsd` (microcoded). Hot samples sit right after those two instructions.

| VA | function | share (124213) |
|---|---|---|
| 0x5DF9E1 | match21(T, M) | 2.75 % |
| 0x5452EA | any21(A, B): A & B != 0 | 1.20 % |
| 0x4B079F | nonzero21(A) | 0.70 % |
| 0x4B07B3 | and21(A, B): A &= B | 0.52 % |
| 0x5DFA28 | match5(T, M) | 0.40 % |
| 0x4B0776 | contains21(A, B): B subset of A | 0.25 % |

## What it does
A 5-byte jmp at each function entry to a hand-written SSE2 routine (no compiler-chosen registers).

## Why it is behaviour-neutral
- Pure integer functions of their inputs; the replacement returns the **full** eax the original leaves (the
  originals leave pointer-difference bits in eax's upper 24 bits on some paths; replicated), and writes the same
  bytes (and21; partially overlapping operands keep the original's sequential dword order).
- Every register except eax and flags is preserved (the originals clobber ecx and edx too), including the XMM
  registers used (saved and restored), so even whole-program-optimised callers cannot observe a difference.
  Integer SSE2 does not touch MXCSR or the x87 state.
- Gated per site on the SHA-256 of the whole original function; no external branch targets the patched 5 bytes
  (checked over the whole .text).

## Test (`tests/test_engine_bitsets.c`, engine-image host)
Each original runs in place, then each replacement on the same inputs (random sparse/dense masks, every single-bit
position, identical and overlapping operands at every byte distance up to 90): full eax and the whole 512-byte
operand buffer identical in 28 425 cases; register sentinels (ebx, esi, edi, ebp, ecx, edx, xmm0-2) intact.
Timing (warm cache, table of 200 entries x 2 masks): 7.1 -> 4.3 ns per call.

## Rollback
`FastBitFlags=0`, or uninstall.

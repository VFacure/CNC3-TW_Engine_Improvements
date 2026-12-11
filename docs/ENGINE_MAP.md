# Engine map: TW 1.9 (canonical SHA-256 fb0cb9bb…c21958, LAA bit cleared)

Proven = read from the code; inferred = strong evidence but not executed.

| Address | What | Status |
|---|---|---|
| 0x437A62 | `LoadLibraryA("D3D9.DLL")`, result in 0xBE1EBC; `GetProcAddress("Direct3DCreate9")` → 0xBE1FC0 | proven |
| 0x54AA82 | Process setup: priority ABOVE_NORMAL unless HIGH/REALTIME; affinity = CPU 0 only if exactly 2 logical CPUs (restored at 0x54AC68) | proven |
| 0x639242 | Subsystem creation: GameLogic created via factory vtable +0x64 and stored by 0x624B59 into 0xC0CA7C (`TheGameLogic`) | proven |
| 0xC0CA7C | `TheGameLogic` (GameLogic*) | proven |
| GameLogic +0x38 | Logic frame counter (580 reads; incremented once per tick at 0x5BFDFC; reset at 0x5B8FBC) | inferred (strong) |
| 0x5BFD87 | GameLogic vtable slot 13: the logic update/tick (takes one argument; increments the frame counter) | inferred (strong) |
| 0xA55E4C | GameLogic primary vtable (17 slots); W3DGameLogic at 0xA34DBC | proven (RTTI) |
| 0x84ACBF / 0x84BBC3 | `System::ThreadClass` priority setter / ideal-processor setter | proven |
| 0xB89854 / 0xB89850 | 30 and 15: render frames and logic frames per second (ratio 2) | proven (data); role inferred |
| 0x62EA46 | Per-render-frame logic step: calls GameLogic::update (vtable +0x34) in phases; a logic tick is split into 6 phases spread over the render frames (30/15 = 2 render frames per tick) | inferred |
| 0x61C965 | Per-render-frame driver: advances phase counter GameEngine+0x40 (1..6), calls GameEngine slot 37 (+0x94) = 0x62EA46(phase); new tick when the counter passes 6; interpolation fraction +0x48 = phase/6 | proven |
| 0x62EB2E | In 0x62EA46: ratio = [0xB89854]/[0xB89850]; runs phases phase..bound-1 (ratio 2: 1-3 then 4-6) | proven |
| GameLogic +0x11C | Game mode; setter 0x58EA81. 1 = LAN, 5 = internet (isInMultiplayerGame 0x456A65; FESL handler 0x68C35E gated on 5); 0/2 = campaign/skirmish | 1/5 proven, 0/2 inferred |
| 0x987F55 | SetFPMode: `_fpreset`, then `_controlfp(PC_24, round nearest)`; called from GameLogic::update (0x5BFF4F) every tick | proven (executed in the engine-image test) |
| 0xC0E0E8 etc. | 72 subsystem globals named from their registrations (`tools/subsystems.py`, `build/subsystems.json`): TheScriptEngine 0xC0E0E8, TheAI 0xC17188, TheSkirmishAIManager 0xC17304, TheGameClient 0xC09108, TheAudio 0xC128FC, … | proven |

## Structure (what it means for optimisation)
- Logic (15 Hz) and rendering (30 fps cap) run on **one thread**, interleaved: the logic work of a tick is cut into phases executed inside render frames. When a frame takes too long, both render fps and game speed fall. Decoupling them is not a safe change; speedups must come from doing the per-frame work faster.
- Floating point: about 37k x87 and 42k SSE instructions (`tools/fp_census.py`). The engine re-sets x87 precision/rounding every tick (SetFPMode), so the simulation does not depend on what Direct3D leaves in the control word. Any hook running on the main thread must preserve x87 control word and MXCSR.

Tools: `tools/xref.py` (import/call/string xrefs, disassembly), `tools/rtti.py` (class → vtables), `tools/field_usage.py` (field offsets read through a global).

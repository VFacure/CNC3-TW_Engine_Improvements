# E8 D3DThread (design; not built yet): a command-stream thread for Direct3D 9

Status 2026-11-13: phase 1 built and tested (`src/d3dthread.c`, `src/d3dthread_gen.h` from `tools/gen_d3d9_hooks.py`, `tests/test_d3dthread.c`); phases 2-4 to do. Toggle `[Engine] D3DThread`, OFF by default until the owner has played it.

## Why (8-AI capture 124213, main thread)
Direct3D runtime and below run on the game's main thread: system `d3d9.dll` 2.95 %, `win32u` 3.83 % (of which
GetMessageA 0.92 % and SetCursor 0.34 % are not Direct3D), D3D12Core/d3d9on12/amdxc 0.7 %, the TWEngine proxy 0.4 %.
Movable to a worker: about 6 %; net gain after queueing cost about 5 % of the main thread (more in render-heavy
scenes). Rendering only. It stacks with RenderOncePerTick.

## Simulation safety (proven facts)
- Device flags are `HWVP | PUREDEVICE` (0x50): no `MULTITHREADED`, no `FPU_PRESERVE`.
- Direct3D sets the x87 control word only in CreateDevice and Reset (0x007F); per-frame calls leave it alone
  (`..\CNC3-TW_D3D12\docs\D3D9ON12.md`, tested for native D3D9 and D3D9On12). The game itself sets 0x007F + MXCSR
  default every logic phase (SetFPMode `0x987F55`, called at `0x5BFF4F`).
- Therefore: **CreateDevice, Reset and device destruction stay on the main thread** (queue drained first), so the
  main thread's FP state sequence is unchanged; every other call may run on the worker. The worker sets its own
  control word to 0x007F (rendering-side math matches what it was).
- Nothing the game reads back from Direct3D feeds the simulation (no Get*State on a pure device; readbacks are
  screenshots/UI). So the simulation is unaffected by construction; the risk is rendering correctness only.

## Architecture
- TWEngine already wraps `IDirect3D9` (`src/d3dhooks.c`). With D3DThread on, `CreateDevice` returns a wrapper
  `IDirect3DDevice9` (all 119 methods) and every resource it creates is wrapped too (VB, IB, Texture, CubeTexture,
  VolumeTexture, Surface, Volume, VertexDeclaration, Vertex/PixelShader, Query, StateBlock, SwapChain), so that
  every call that touches the real device goes through one ordered queue.
- One worker thread owns the real device after creation. A single-producer ring buffer of commands (opcode + args
  copied by value: constants, rects, viewports, transforms). The engine's own D3D mutex (FastRenderLock) already
  serialises its other D3D-calling thread, so commands are produced in a total order.
- Method classes:
  1. Fire-and-forget: Set* (states, textures, streams, indices, shaders, constants, transforms, viewport, scissor,
     render targets), Draw*, Clear, BeginScene/EndScene, Present (bounded: at most 2 frames in flight),
     StretchRect/ColorFill/UpdateSurface/UpdateTexture, Begin/End on queries, Release of resources (deferred).
  2. Synchronous (drain the queue, then call on the calling thread or on the worker and wait): Create*, Get*
     (render target, back buffer, depth surface, swap chain, display mode, caps, raster status), TestCooperativeLevel,
     GetRenderTargetData, GetFrontBufferData, GetData on queries, ValidateDevice, Reset, EvictManagedResources,
     GetAvailableTextureMem, state blocks (rare).
  3. Resource locks: dynamic VB/IB `Lock(DISCARD)` -> fresh staging memory, `Unlock` queues "lock real buffer
     DISCARD, copy, unlock"; `NOOVERWRITE` -> staging for the range, queued copy with NOOVERWRITE; anything else
     (managed textures, readbacks, READONLY) -> drain, then lock the real resource directly. Staging memory comes
     from a per-frame ring recycled after the frame's Present has executed.
- `D3DXCreateEffect*`, `D3DXCreateTexture*` and the effect framework call the wrapper's methods through its vtable,
  so they need no special handling; effect parameter setting turns into queued Set*ShaderConstant commands.

## Decision (2026-11-13): vtable hooks, not wrapper objects
Wrapper objects need pointer identity maps and mirrored reference counts for every resource, including ones the
runtime creates itself (back buffers, surface levels), and every interface argument must be unwrapped. Instead:
- The device keeps its real identity. TWEngine replaces the device object's vtable pointer with a private copy
  whose slots point to hooks (instance-level; nothing in d3d9.dll is patched for the device).
- Resource classes share vtables inside the runtime; their slots that reach device state (Lock/Unlock, LockRect,
  LockBox, GetSurfaceLevel/GetCubeMapSurface/GetVolumeLevel, GenerateMipSubLevels, AddDirtyRect/Box, PreLoad,
  SetPriority, GetDC/ReleaseDC, AddRef/Release, GetData/Issue on queries, Apply/Capture on state blocks, Present
  on swap chains) are redirected in those shared vtables (VirtualProtect + slot write, original pointers kept).
- Rule that keeps the total order without proofs per method: **every hooked call that is not fire-and-forget
  first drains the queue (waits until the worker is idle) and then runs the original on the calling thread.** So
  the only overlap is the worker executing queued device calls while the main thread does non-Direct3D work.
- Calls made from inside the runtime (nested calls through the vtable while an original is executing on either
  thread) pass straight through: a thread-local "inside original" flag and the worker's own thread id.
- Phase 3 then removes the most frequent drains (dynamic VB/IB DISCARD/NOOVERWRITE locks) by renaming.

## Test plan (headless, both renderers: native D3D9 and D3D9On12)
1. Render a fixed scene (dynamic VB with DISCARD/NOOVERWRITE, textures, shaders, constants, several render targets)
   directly and through the wrapper; read back with GetRenderTargetData: identical pixels.
2. Every method of the wrapper forwarded at least once (a table-driven test).
3. x87 control word and MXCSR of the calling thread unchanged by every wrapper call except CreateDevice/Reset,
   which must leave exactly what the real ones leave.
4. Lost device / Reset path, Release ordering, two producer threads under the engine mutex.
5. Timing: main-thread cost per draw call, direct vs queued.

## Phases
1. Hook layer (device vtable copy + resource vtable slots) that only counts calls and forwards synchronously (no thread): proves the hooks are complete
   and gives a call census (TWEngine works with D3DThread=1 exactly as without).
2. Queue + worker for fire-and-forget calls; drain on every other call.
3. Lock renaming for dynamic VB/IB.
4. Measurements; then ship OFF in the next TWEngine version with the risk written down.

## Phase 1 results (2026-11-13)
- The runtime's device vtable has **175 slots** (119 public, 15 IDirect3DDevice9Ex, 41 private virtual functions the
  runtime calls on itself). A 119-slot copy crashes inside Clear/BeginScene; the copy now takes every consecutive
  slot pointing into the runtime's code and redirects only the 119 public ones.
- `tests/test_d3dthread.c` (native D3D9, TW's flags 0x50): pixels identical to a direct device, x87 control word
  identical after every step, census exact; the same on **D3D9On12** (child process, 9On12 device first, as in the game with TWD3D12; also 175 slots). Not tested in game.
- The profiler report lists `[d3d_calls] method count per_frame` when `[Engine] D3DThread=1`.

## Phase 2 plan (concrete)
- **2a Resource hook layer.** The generator also emits typed stubs for every method of IDirect3DSurface9, Volume,
  Texture, CubeTexture, VolumeTexture, VertexBuffer9, IndexBuffer9, VertexDeclaration9, Vertex/PixelShader9,
  Query9, StateBlock9, SwapChain9 (mingw d3d9.h lists inherited methods in each interface block). Classes share
  vtables in the runtime and one interface can have several classes (pools/usages), so originals are kept per
  vtable: `vt -> orig[]` (small array, linear lookup). Vtables are learned lazily: every hook whose out-parameter is
  an interface (Create*, Get*, GetSurfaceLevel, GetCubeMapSurface, GetVolumeLevel, GetContainer, GetBackBuffer,
  GetSwapChain, EndStateBlock, CreateStateBlock, CreateQuery...) registers the vtable of the returned object and
  patches its public slots (VirtualProtect, write, restore). Each resource stub: drain, then call the original on
  the calling thread with the thread-local `inside` counter raised (nested runtime calls through any hooked vtable
  pass straight through while `inside` > 0 or on the worker). Census of resource calls in the report.
- **2b Queue + worker.** One worker thread (CW 0x007F, MXCSR 0x1F80). Ring buffer, producers under a spinlock (the
  engine's loader thread also calls Direct3D). Fire-and-forget set: SetRenderState, SetSamplerState,
  SetTextureStageState, SetTexture, SetStreamSource, SetStreamSourceFreq, SetIndices, SetVertexDeclaration, SetFVF,
  SetVertex/PixelShader, Set*ShaderConstantF/I/B (copy count*16 / *16 / *4 bytes), SetTransform (64 bytes),
  SetViewport, SetScissorRect, SetMaterial, SetLight, LightEnable, SetClipPlane, SetRenderTarget,
  SetDepthStencilSurface, BeginScene, EndScene, Clear (copy rects), DrawPrimitive, DrawIndexedPrimitive; they return
  D3D_OK at once. Present: queued, at most one frame in flight; returns the previous Present's real result (device
  loss surfaces one frame later; TestCooperativeLevel is synchronous). Everything else: drain, then direct.
  Worker wake-up without a syscall per call (event only when the worker announced it sleeps).
- **2c** Dynamic VB/IB DISCARD/NOOVERWRITE lock renaming (staging ring recycled per executed Present).

## Phase 2a results (2026-11-13)
Resource vtables are learned lazily and their public slots redirected (161 typed stubs over 13 interfaces); the
census counts only top-level calls (the runtime calls its own objects through the same vtables: D3D9On12 locks an
internal vertex buffer during DrawPrimitiveUP, and GetRenderTargetData calls Surface::GetDesc). Native and 9On12 use
the same front-end classes (same vtable addresses). Test: pixels, control word, device and resource census exact.

## Phase 2b results (2026-11-13)
Worker thread + 8 MB command ring; 31 device methods queued (state, constants, transforms, viewport/scissor,
material/light, clip planes, render targets, Begin/EndScene, Clear, DrawPrimitive, DrawIndexedPrimitive); every
other device or resource call drains the ring first and runs on the calling thread. Present is still synchronous.
Test (`tests/test_d3dthread.c`, native and 9On12): a scene plus 120 000 order-dependent draws with per-draw state,
scissor rects and rect clears (several trips around the ring): **pixels identical** to the direct device, x87 control
word identical, census exact. Main-thread submission time of the stress loop: native **71.6 -> 9.4 ms**, D3D9On12
**167 -> 8.4 ms** (the work moves to the worker; wall time per frame then depends on overlap with the game's own
work until Present). Not tested in game. Remaining before shipping: 2c (dynamic VB/IB lock renaming: the game locks
dynamic buffers often, and each lock drains now), a census from the real game, frames-in-flight for Present.

## Phase 2c results (2026-11-13)
Lock(DISCARD/NOOVERWRITE) on dynamic VB/IB returns 64-byte-aligned staging memory with the runtime's alignment
modulo 64 (checked); Unlock queues lock-copy-unlock for the worker. Test: 20 000 lock/write/unlock/draw cycles
(NOOVERWRITE appends, DISCARD restarts) on top of the 120 000-draw stress: **pixels identical** on native and 9On12.
Main-thread time of the dynamic loop: native 12.6 -> 7.6 ms, D3D9On12 21.0 -> 7.0 ms.

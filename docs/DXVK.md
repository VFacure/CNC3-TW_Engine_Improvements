# DXVK (Direct3D 9 over Vulkan) as an optional render path

Status: **candidate, unmeasured in game.** Chained through TWEngine with `[D3D9] Chain=dxvk_d3d9.dll`.

## Why
TW is single-threaded: simulation and D3D9 calls share the main thread. AMD's D3D9 driver has high CPU cost per call; DXVK records commands on the calling thread but submits them on its own worker thread, so part of the render cost can move off the main thread. The gain is real only if the profile shows a large share in the driver/d3d9 modules (live test #1 steps 2-4 versus step 8).

## Compatibility with the owner's RX 580 (AMD proprietary Vulkan driver 2.0.279), tested headlessly on this machine 2026-11-13
| DXVK | Result |
|---|---|
| 3.1.1 | refuses the GPU (`VK_KHR_load_store_op_none` missing) and **throws, terminating the process** |
| 2.7.1 | refuses the GPU (`VK_KHR_maintenance5` missing), same termination |
| 2.6.2 | **works**: device created, frames presented, profiler test passes through the chain |

So only DXVK ≤ 2.6.2 may be offered for this hardware class. An installer option must check Vulkan support before enabling it, because an unsupported DXVK kills the game at start-up.

## Determinism
Rendering only; the simulation does not read GPU results. The engine re-sets the x87 control word every logic tick (SetFPMode, 0x987F55), so DXVK's FPU handling cannot leak into the simulation.

## Licence
zlib-style (DXVK `LICENSE`, shipped as `DXVK-LICENSE.txt` beside the DLL). Redistribution is allowed with the notice. Binary fetched from the official GitHub release v2.6.2; `x32/d3d9.dll` SHA-256 `00bc142e98ddad1e334a4d88fa630038e092b0758b3d79e295172b181a4c772d`. Kept in the gitignored sandbox, never committed.

## Open
- In-game effect on fps and frame pacing (live test #1 step 8).
- Visual parity (minimap rotation composite, shadows, water, UI), memory use under the 4 GB LAA limit, alt-tab.

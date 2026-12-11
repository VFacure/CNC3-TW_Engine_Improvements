# Phase 0 recon (2026-11-13, read-only)

## Installations
| Game | Folder | Engine image |
|---|---|---|
| TW 1.9 (Steam) | `<Steam library>\steamapps\common\Command and Conquer 3 Tiberium Wars` | `RetailExe\1.9\cnc3game.dat` |
| KW 1.2 (Steam) | `<Steam library>\steamapps\common\Command and Conquer 3 - Kane's Wrath` | `RetailExe\1.2\cnc3ep1.dat` |

## TW engine images (SHA-256)
| File | Size | SHA-256 | What it is |
|---|---|---|---|
| `cnc3game.dat` (installed) | 8,356,352 | `8864cf6fd29562643f24bb27addee2ea102feec8cf753c47358740d8d52489f7` | DRM-free 1.9 rebuild (PE timestamp 0x501755E8, 2012-07-31, no SecuROM sections) **with the Large Address Aware bit set** (characteristics 0x123). |
| same, LAA bit clear | 8,356,352 | `fb0cb9bbe40ad429743ddabe614150514fffa9ddbde1e091a7760e9ab8c21958` | The image before the owner's LAA patch (one bit at file offset 310). The Minimap Rotator gates on this hash. Backup kept by the addon project. |
| `cnc3game.dat.bak` | 13,411,592 | `0312a16a3a2f1ab575c9a155accee94e2b86cbbfc9208ab05bc37125bf621238` | Original 2007 1.9 image wrapped by SecuROM (sections `ars est artem celare .securom`). Not a target. |

Layout of the target image: base 0x400000, `.text` 0x401000–0xA2791F, `.rdata` 0xA28000, `.data` 0xB75000 (virtual size 0xB88A0), `.tls`, `.rsrc`. MSVC 8 (MSVCR80.dll). **Full RTTI** (`.?AV...@@` type descriptors): class names are recoverable for vtables, which makes profiles readable.

So the supported set starts as {fb0cb9bb (vanilla), 8864cf6f (vanilla + LAA)}; the installer must accept both and treat the LAA bit as orthogonal.

## KW
`cnc3ep1.dat` 8,860,160 bytes, SHA-256 `14ce459e52366a176cc4b9f1e659089d19da22404060481b61a1cb35c00286ad` (also an unwrapped build; `.bak` is the 14.3 MB SecuROM one). KW also has ReShade files in `RetailExe\1.2`. KW is secondary: the owner's target mods run on TW.

## Existing hooks already in the TW install (owner's own projects)
| File | SHA-256 | Project |
|---|---|---|
| `RetailExe\1.9\dinput8.dll` | `a0ce0330…cb56` | Minimap Rotator (DirectInput proxy, MinHook, D3D9 minimap) |
| `RetailExe\1.9\dsound.dll` | `05c76a86…d0bc` | Zoom Limit Remover (DirectSound proxy, MinHook) |
| game root `dinput8.dll` | same as above | leftover copy, not loaded by the engine (the engine runs from `RetailExe\1.9`) |

**Consequence for our loader:** `dinput8.dll` and `dsound.dll` are taken. The engine resolves `D3D9.DLL` with `LoadLibrary` + `Direct3DCreate9` (strings at 0xA31C54/0xA31C64), and `d3dx9_29.dll` imports it too, so a `d3d9.dll` proxy in `RetailExe\1.9` is loaded early, before any rendering, and is the natural home for our hooks. It must chain to the system d3d9 (or to an optional DXVK d3d9 renamed beside it). Other imported, non-KnownDLL candidates: `WINMM.dll` (timeBeginPeriod/timeGetTime), `d3dx9_29.dll`.

## Engine facts found so far (static)
- Process setup (func 0x54AA82): raises the priority class to ABOVE_NORMAL unless already HIGH/REALTIME; pins the process to CPU 0 **only** when the machine has exactly 2 logical CPUs (a 2007 HyperThreading workaround), restoring the mask afterwards. Not a factor on 8-thread CPUs.
- A `System::ThreadClass`/`ThreadWrapper` layer exists (priorities clamped to ±15, `SetThreadIdealProcessor` modulo CPU count). Known engine threads by RTTI: `MouseThreadClass`, `WatchdogThread`, `VideoDecodeThread`, GameSpy threads (`Peer`, `Buddy`, `Ping`, `Sake`, `Competition`, `Ad`), `NetworkTestThreadClass`.
- Built-in frame limiter: `UseFPSLimit` option and the `SET_FPS_LIMIT` script action ("Set max FPS to").

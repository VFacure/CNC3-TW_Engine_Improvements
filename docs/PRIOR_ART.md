# Prior art in this workspace (what we reuse)

- **Minimap_Rotator / Zoom_LimitRemover (+ KW ports):** C11 DLLs built with **Zig 0.13.0** (`zig cc -target x86-windows-gnu`), vendored **MinHook 1.3.4** (`tools/minhook`), proxy DLLs (`dinput8`, `dsound`) that forward to the system library, hook installation after the original init returns, and tests that run engine functions out of process (`test_native_zoom` loads the game image and calls the setter in a test process). We reuse: the toolchain (`..\Minimap_Rotator\tools\compiler\zig-windows-x86_64-0.13.0`), MinHook, the proxy pattern, and the "test engine code headlessly" method.
- **Python analysis deps:** `..\Minimap_Rotator\tools\python_deps` (capstone 5.0.9, pefile 2024.8.26). Our `tools/_deps.py` puts them on `sys.path` (override with `TWENG_PYDEPS`).
- **Zoom_LimitRemover's guard** checks instruction bytes and object layout rather than the file hash (accepts LAA). Our hooks are hash-gated per the project rules, with the LAA bit masked out of the hash check.
- **Set-TW-LargeAddressAware.ps1** (addon project): a model for a verified one-bit patch with backup and exact restore. LAA is already on in the owner's install.
- **Modding manual** (a local C&C 3 modding guide): LAA notes, file layout, skudef chain.

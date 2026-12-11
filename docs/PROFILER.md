# TWEngine profiler

Part of `build\d3d9.dll` (TWEngine), switched by `TWEngine.ini` `[Profiler] Enabled=1`. Observation only; it never writes engine memory.

## How it works
- **Loader:** TWEngine is a `d3d9.dll` proxy. The engine does `LoadLibraryA("D3D9.DLL")` (0x437A62), so a DLL beside `cnc3game.dat` is used. All named exports forward to the system d3d9 (or to `[D3D9] Chain=`); `Direct3DCreate9(Ex)` is wrapped. Init (log, identity, MinHook, profiler) runs on the first `Direct3DCreate9` call, on the engine's main thread, outside the loader lock.
- **Sampling:** a time-critical background thread wakes every `IntervalMs` (about 500 Hz in practice with `Sleep(1)`), suspends the main thread, reads EIP/ESP, scans the stack (up to `MaxStackScanKB`, within the TIB stack bounds) for return addresses into the engine `.text` (validated by a preceding call instruction), and resumes. No lock-taking call happens while the main thread is suspended. Tables: exclusive (EIP), inclusive (return addresses, counted once per sample), external callers (first engine frame when EIP is in another module: who calls the driver/CRT).
- **Frames:** MinHook on `IDirect3DDevice9::Present` and `IDirect3DSwapChain9::Present` (outermost call counted once): frame intervals (percentiles), time inside Present.
- **Simulation rate:** on known exes only, `[[0xC0CA7C]+0x38]` (GameLogic frame counter) gives logic frames per second, and a per-second timeline.
- **Also:** per-thread CPU (with start module), process CPU, peak private bytes and used virtual address space, the device creation parameters.
- **File I/O (`FileIO=1`, `src/fileio.c`):** forwarding hooks on the game's import slots of CreateFileA/W, ReadFile, SetFilePointer (kernel32) and fopen, fread, fseek (msvcr80); same arguments, result and last error. `[file_io]` gives calls, bytes, milliseconds, microseconds per call and share of the capture per API and per thread (main/other); `[file_read_sizes]` a histogram of read sizes (ReadFile + fread). Calls the CRT makes internally (fread -> ReadFile inside msvcr80) are not double-counted. Installed at the first `Direct3DCreate9`, so the very first start-up reads before the device exists are not counted; map loads are. Test: `tests/test_fileio.c` (24 checks) and `test_profiler.c`.
- **Control:** hotkey `HotkeyVK` (Scroll Lock) toggles a capture (chime on start, sound on stop); auto-stop after `CaptureSeconds`; periodic rewrite every `ReportSeconds`; `StartOnLoad=1` for tests.

## Reading a report
`python tools\rtti.py` once (writes `build\rtti.json`), then `python tools\analyze_profile.py <report> --md docs\profiles\<name>.md`. Inclusive numbers are approximate: stack scanning also picks up stale return addresses left in locals.

## Tests
`tests\test_profiler.c` (headless): SHA-256 vectors, export forwarding, device creation through the proxy, Present timing, unknown-exe gating of the logic counter, and attribution (the hottest address must lie in `burn_inner`; `burn_outer` must appear as a caller in more than half of the samples). `.\build.ps1; .\test.ps1`.

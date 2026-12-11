# E9 CrashReport (`[CrashReport] Enabled=1`, ON)

**Why.** The roadmap item "crash fixes" needs crash data, and the owner's crashes so far leave nothing usable
(the game's own handler writes a short text and shows a message box). TWEngine now writes, on a crash only:
`TWEngine_crash_<date>_<time>_<pid>.txt` (exception code and name, faulting address as module+offset, data
address for access violations, registers, x87 control/status, 32 code bytes around eip, frame-pointer call
chain, return addresses found on the stack, exe kind and canonical hash, TWEngine switches, logic frame,
module list) and a minidump (`.dmp`, small by default) beside the DLL (falls back to `%TEMP%` if the folder
is not writable). `Keep=10` prunes the oldest reports at start-up.

**How it stays neutral.**
- It runs only from the top-level unhandled-exception filter, i.e. when the process is already about to
  die (or when the game's own filter is about to run). Nothing executes, allocates or loads while the game is
  healthy: dbghelp is loaded and the reporter thread created at start-up (first `Direct3DCreate9`), the thread
  then sleeps on an event. No simulation code or data is touched, so lockstep, saves and replays are unaffected.
- The game registers its filter `0x406E1A` (TW 1.9, from WinMain `~0x4076A0`, via the IAT) and the C runtime
  (`msvcr80.dll`) clears the filter before `abort()`/invalid-parameter reports. Both import slots of
  `SetUnhandledExceptionFilter` are redirected to a function with the exact Windows contract (returns the
  previous filter); the filter the caller sets becomes the one TWEngine chains to after writing the report.
  So the game's handler still runs, with the same exception, and `SetUnhandledExceptionFilter(NULL)` still
  ends in Windows' default handling.
- The report is written by the sleeping thread (MiniDumpWriteDump from another thread, as Microsoft
  recommends); the crashing thread waits at most 60 s (180 s for a full dump). Text uses static buffers (the
  heap may be what broke). Only the first crash is reported; a fault inside the reporter goes straight on
  to the game's filter.
- Independent of `[Engine] Enabled` (a baseline run still reports crashes).

**Test.** `tests/test_crashreport.c` (47 checks, child-process crashes): main-thread and second-thread
access violations; the process still ends with `0xC0000005`; the "game" filter (registered through the
IAT after install, as the game does) still runs, after the report, with the same code; the return-value
contract (`prev == filter set before install`); `SetUnhandledExceptionFilter(NULL)` gives the no-filter
outcome and still a report; the report names the exception, the data address, a faulting address inside the
crashing function and the caller's return address; the dump is a valid MDMP; MiniDump=0 writes none;
reporter off writes nothing; Keep=10 prunes 12 old reports (and their dumps), oldest first.

## E10 out-of-memory report (`[CrashReport] OutOfMemory=1`, ON, 0.8.0)
The game's "Out of memory" message is not an exception, so the crash filter never sees it (the owner's addon
showed it intermittently, with misleading `AptFrameStack::GetHashSize` labels; manual chapter 84). Mapped on
TW 1.9: the engine's memory manager (object pointer at `0xBDAB88`, created at start-up `0x402A80`) calls a
callback when an allocation fails, `cb(manager, size, size + 64, user)` from `0x8A0BCE` (cdecl, result in al,
`add esp,16`). The game registers `0x4029B5` through the setter `0x89D33F` (`+0x4AC` callback, `+0x4B0` user);
`0x4029B5` shows the message and returns false.
TWEngine swaps that one data pointer (compare-exchange, only if it holds exactly `0x4029B5`; exact bytes of the
registration, setter and allocator call site are checked first, and against the real image in
`test_engine_image`) for a wrapper that writes `TWEngine_crash_<time>_<pid>_oomN.txt` and then calls `0x4029B5`
with the same arguments, returning its result. No code is patched. Report: failed request size, address-space
summary from a full VirtualQuery walk (committed private/image/mapped, reserved, free, **largest free block**,
count of free blocks of 1 MB or more), process private/working-set (current and peak), system physical and commit
memory, return addresses on the stack (who asked), modules. At most 3 per run; every call still reaches the game's
callback. This tells real exhaustion (no free space) from fragmentation (free space but no large block) from a
garbage request size (data bug). Test: `test_crashreport` (9 OOM checks: refusals, swap, argument/return
pass-through, report content, the 3-report cap).

**From the start of the process (0.8.0).** TWEngine's `d3d9.dll` is loaded during process start-up
(`d3dx9_29.dll`, a static import of the game, imports it), so the filter and the import hooks are installed in
`DllMain` (loader-lock-safe calls only: ini read, events, thread creation, VirtualProtect); dbghelp is loaded by
the reporter thread once it runs. Start-up crashes (INI and asset loading) are reported too; the log line comes
later from the first `Direct3DCreate9`. Test: `tests/test_crash_early.c` (real DLL, crash before any Direct3D
call, filter registered afterwards still runs, report and minidump written).

**Last files opened (`RecentFiles=1`, 0.8.0).** The forwarding file hooks of `src/fileio.c` (CreateFileA/W, fopen in the game's import table; same arguments, results and last error) also keep a lock-free ring of the last 16 file names (tail of long paths, failed opens marked, other threads labelled); both report kinds list them. Files inside `.big` archives are not opened individually, so for archive-based mods this names the archive or loose file last touched. Test: `test_crash_early` checks a failed open appears.

**Not covered.** Fast-fail (`__fastfail`,
which bypasses filters by design), and hangs. A debugger attached disables unhandled-exception filters.

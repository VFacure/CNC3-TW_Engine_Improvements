# FastRenderLock (`[Engine] FastRenderLock=1`)

**What:** the engine serialises its Direct3D calls with an unnamed kernel mutex (`CreateMutexA` at 0x4379FC, handle in 0xBE0F24). Lock 0x425013 = `WaitForSingleObject(m, 20000)` + bookkeeping (owner 0xBE1E80, depth 0xBE1E84, critical section 0xBE0F0C); unlock 0x42AF0E = bookkeeping + `ReleaseMutex(m)`. 20 call sites for lock, 124 for unlock; each is a WoW64 system call. The handle has exactly three references (create, wait, release; scan of the image).

**Change:** the operands of the two `call dword ptr [IAT]` instructions (0x425020, 0x42AF4E; 4 bytes each) are pointed at a user-mode recursive lock (`src/renderlock.c`): critical section + owner thread + depth, wait with timeout returning `WAIT_OBJECT_0`/`WAIT_TIMEOUT`, release by a non-owner fails with `ERROR_NOT_OWNER`. The engine's own code around the calls runs unchanged. Installed on the first `Direct3DCreate9`, when the engine's main thread already holds the mutex (it locks right after creating it): that depth is carried over, and the kernel mutex then stays owned by the main thread for good (nobody waits on it again).

**Gates:** canonical exe hash TW 1.9, exact bytes `FF 15 B8 81 A2 00` / `FF 15 4C 81 A2 00` at the sites, and the lock either free or held by the installing thread; otherwise it logs why and does nothing.

**Behaviour:** rendering-side only (orders D3D calls; no simulation state). Identical semantics except two pathological cases: a thread that dies while holding the lock (mutex: next waiter gets `WAIT_ABANDONED`, treated as acquired; here: waiters time out after 20 s, which the engine already handles), and a thread blocked on the kernel mutex at the instant of installation (none exist at that point of start-up). Contended waits poll with `Sleep(0)`/`Sleep(1)` after a short spin.

**Test:** `tests/test_engine_renderlock.c` runs the engine's own lock/unlock in place (engine-image host): byte-exact patch, carried depth, recursion, 4 threads x 20000 nested pairs mutually exclusive with no lost update, balanced engine bookkeeping, timeout and non-owner release. Measured on this machine: **513 ns per lock+unlock pair with the kernel mutex, 56-67 ns with the fast lock**.

**Expected gain (inferred):** the 1v1 profile shows `WaitForSingleObject` + `ReleaseMutex` syscalls at about 1.9 % of the main thread; about 1.7 % should go. To be measured in-game (live test #2).

**Rollback:** `FastRenderLock=0` (or uninstall). Nothing is written to disk.

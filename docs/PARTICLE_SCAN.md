# ParticleBucketScan (`[Engine] ParticleBucketScan=1`)

**What:** `GPUParticleSystemStorageModule` (0x7570B6) refills a GPU particle storage node's vertex buffer when it is dirty. GpuDrawModule::v7 (0x75D9FB) calls it for every node `i = 0..count-1`, in each effect pass (call site 0x75DB83). To find a node's particles, the loop at 0x757149..0x7571A1 walks **every particle of every particle system** and keeps those whose `+0x54` field is the node, then calls the vertex writer 0x74B434 (reads the particle, writes `stride` vertices at `base + p[+0x58] * this[+0x28] * 0x28`). Cost = dirty nodes x all particles.

**Evidence:** exclusive samples in that loop over the owner's four 1v1 captures, in match order: 0.59 %, 1.59 %, 2.67 %, 3.81 % of the main thread, rising with the number of particles (quadratic growth). The 8-AI case is expected to be worse (inferred; to be measured).

**Change:** the loop is replaced (6-byte jump at 0x757149, back at 0x7571A1) by a lookup in an index built with one pass over the same lists in the same order (open-addressing table node -> chain of particles in scan order). The same particles reach the same writer, in the same order, with the same 32-bit destination arithmetic. The call at 0x75DB83 is redirected through a stub that starts a new index generation whenever `i == 0` (a new node sequence), so an index never outlives the caller's loop; inside that loop only Direct3D calls run. If the index cannot be allocated, the original scan runs (same code path in C).

**Gates:** canonical TW 1.9 hash; the 88 replaced bytes and the 5-byte call must match exactly.

**Behaviour:** rendering only (vertex buffers of GPU particles); identical buffer contents, so identical pictures. No simulation state is touched.

**Test:** `tests/test_engine_particlescan.c` runs the engine's own 0x7570B6 and 0x74B434 in place on synthetic data with the engine's layout (only the VB lock/unlock and draw helper are stubbed): 4 scenarios (up to 64 nodes, 6000 particles; particles of foreign nodes; duplicate slots so write order matters), each also after particles move and a system disappears, plus a 200-node / 20000-particle scene: **all vertex buffers byte-identical** to the original. Timing of the large scene with all nodes dirty: **7.4-10.0 ms -> 1.7-4.2 ms per sequence** (the remainder is the vertex writing and clearing the original also does).

**Expected in-game gain (inferred):** most of the loop's share, about 0.6-3.8 % of the main thread in the 1v1 captures, more with more particles. To be measured (live test #2).

**Rollback:** `ParticleBucketScan=0` (or uninstall).

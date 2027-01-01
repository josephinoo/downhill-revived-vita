# 299: PS Vita viability spike (arm32 core + guest memory)

Status: in progress

Branch `vita/core-spike` from `main` 15f0cccc, started 2026-12-05. This file is the lane's plan
while it runs and its finding when it merges. Someone who has only this file and the git log must
be able to pick the lane up. The ODD tracker with specs and task routes is
`odd/tasks/vita-spike.md`.

## Goal and acceptance

Decide, with measured numbers and not promises, whether the Vita can carry this port's
architecture before any renderer investment:

- (a) `dhd_core.wasm` + the wasm2c units + module-side runtime/HLE compile and link with vitasdk
  for `armv7-a` (32-bit), reusing the iOS bounds-check mode instead of guard pages
  (`build_host64.py:460`, findings 258/267);
- (b) the guest memory layout fits a Vita homebrew pool grown by DMR (max 381 MiB MAIN, no POSIX
  mmap/memfd on Vita: the reservation becomes real `sceAppMgr` blocks and a smaller wasm
  `MAX_MEMORY` than the 2 GiB of `build_wasm.py:68`);
- (c) the app boots on the user's retail Vita to a placeholder-presented frame with a state trace
  matching the base build's boot trace.

Acceptance, exactly: `port/tools/build_host64.py --target vita-arm32` (or a sibling
`build_vita.py`) produces a VPK; a `vita-agent-use` screenshot shows the placeholder frame; the
lane report lists peak app RAM and VMEM against 381 MiB / 112 MiB, boot phase timings, per-core
load with CapUnlocker, and audio cost per frame against 1 ms; and this file ends `current` with a
GO or NO-GO for the renderer slice, with the numbers that decided it.

Out of scope: the GXM renderer itself, online modes, frame-rate tuning, VPK release packaging.
`src/`, `include/`, `config/` are untouched (port changes live in `port/`).

## Progress

- [x] 2026-12-05: docs-only first commit (this file, the ODD tracker); research verified against
  primary sources (see tracker Log L5).
- [x] 2026-12-24: rebased on 0.9.0 (f1d9a076); renumbered from 285, which upstream took.
- [x] 2026-12-24: the core builds on a Mac (`build_wasm.py`, LLVM 22, wasi-sdk 34, WABT 1.0.42):
  strict link ok, 148 imports, 8,479,994 bytes, 376 s from an empty cache.
- [x] 2026-12-24: the emulator loop, `port/vita/run_vita3k.py`: installs a VPK in an emulator home of
  its own, runs it, waits for its log's ready line, takes the window's picture, closes it.
  `port/vita/smoke.c` starts in Vita3K and writes its log; no picture yet: vitaGL needs
  `libshacccg.suprx`, which only the owner's console has.
- [x] 2026-12-24: one of the 8 parts of wasm2c's C (7.8 MB) compiles unchanged with vitasdk's gcc
  15.2 (-O1, Thumb, NEON): 1.0 MB of code, 74 s. The whole core is an estimated 16 MB.
- [x] 2026-12-24: all 8 parts compile for the Vita: 16.6 MB of code, 7.5 min with 4 jobs. Not linked yet.
- [x] 2026-12-24: the first picture of the game drawn by vitaGL in Vita3K, without the shader compiler:
  the memory card screen, 6 draws, by eye the same as the Mac's. `DHD_PICTURE_DUMP` (`port/vita/picture_dump.inc`)
  writes the native renderer's pictures on a PC; `port/vita/viewer.c` draws one (flat 2D only: no
  depth, alpha test, fog, conversions or surface reads). Nothing has run on a console yet.
- [x] 2026-12-24: `port/vita/gl_render.c` (`dhd_render.h` on vitaGL) and the whole game in Vita3K: title,
  menus with the pad, and a race with its riders and HUD. Not run to a finish line.
- [x] 2026-12-24: speed, in Vita3K on a Mac in low power mode (so for comparison only): race fly-by 25-44
  fps, starting grid 16. In use: heap 116-125 MiB, GL 209 of 235 MiB.
- [x] 2026-12-25: a race on the console runs at about 12 fps (7.8 to 12.9; 500 and 222 MHz, the profiler on), from 6.6
  to 9.4 before the kept geometry was given to any loop. A picture's CPU time: game thread 62 to 71 ms, VU 59 to 71, GS
  25 to 37, renderer 17 to 24, sound 25 to 35. 30 fps needs every thread under 33.
- [x] 2026-12-25: four optimization rounds (exporting uniquely-owned `static` core functions to ARM, opaque discard-free
  fragment shader + GL state/uniform/skin caching, 200-sample local-stack sound mixing + inlined voice/ADSR/stream
  helpers, 80 MiB Vita texture budget, `-Os` cold ARM units, `-O2` `vu0_native.c`, `!noalias` separating `ps2` from
  guest RAM in `recomp/`, and PC-profiled Round 4 fixes across `mesh_blocks.inc`, `mesh_static.inc`, `vu1_mesh.inc`,
  `unpack_neon.inc`, `vif.c`, `graphics_queue.c`/`gs_queue.inc`, `ps2asm.c`, `recomp.h`). Measured on retail PS Vita
  through Round 3 at stock 444 MHz: **13.4-15.2 fps** (30 s race windows; 14.9-15.4 fps steady in finish section),
  `game` 66-77 ms (41-43 ms finish), `vu` 55-67 ms, `gs` 26-39 ms, `gl draw` 15-23 ms, `sound` 32-45 ms (14.6-17.8 ms
  quiet), GL memory steady at 120-125 of 155 MiB (0 `[VMEM-bound]`, `error 0`, `0 changed, 0 wrong`); Round 4 timed in
  Vita3K and ready for retail Vita measurement.
- [ ] Alpha uploads and page conversions of the native renderer are not drawn, but for the dust's (below); colours differ
  in places.
- [ ] A race in Vita3K, then on the console with times per thread; GO or NO-GO for 30 FPS.

## Decisions

- 30 FPS locked cap (owner's choice, 2026-12-05): a frame costs 33.3 ms; 60 was rejected with the
  budget numbers, per the "warn once, then proceed" rule.
- Render path (owner, 2026-12-28): **sceGxm itself, no vitaGL** (below, "The renderer without vitaGL"). What
  this list says of vitaGL before that date is history.
- Render path from 2026-12-24 to 2026-12-28 (replacing 2026-12-05's native sceGxm): **vitaGL** behind the
  `dhd_render.h` C ABI. wgpu has no Vita backend, so this is a second implementation of that ABI, the
  Vita's only one. The owner wants a picture first and speed after.
- Tests run in Vita3K; its speed says nothing about the console's. Its Vulkan renderer draws
  vitaGL's `glScissor` wrong (Vita3K issue 4064), so test builds will cut in the shader.
- Shaders: vitaGL starts without `libshacccg.suprx` and takes precompiled GXPs through
  `glShaderBinary`, in its own wrapping (a count of matrix uniforms, their parameter numbers, the GXP).
  The compiler is needed only to make our own GXPs, so a package can ship them and players need none.
- Every draw sets its attribute pointers and passes `first` 0: with `first` set, Vita3K loses the
  vertices numbered `count` and up (seen with client arrays and with a buffer; vitaGL or Vita3K, not settled).
- Guest memory: a table of 512 host bases, one per 4 MiB of guest address, instead of mapped RAM
  views; every view points at the one 32 MB block.
- The Native VU translated loops (finding 194, WGSL in `port/gs`) are part of the renderer slice
  cost, not the spike; the spike may lean on the emulated VU1 only because it is a measurement
  target, never a shipping path (AGENTS decision table).
- Game data stays the owner's retail ISO (SHA-1 checked, finding 053), copied by them to the
  memory card; nothing game-related is ever committed.
- All lane work runs inline or through native OpenCode agents; no agy delegation (owner's call).
- Toolchain: the installed vitasdk (gcc 15.2, built 2026-05-24) for now; a pinned release before any
  package is published.

- The VU thread was the limit (its meshes were about 25 of 36 ms in the menus). Two workers that built the batches for
  it helped in Vita3K and lost on the console (title: 6.9 fps without them, 5.9 and 5.8 with 16 and 128 batches in
  flight), so they are gone. A batch wholly beside the picture (6 to 52% of the mesh vertices in seven scenes) is dropped.
- On the console, the menus' 84,000 vertices a picture took the render thread 112 ms to place, cut and colour, and
  vitaGL 2 ms to draw. The meshes now go to the GPU as the VU thread leaves them (`shaders/mesh_*.cg`): the shader
  places them, clip planes are the scissor. On the console drawing fell from about 115 ms to 11 ms a picture; the
  menus stay at 5 to 7.5 fps, because the VU thread then takes about 134 ms.
- Most of that is `mesh_build`. Two causes, found with the help of other ports' sources (DEMENTOforVITA's `mt_fast.h`,
  vita-nfshp2's `ecstasye.cpp`): gcc without fast-math makes `vcgtq_f32` four scalar compares, so the loops use the
  differences' signs; and a batch reaching behind the near bound put every triangle through the clipper's three
  transforms, mostly to draw nothing, so `mesh_planes_neon` tests each vertex once and drops a batch that is all off
  one plane. In Vita3K such a batch went from 27-40 us to 3 us. Not yet timed on the console.
- On the console a batch alone then takes 14 to 17 us (42 to 50 for the two lit loops), a semaphore's signal 4 us and
  a sleep of 20 us really 464 us. The title still runs at 6.9 fps with 118 ms for the VU thread: what is left is the
  number of batches, 1,300 to 2,100 a picture, 1.6 MB of VIF stream unpacked and transformed again every time.
- Nearly all of them come again unchanged (same strip and pool): 97 to 98 % in a race's fly-by, 75 to 92 % in the
  menus, under only 50 to 250 different matrices a picture (counted in Vita3K).
- So `mesh_static.inc` keeps a batch's vertices in GPU memory the second time it comes, and from then on the queue gets
  its matrix, tint and texture offset (`GsMeshObject`), after a test of its box; the shader does the loop's maths. The
  lit, highlighted and environment loops and a batch across the near bound are still built. In Vita3K, against the
  same build with `DHD_VITA_NO_STATIC=1`: 46 fps for 36, 53 for 45 and 53 for 47 in the menus' first scenes; the
  pictures look the same. A race's fly-by runs at 49 to 56 fps there, the starting
  grid at 23 to 28 (VU thread 30 to 38 ms).
- On the console that brought nothing: the title stays at 6 fps, a race runs at 3.3 to 5.4. Telling that a batch is the
  one of before costs 14 us, as much as building it. Vita3K's timings do not say where the console's time goes.
- Measured on the console in a race (about 3.7 fps), the VU thread's 250 ms a picture are: UNPACKs 55, the emulated
  program 0040 37, the lit loops 13A0 and 1110 35, the rest spread. `unpack_neon.inc` does a whole UNPACK of the common
  forms at a time (`test_unpack.c` compares it with the rules): from 3.0 to 3.3 us to 2.2 to 2.8 a command there, with
  0.7 us of clock in each.
- `DHD_VITA_PROF=1` samples where the four busy threads are, on the console itself (`profile.inc`; `profile.py` names the
  functions). The game thread in a race: 26 % in the system (waits in it), 14 % mixing sound (`render`, `reverb_sample`,
  `snd_adsr_tick`), about 20 % VU0 programs, the rest flat over hundreds of functions. The GS thread: about 35 % turning
  textures' pixels one by one (`gs_pixel_address`, `gs_image_pixel`, with a software division each).
- The GL memory is full in a race (163 of 164 MB): textures of 256 KiB were refused.
  Each refusal makes vitaGL finish the GPU and try again: 243 of them, and pictures of up to 1.6 s. 32 MB of it was
  vitaGL's pool for vertices handed over from the CPU, which nothing here uses: it is 4 MB now, the rest went to the
  heap and to GL. On the console, in a race: no refusal, and drawing a picture takes 36 ms at most.
- `mesh_blocks.inc`: a block of VIF1 words that comes again from the same address (92 % of them in the fly-by) sends the
  meshes it made before, with nothing unpacked. The title's VU thread went from 160 to 175 ms to 112 to 147, a race's
  start only from about 230 to 215: the riders' blocks change. `DHD_VITA_BLOCKS=0` turns it off, 2 compares.
- Broken horizontal lines over a race, on the console alone, come from loading a stored Z buffer again: they are gone
  with `DHD_VITA_ZLOAD=0`. Without the load the race's "freeride" sign was missing, because vitaGL starts a scene's Z at
  1.0, the nearest there is for this game's Z. `gl_render.c` now gives every scene a tiled DF32 surface (no mask bit)
  that starts at 0.0, and the sign is there with and without the load (Vita3K; the lines are not yet looked for on the
  console with the new surface). A white light shows in the fly-by now that did not before: not explained yet.
- The game's sound is made on a thread of its own ("sound", `sound_tick_job`), with a copy of the core's instance and
  a stack of its own. On the console the title's game thread went from about 76 to 61 ms a picture.
- The riders' light (VU1 1280), pose (0640) and shared set-up (1AE0) are native (`vu1_native_pass.h`), 9 to 26 times as
  fast on a Mac as the translated blocks and with the same results in 9000 random runs (`test_pass.c`). Their lit
  meshes take the NEON loop (`mesh_vertices_neon`). Not yet timed on the console.
- The game thread's VU0 programs left the recompiled core (`vu0_native.c`, `host_vu0_run`): the same source, compiled
  for ARM itself. `DHD_VITA_VU0=0` runs them in the core. Not yet timed on the console, nor compared with the core's.
- The game's code goes straight to ARM (`build_arm.py`, `arm_pass.cpp`): each unit's LLVM IR, as the wasm build has it,
  passes an LLVM pass that sends guest addresses through `vita_pages` and gives the functions wasm2c's names, and clang
  compiles it for the Cortex-A9. The native ones win at the link; what the pass refuses stays in the recompiled core.
  15,425 functions are native and 265 are not. In Vita3K a race's start went from 22-25 to 38-44 pictures a second,
  riding from there 32 to 35 (game 24-29 ms, VU 17-19, not on the console yet).
- Those units add, subtract and multiply floats with the console's FPU (toward zero, denormals flushed), not with the
  wasm core's exact detour through doubles: an addition keeps all its guard bits, the EE one, so the last bit can
  differ. `DHD_ARM_EXACT=1` for `build_arm.py` compiles the exact arithmetic.
- The console showed solid things half transparent. Colours, which go up to 2, now leave the vertex shader as a
  TEXCOORD, not a COLOR (which may be held to 1). Not yet confirmed on the console.
- Vita3K copies the range of vertices a draw names, and those of a picture's meshes overran its ring (garbage). There,
  and only there, a mesh gets a copy of its own vertices (`raw_apart`; `test_read` tells the emulator).
- Shadows and the lens flare are off by default. The flare also needs the Z probe's read-back, which
  `gl_render.c` does not have: it was drawn through the hills.
- The game's inline assembly for the PS2's vector units works on NEON registers in the Vita's build (`PS2_ASM_NATIVE` in
  `ps2asm.c`) and no longer word by word through memory. `test_ps2asm_native.py` compares its 526 programs with the
  portable C on random registers: none differs. A quarter of the game thread was in them; not timed on the console yet.
- The particles' two VU1 loops (29C0, 2CE8) are native too, and the shared set-up (1AE0) keeps its registers in
  registers: 26, 18 and 12 times as fast on a Mac as the translated blocks, the same results in 3,000 random rounds
  each (`test_pass.c`, whose inputs owe nothing to the game's own order of calls). Not timed on the console yet.
- The game and the VU thread, the two longest, have a core each to themselves; GS and sound share the other two with the
  renderer. Read for this: celosia (Shadow of the Colossus recompiled for the Vita, GPL-3, no code taken), which found
  its main thread waiting for memory 42 % of the time, prefetches by hand and moves whole subsystems to idle cores.
- Uniquely owned `static` functions in `dhd.map` are now exported by `arm_pass.cpp` as `w2c_core_*` when their signature
  matches (`build_arm.py`, `test_arm_pass.py`). Previously `sound_tick` stayed in wasm2c because `sound_tick_job` was
  static, so `render`, `reverb_sample`, `sound_tick_now`, `handler_*`, `duckers_tick` and `reschedule` all ran in
  wasm2c (ranks 0 and 4 of `hot_functions.txt`) while their ARM+NEON copies were dead-stripped; moving them to native ARM
  cut sound time in Vita3K from 1.4-5.2 ms to 0.5-0.7 ms a picture.
- `mesh_blocks.inc` no longer rejects `0040`/`1510` blocks when `m[180]` was unpacked in a preceding transfer (checking
  `m[180]` on replay instead; verified with `DHD_VITA_BLOCKS=2`: 0 changed, 0 wrong), and `0030`/`0050` GIF packet kicks
  below `BLOCK_LOW` no longer force `blocks_settle()` or clear `mesh_posed`. Leftover `dbg_on()` logging in
  `mesh_static.inc` was removed.
- The GS thread (`port/gs/native_core.inc`) skips `native_state()`/`native_texture()` in `native_mesh()` when GS
  registers did not change across consecutive meshes, uses a same-field 64-entry direct-mapped texture memo when GS
  memory and CLUT are unchanged, and widens static mesh indices with NEON on Vita.
- `gl_render.c` gates per-draw `sceKernelGetProcessTimeWide()` calls behind `DHD_VITA_GL_TIMERS=1`, caches GL program,
  projection, pipeline state, textures, VBO/EBO/attributes, mesh uniforms and `GsMeshSkin` bone uploads across draws,
  skips `program` uniform uploads on GPU mesh draws, and uses a `discard`-free opaque fragment shader
  (`shaders/mesh_opaque_f.cg` -> `.gxp`, 364 bytes) when alpha test is off so PowerVR SGX543 keeps TBDR HSR/early-Z.
- Timed on a retail PS Vita at 444 MHz (`DHD_FPS=30`, `DHD_VITA_ZLOAD=0`, `DHD_SCALE=1.5`, `DHD_VITA_PROF=1`):
  race ran 3,480 pictures / 1.28M draws with `error 0` and `0 changed, 0 wrong` at 10.1-14.7 fps (30 s average 13.9 fps;
  previous baseline at 500 MHz was 7.2-9.4 fps): `game` 64-93 ms, `vu` 49-76 ms, `gs` 27-62 ms, `gl draw` 15.6-19.3 ms
  (down from 26-32 ms), `sound` 34-72 ms, VIF1 blocks replaying ~80 % of words (168k-255k of 210k-322k).
- Profiling that run (`prof.bin`, 126k samples/thread in race) showed four main remaining costs, now addressed:
  1. `sound` (`w2c_core_render` 36.9 %, `reverb_sample` 5.9 %, `snd_adsr_tick` 4.9 %, `__udivmoddi4` 0.9 %): `render()`
     now mixes in 200-sample grain blocks (`mix_block` + `reverb_block`) keeping each active voice/stream and reverb FIR
     ring on the local stack (`own()` in `arm_pass.cpp`, avoiding per-sample `vita_pages` lookups and 64-bit modulo) and
     inlines `adsr_tick()` (verified bit-exact by `port/hle/test_sound.c`).
  2. `game` VU0 (`vu0n_run` 5.6 %, `vu0c_run` 2.2 %, `host_vu0_run` / `vita_guest_address` 1.5 %): split `capture()` so
     `vu0n_run`'s stack frame drops from 3,544 bytes, cached the host pointer for `0x11000000` (`vu0_is_game_code`) and
     `host_vu0_run`'s `GUEST()` pointers, and checked `fpscr` inline on ARMv7.
  3. `vu` (`vif_words` 10.4 %, `block_hash` 4.1 %): removed `k % wl` / `k / wl` software divisions from `block_unpack()`
     with a word-mask fast path for contiguous unmasked unpacks, and replaced 32-bit NEON multiplies in `block_hash()`'s
     loop with 1-cycle add/xor/shift mixing.
  4. GL memory hit 154 of 155 MiB (`[VMEM-bound]`) with `DHD_NATIVE_TEXTURE_MB=128`; lowered the Vita default in
     `port/vita/rust_vita.c` to 80 MiB so LRU trimming keeps ~20 MiB of GL headroom without thrashing.
  5. Cold ARM units in `build_arm.py` now compile at `-Os` (keeping `-O2` for `port/` and units containing functions in
     `hot_functions.txt`, an idea from JSRF-Vita `M16-D13`, no code taken), shrinking `game.vpk` from 7.62 MiB to
     7.2 MiB to reduce Cortex-A9 32 KiB I-cache pressure.
- A second retail PS Vita run (`DHD_NATIVE_TEXTURE_MB=80`, 3,000 pictures / 1.06M draws, `error 0`, `0 changed, 0 wrong`)
  kept GL memory at 123-125 of 155 MiB (zero `[VMEM-bound]`, `heap` 108 MiB, `low1%` 3.1 -> 4.4 fps, max frame
  353.7 -> 233.8 ms, `game` `(system)` 31.7 -> 14.3 %, `reverb_sample` and `__udivmoddi4` gone from `prof.bin`).
  Its profile exposed three more targets, now fixed:
  1. `voice_interpolated` (17.8 %), `adsr_tick` (4.2 %) and `stream_interpolated_at` (3.4 %) were exported as
     non-inlined `w2c_core_*` calls before `dhd-arm`, forcing `vita_pages` lookups on local stack `lv`/`ls`; marked
     `always_inline` (`SND_INLINE`, along with `gaussian_sample`) so `always-inline` folds them into `w2c_core_render`
     before `dhd-arm`.
  2. `port/vita/vu0_native.c` (`vu0n_run` 7.8 %, `vu0c_run` 2.9 %, `vu0c_08D0` 1.7 %) has no VU1 AOT blocks yet was
     compiled at `-O1` beside `vu0_interp.c`; switched `vu0_native.c` to `-O2` in `build_vita.py`.
  3. Recompiled MIPS functions (`rc_func_0021B8A8` 8.8 %, `rc_func_00213C08` 4.8 %, `rc_func_0021CC44` 2.4 %,
     `rc_func_002628A0` 1.5 %, `rc_func_00213658` 1.1 % = 18.6 % of `game`) flushed `ps2.gpr[]`/`ps2.fpr[]` before
     every guest load/store due to `volatile` in `rc_store32`/`rc_store64` and `ps2`/RAM aliasing; dropped `volatile`
     on plain RAM stores under `PS2_VITA_ARM` (`recomp.h`) and tagged `ps2` vs guest RAM accesses with disjoint
     `!alias.scope`/`!noalias` metadata in `recomp/` units (`arm_pass.cpp`, tested in `test_arm_pass.py`; idea from
     JSRF-Vita `M16-D9`, no code taken). Also kept natural alignment on `alloca` stack accesses in `port/`.
- A third retail PS Vita run at 444 MHz (3,420 pictures / 1.31M draws, `error 0`, `0 without room`, `0 changed, 0 wrong`)
  reached 13.4-15.2 fps (30 s windows; 14.9-15.4 fps steady in the quieter finish section where `game` dropped to
  41-43 ms and `sound` to 14.6-17.8 ms; during active riding `game` dropped to 66-77 ms and `vu` held 55-67 ms at
  95-99 % Core 1; `voice_interpolated`/`adsr_tick`/`stream_interpolated_at` vanished from `prof.bin` and `vu0n_run`
  dropped 7.8 -> 6.3 %). PC-level profiling of `prof.bin` against `game.elf` exposed seven exact instruction hotspots,
  now fixed:
  1. `block_feed` (7.2 % of `vu`): 35.5 % of the function was two scalar 32-word bitset loops (`owed[i].need &= ~written`,
     `owed_any |= written`) plus `memcmp` on 8-byte hashes; vectorized both loops with 128-bit NEON, inlined hash and
     `block_same()` comparisons, replaced `block_apart()`'s bit-by-bit scan with word masks, and used an advancing pointer
     in `block_hash()`.
  2. `mesh_static_draw` (3.8 % of `vu`): 49.4 % was Cortex-A9 VFP/NEON pipeline flush stalls inside `mesh_static_seen()`;
     rewrote `mesh_static_seen()` in pure unrolled NEON and cached `vita_static_vertices != 0` in `mesh_static_send()`
     to drop a per-batch acquire barrier.
  3. `run_micro` (7.1 % of `vu`): 13.1 % was `mesh_before()`'s 12-iteration linear scan of `mesh_programs[]` (now an O(1)
     `switch`), 5.1 % was `mesh_enabled()`'s acquire barrier on `gs_mesh_setting` (now relaxed), and `mesh_before()` no
     longer calls `host_fp_csr()` on ARM where `set_mode` is constant 0.
  4. `vif_words` (12.9 %) + `unpack_stream` (2.9 %): fast-skipped VIF `NOP` (`0x00000000`) words before `command()`,
     replaced per-word `MPG` compare + 64-bit version increment (5.1 % of `vif_words`) with `memcmp`/`memcpy` + single
     increment, extended `unpack_neon()` to `V2-16` masked with `row`/`col[0]` fills (32.8 % of `unpack_stream`),
     `S-32`, `V2-16` unmasked and `V4-16` (verified across 400k ASan/UBSan trials in `test_unpack.c`), and throttled
     `V4-32`/`V3-32` prefetches to every 4 vectors.
  5. `graphics_queue.c` + `gs_queue.inc` (`feed_words` 3.1 % of `game`, `graphics_gif_feed` 2.9 % + `consume` 1.7 % of
     `vu`, `gs_consume` 2.4 % of `gs`): replaced `atomic_exchange` (`ldrex`/`strex` monitor contention, 38 % of
     `feed_words`) with `memory_order_release` store + `memory_order_seq_cst` fence (`publish`), used `relaxed` loads for
     single-writer self-reads and `wake()`'s fast path after `publish()`, and cached `cached_consumed` in `feed_words()`.
  6. `vcallms` (`ps2asm.c`, 2.7 % of `game` across `vcallms`/`ps2_vu0_run`/`host_vu0_run`): under `PS2_VITA_ARM`, when no
     registered test hook exists, `vcallms()` calls `host_vu0_run` directly without the redundant `host_fp_csr()` +
     `ps2_vu0_run` hop.
  7. Unaligned MIPS loads (`recomp.h`, ~10 % of `rc_func_00213C08`): inlined `ps2_ldl`/`ps2_ldr`/`ps2_lwl`/`ps2_lwr` under
     `PS2_VITA_ARM` so recompiled units avoid out-of-line calls and preserve `!noalias` DSE across them.
- A fourth retail PS Vita run at 444 MHz (4,080 pictures / 1.66M draws, `error 0`, `0 without room`, `0 changed,
  0 wrong`) held 14.7 fps in race window 1 (`vu` busy dropped 52.0 -> 47.9 ms), 13.1 fps in heavy riding (`low1%`
  improved to 4.8 fps, `max` frame to 211.3 ms), and 15.4 fps in the finish section (`game` 60.2 ms, `vu` 51.4 ms at
  88-94 % Core 1, `gs` 26.0 ms, `gl draw` 16.9 ms, GL 125/155 MiB, heap 107 MiB). Confirmed `prof.bin` drops:
  `unpack_stream` 2.9 -> 1.6 %, `graphics_gif_feed` 2.9 -> 1.5 %, `consume` 1.7 -> 1.2 %, `gs_consume` 2.4 -> 1.9 %,
  `run_micro` 7.1 -> 5.7 %, `mesh_static_draw` 3.8 -> 3.1 %, `vif_words` 12.9 -> 11.8 %, `ps2_vu0_run` 0.9 -> 0.0 %,
  `feed_words` 3.1 -> 2.6 %. With Core 1 relieved, `game` (Core 0, 92-98 %) became the top limiter again while `sound`
  (31-58 ms), `gs` (26-43 ms) and `native` GL (17-24 ms) contended on Core 2. Round 5 attacks all three cores:
  1. Core 2 `sound` (`port/hle/sound.c`, `port/hle/sound_reverb.h`): replaced SSE2-via-wasm `gaussian_sample` (7
     NEON-to-ARM `vmov.u16` stalls per sample) with bit-exact scalar 4-tap Q15 under `PS2_VITA_ARM`; marked
     `adpcm_block_inline`, `stream_decode_block`, `mix_block`, `reverb_fir` and `reverb_block` `always_inline`
     (`SND_INLINE`) so `block`/`wet`/`down`/`up`/`lv`/`ls` live on the realigned native ARM stack with zero `vita_pages`
     lookups; marked scratch buffers `uninitialized` (`SND_NO_INIT`) to drop per-call 8 KiB `memclr` on `movie[]`.
     Verified `test_sound: ok`, 0 `vmov.u16`/0 `vtbl` in `port_hle_sound_c.o`, and `sound` 0.3-1.0 ms in Vita3K.
  2. Core 0 `game` (`kernel.c`, `sif.c`, `dma.c`, `graphics_queue.c`, `ps2asm.h`, `recomp.h`, `ps2float.h`,
     `arm_pass.cpp`): exported `pace_grid`/`kernel_screenshot_env` so `arm_pass` compiles `deliver`, `kernel_poll`,
     `intc_read` and `vsync` to native ARM (`report.txt` confirms all four `arm`); added `alarm_count` and
     `pending_count` O(1) fast paths in `kernel.c`/`sif.c`; coalesced `dma_poll()` onto a single `0x10008000` base;
     passed `guest_addr` directly into `feed_words()` (removing `GADDR()` linear scans); marked `ps2_ram_canonical`,
     `ps2_memory_address`, `rc_load_address` and `rc_store32/64/128` `always_inline`; added fast single-precision VFP
     helpers in `ps2float.h` under `PS2_VITA_ARM && !PS2_VITA_EXACT`; extended `dhd.recomp` `ps2`/RAM `!noalias` tagging
     to `port/runtime/ps2asm.c`.
  3. Core 1 `vu` + VU0 (`port/vita/vu1_native.c`, `port/runtime/vu0_interp.c`, `port/runtime/vu1_native_geometry.h`,
     `port/tools/vu1_aot.py`, `port/vita/mesh_blocks.inc`, `port/vita/mesh_static.inc`, `port/hle/vif.c`): split VU1
     native kernels and passes (`native_particles_2e48`, `native_setup_1ae0`, `native_particles_0e10`, `native_geometry_*`,
     `native_skin_468`, `native_light_1280`, `native_pose_640`, `native_burst_*`) into `port/vita/vu1_native.c` compiled
     at Clang `-O2` while keeping `vu1_aot.inc` and `vu1_native_clip.inc` (`vu1_native_clip_run`) at `-O1`; enabled
     ARMv7 NEON paths for `fmac_mac4` (one `vpadd_u32` instead of 34 `vmov.u8`), `vu1_ftoi4`, `native_clip`,
     `native_xyz_word`, `vu0c_itof`/`vu0c_ftoi`, and `operand4` in `vu0c_*` (dropping `vu0_native.c.o` `vbsl` count from
     1,898 to 9); skipped per-call `vmrs`/`vmsr fpscr` in `vu0n_run` under `PS2_VU0_NO_STICKY`; cached `0x11008000` in
     `vu1_is_game_code()`; moved `vf_ready`/`component_ready`/`flags` past the `memset` prefix of `Vu` (~160 B instead
     of 1,192 B per `ps2_vu1_run`, clearing scoreboard lazily on interpreted steps); added `[0, BLOCK_LOW)` / `wl == 1`
     fast paths in `block_unpack()`, word-level `__builtin_ctz` + gated `block_hash()` re-hash in `blocks_settle()`,
     NEON `block_lows` copies and `owed_any & written` early-out in `block_feed()`, 4-word compare + NEON tint check in
     `mesh_static.inc`, and moved `unpack_stream` ahead of `v->written % v->wl` in `vif.c`. Verified `0 differ` in
     `test_vu0_flags.py` and `test_ps2asm_native.py`.
  4. Linker layout (`port/vita/build_vita.py`, `port/vita/hot_functions.txt`): qualified `order.ld` to
     `*port_vita_gl_render.c.o(.text.draw)` so `gpu_exact.inc`'s cold `draw` no longer occupies the hot prefix, and
     regenerated `hot_functions.txt` (top 750) from the Round 4 retail `prof.bin`. Verified in Vita3K (`56.5-57.8 fps`,
     479k draws, `error 0`, `0 without room`, and `0 changed, 0 wrong` under `DHD_VITA_BLOCKS=2`).
- A fifth retail PS Vita run at 444 MHz (3,060 pictures / 929k draws, `error 0`, `0 without room`, `0 changed, 0 wrong`,
  GL 117-121 of 155 MiB, heap 106-107 MiB) jumped to 15.5-16.6 fps across 30 s race windows (race average 15.68 fps,
  peak 18.6 fps; menus 22.6 fps; track load 15.8 s): `vu` dropped 61.7 -> 48.7 ms (31.4-34.9 ms CPU, Core 1 down to
  87 %; all VU1 native kernels combined in `vu1_native_run_kernel` fell from ~10.8 % to 4.1 %), `sound` dropped
  40.4 -> 26.0 ms (-36 %), `game` dropped 71.7 -> 63.1 ms (46.2-47.8 ms CPU, Core 0 at 96-99 % is the #1 limiter on
  every frame), `gs` dropped 37.1 -> 33.3 ms, and `gl draw` dropped 19.4 -> 17.6 ms. `deliver`, `kernel_poll`,
  `intc_read`, `vsync` and `vu0c_08D0` dropped out of the top 25.
- PC-level profiling of the Round 5 retail `prof.bin` exposed exact hotspots across all three cores, fixed in Round 6:
  1. Core 2 `sound` (`w2c_core_render` 34.6 %, 26.0 ms): `Voice lv`, `wet[2][200][2]` and `Stream ls` still escaped
     `arm_pass.cpp`'s `escapes()` onto the guest shadow stack (`vita_pages`) because `snd_volume_tick`,
     `snd_adsr_prepare`, `snd_adpcm_block` inside `voice_interpolated`, `stream_mix_parameters`/`stream_next` on `&ls`,
     and the `wet_any[i] ? wet[i] : NULL` `SelectInst` ternary ran before `dhd-arm`. Made `volume_tick_inline` and
     `snd_adsr_prepare` `SND_INLINE`, switched `voice_interpolated` to `adpcm_block_inline` (single 16-byte `memcpy`
     + 2-nibble loop), hoisted `stream_mix_parameters`/`stream_next` onto `sp`, and replaced the ternary with an
     explicit `has_input` parameter in `reverb_block()`. Verified `lv`/`wet`/`ls`/`dry`/`down`/`up` all live on the
     16-byte-realigned native ARM stack (`5.8 KB`, `bfc #0, #4`), all `:128` stores aligned, and `test_sound: ok`.
  2. Core 2 `gs` + `native` GL (`draw` 10.9 %, `native_mesh` 5.4 %, `memcmp` 4.6 %, `gs_write_pixels` 3.8 %,
     `index_colours` 1.6 %): added a NEON `--wrap=memcmp` (`port/vita/host_vita.c`, `build_vita.py`, replacing newlib's
     4B/10-insn Thumb loop across all threads); rewrote `write_ct32` (`port/gs/memory.c`) with an 8-pixel NEON paired
     path + 64-entry LUT (verified 11.2M pixels, 0 differing in `test_gs`); cached `h->indices` and unrolled 8-wide
     NEON index widening + `object[12]` fast-reject in `native_mesh` and 4-wide NEON `vmlaq_u32` in
     `native_palette_digest` (`port/gs/native_core.inc`); added direct indexed texture upload
     (`vita_texture_create_indexed_u32`) skipping 4x RGBA expansion and `index_colours` when `indexed && !sharp`; added
     an unclipped non-mesh fast path (eliminating `used[]` double copies and per-triangle scissor VFP stalls) plus
     4-wide NEON `inverse4` and `all_q1` fast path in `port/vita/gl_render.c:draw()`.
  3. Core 0 `game` (`rc_func_0021B8A8` 9.2 %, `vu0n_run`/`vu0c_run`/`vcallms` 10.3 %, `rc_func_00213C08` 4.9 %,
     `feed_words`/`dma_poll`/`dma_mmio_write`/`ps2_vita_io_address` 5.8 %): switched `recomp.py` to lazy
     `ps2.gpr`/`ps2.fpr`/`ps2.fpu_acc` write-back under `PS2_VITA_ARM && !PS2_VITA_EXACT` (`RC_W_*`/`RC_FLUSH`, flushing
     only written regs before calls/returns/`PS2X`/direct `ps2.gpr` reads, preserving `_rc_ret` across `RC_RELOAD_ALL`
     — unlocked a hardware `tbb`/`tbh` jump table in `0021B8A8`); fused adjacent `ldl`/`ldr` and `lwl`/`lwr` pairs into
     `rc_load64_unaligned`/`rc_load32_unaligned` (with 4 MiB boundary guard) and inlined `pcgth` as NEON `vcgt.s16`
     (2 emitted in `00213C08`); added a 256-entry direct-mapped cache + direct calls to `ps2_recomp_scalar_call`;
     collapsed `ps2_vcallms` -> `vcallms`, consolidated `vu0_cfg_init()` + `switch (addr)` in `vu0_interp.c`, hoisted
     matrix-row/axis clamps and dropped redundant `vacc` stores in `vu0_native.h`, added NEON `store_fields` for
     `d=14/8/4/2/1`, and added `PS2_VU0_NO_FINAL_FLAGS` in `vu0_native.c`/`vu0_aot.py`; killed Clang's 4x `vmov.u16`
     stalls in `ps2_vita_io_address` and `dma_mmio_write`, added single-channel `dma_run_channel()`, skipped 0-length
     `feed()`, coalesced contiguous TTE+CNT transfers in `dma.c`, and inlined `<= 4`-word copies in `feed_words()`.
  4. Core 1 `vu` (`vif_words` 11.9 %, `block_feed` 7.4 %, `run_micro` 6.1 %, `vu1_native_run_kernel` 4.1 %,
     `mesh_static_draw` 3.1 %, `vu1_native_run_pass` 2.9 %, `ps2_vu1_run` 2.5 %): passed `watched` into `command()`
     (0 `bl codes_watched` in `vif_words`), fixed `block_record.at` aliasing on `words[i]`, unrolled V4-32/V3-32 4x in
     `noinline` `unpack_neon()` (`test_unpack`: 105k commands OK); inlined `vu_profile_enabled`/`mesh_overlay_b`/
     `mesh_send` fast paths, merged `vu1_diag` checks and cached `vif1_mmio` in `run_micro()`, dropped `memset(124)` in
     `mesh_header()`, and replaced GCC's scalar-VFP `vcgeq_f32` tint check in `mesh_static_draw` with integer IEEE bits;
     split `owed_need` + `owed_live` bitmask + `owed_summary` with 7-Q-reg unrolled `vbic` (eliminating `memcpy(300)`
     compaction), stopped 8-way probe on first free slot, compacted `BlockRun` and `VifState` (68 B vs 156 B `Vif`),
     and used `__builtin_ctz` in `block_next()` (`mesh_blocks.inc`); specialized `native_setup_1ae0` on
     `sticky_complete` and streamed `cpu.vf` stores (`vu1_native_pass.h`); migrated `native_particles_2e48` to clean
     `c[]` operands + `NATIVE_STORE_FILE` + scalar `VU_DIVF` (`vu1_native_2e48.h`); moved `Upper up` into the
     interpreter branch, added `switch (pc)` in `native_pass_at()`, and skipped per-block `memcmp` in `aot_find()`
     when `aot_package()` already verified the overlay (`vu1_aot.py`). Verified in Vita3K: `game` 4.5-5.2 ms, `vu`
     3.2-4.4 ms, `gl draw` 3.0-4.3 ms (~42 % faster across all three in Vita3K), `sound` 0.2-0.5 ms, 438k draws,
     `error 0`, `0 without room`, and `DHD_VITA_BLOCKS=2` passing inside the race with `0 changed, 0 wrong`; not yet
     timed on retail hardware.

## Surprises

- The kept VIF1 blocks were hardly ever kept: 120 to 250 of about 300 a picture were given up half way and unpacked
  again, and the log's "sent whole" counted them all the same. The game draws one object with any of the five prelit
  loops, by its place and light, and a kept batch answered only to the loop it was kept under. Its vertices are the same
  for all five, so the key leaves the loop out (17,700 kept batches became 10,600). With it: a batch across the near
  bound stays kept, the shader's fifth clip plane being that bound (w = 1, the game's clipper's own; `DHD_VITA_NEAR=0`
  builds it as before); a batch that reads nothing of what is owed does not have it made; a block refused is tried
  again every 64th time. Counted in Vita3K's race: none given up, 98 blocks made after all a picture became 19 to 33;
  `DHD_VITA_BLOCKS=2` finds no wrong key. What is still unpacked is mostly the riders' (their skinning programs): about
  65,000 words a picture at the start. Not timed on the console.
- Native code compiled without a word and then failed in a race, for three reasons, each found by counting Vita3K's
  "Invalid" accesses (0 now). ARM aligns 16-byte integers to 8, so structures with one were 8 bytes shorter than the
  game's: the pass now turns such offsets into bytes first. A table of labels (`goto *table[i]`) left an empty function:
  it becomes a switch with its own table. And `port.h` told virtual member functions by the function's low bit, which
  in wasm is a table index that can be odd. `test_arm_pass.py` checks the first two.
- The first native build ended at once on the console (C2-12828-1) and ran in Vita3K: `func_00208900` writes capitals
  over a string literal, which was in the program's read-only pages, and Vita3K does not protect those. The units'
  constants are in writable data now. In a dump, the text and the data segment are each moved by an amount of their own.

- `off_t` is 32 bits in vitasdk and the disc image is 2.5 GB: seeks past 2 GB went wrong. `host_vita.c` has 64-bit ones.
- vitaGL's precompiled vertex shader takes a float3 position and sets w to 1. Three bytes of it were changed so
  that clip-space positions go through. The shaders are now our own, compiled from Cg (`port/vita/shaders/README.md`).
- The console's screen stayed black, whatever the shaders. vitaGL's Z format is DF32M: a word's top bit says whether
  its pixel may be drawn. `gl_render.c` made every scene load its Z buffer, so the first one loaded zeros and hid all
  pixels; Vita3K ignores the bit. A buffer is loaded only once it was stored. Seen working on the console.
- The first run on a console ended at once (C2-12828-1): the fibers ran on stacks from malloc, and the kernel kills
  a system call made with a stack pointer outside the thread's own stack. They live in the game thread's stack now
  (`port/vita/fiber_stacks.h`).
- `glCompileShader` in the installed vitaGL crashes when a shader does not compile (its shader cache writes the
  missing program). Nothing is compiled on the console.
- First times on a console, in the menus: 3.5 to 5.4 fps; VU thread 186 to 283 ms a picture, GL drawing 107 to 150,
  game 61 to 100, GS 52 to 114. Threads had no core of their own and the clocks were not raised then.
- The FPSCR's rounding and denormal modes made the VU's maths two to three times slower; the graphics
  threads stay in NEON's own mode, so results are to nearest and not toward zero.
- Out of memory showed as the game closing: newlib's `_exit` freed the heap under the running threads.
- vitaGL (the installed build) stores the Z buffer between scenes and does not load it back: after the
  rider's shadow was drawn, the rider was gone. `gl_render.c` wraps `sceGxmBeginScene` to ask for both.
- A command joins batches from all over a picture, so its vertices' range can pass 65536: only those it
  uses are copied.
- Part of the track fell from 6 to 2.5 fps on the console: its textures passed the 40 MiB budget, so about 27 were
  freed and decoded again every picture, 370 ms on the GS thread. Decoding now works out a page's columns once
  (`gs_image_rect`), and a picture of at most 256 colours takes a byte a pixel in both memories (`gl_render.c`).
- `DHD_VU1_PROFILE` reads the clock around every VU1 program: on the console that alone slows the VU thread. Its
  numbers rank the programs; the frame rate of such a run says nothing.
- The VU0 programs' native code spent much of its time on the status and MAC flags of every operation (NEON to core
  moves, which stall a Cortex-A9) and on clearing a 1.4 KB structure each call. The game's executable has no `cfc2` of
  those flags and its 17 VU0 programs read only what they just set, so the Vita leaves the rest out
  (`PS2_VU0_NO_STICKY`; `port/vita/test_vu0_flags.py`). State traces differ from other builds in those bits.
- The game's code was 9 to 19 times its PS2 size on the console, whose instruction cache is 32 KiB: every access
  carried the browser build's address tests and every float operation its exactness steps. The console's page table and
  FPU do both already, so `PS2_VITA_ARM` leaves one compare per access: the busiest functions are 2.2 to 2.7 times
  smaller, the program 1 MB. In a race the game thread's samples were on 693 pages of 4 KiB spread over 16 MB;
  `port/vita/hot_functions.txt` (the console's own profile) now puts the busy functions side by side, an idea from
  NFSCVita (GPL-3, no code taken). Runs in Vita3K; its gain on the console is not measured yet.
- Build pipeline pitfall for future work: whenever any wasm-core unit changes (`port/hle/sound.c`, `port/runtime/*`),
  rebuilding the Vita VPK requires all three steps in order: `port/tools/build_wasm.py`, then
  `port/tools/build_host64.py --target macos-arm64 --out build/host64-macos --num-outputs 8` (omitting `--num-outputs 8`
  skips chunk regeneration and leaves stale `chunks/core_memory.c`, crashing at boot on `stderr` address mismatch), and
  then `bash build/vita/build.sh`.
- Cortex-A9 alignment rule: real Vita hardware traps on unaligned `:128` NEON loads/stores even when Vita3K accepts
  them. After changing `arm_pass.cpp` or `port/` units compiled to ARM, disassemble the changed `build/vita/arm/*.o`
  and verify every `:128` instruction accesses only 16-byte-realigned stack (`bfc r4, #0, #4`), PC-relative `.rodata`
  constants, or 16-byte-aligned `.data.own` globals — never guest RAM.
- Remaining targets for future rounds (for after measuring Round 5 on retail hardware): on `game` (Core 0), lazy
  `ps2.gpr[]` write-back, `$sp` no-IO fast path and `ldl`/`ldr` pair fusion in `recomp.py`; on `native` GL (Core 2),
  whole-screen non-mesh fast path and 4-wide NEON `q` reciprocal in `gl_render.c:draw()`; on `gs` (Core 2), page-run
  `gs_write_pixels` for `PSMT8`/`PSMT4`, `tex_memo` CSM1 validation, `--wrap=memcmp` NEON and a static
  `GL_ELEMENT_ARRAY_BUFFER` for `vita_static_indices`; on `vu` (Core 1), pure-NEON `native_setup_1ae0`, clean `c[]`
  operands in `native_particles_2e48`/`0e10`, and masked `V4-32`/`V4-8`/`V4-5` in `unpack_neon()`.
- Round 6 on the console: 13.5 to 17.8 fps in 30 s race windows, limit `cpu:game`, with the sampling profiler on. The
  profiler itself took about 2.4 ms of each 3.9 ms round; it now samples every 20 ms. Speed without it: not measured.
- Dark solid squares beside the rider on the console: dust is made in the 64x64 buffers of finding 096, whose alpha is
  their green, moved there through a 16-bit view. `gl_render.c` did not draw that conversion, so the cloud had no shape.
  `shuffle()` now does it with two copies. In Vita3K the buffer's alpha was empty before and holds the four puffs after;
  the squares themselves were never seen there, so the console has to confirm it.
- Sound out of step: the console's log says `game x0.45-x0.54, sound x0.45-x0.54`. A step is at most two fields, so
  below 30 fps the game runs slow, and the sound was slowed with it. `DHD_SOUND_WALL=1` (the Vita's default) keeps the
  sound in real time, with a 130 ms cushion for its bursts; the game stays slow until it reaches 30 fps. Not heard on
  the console yet.
- About 18 % of the game thread's running samples were in what looks like the system's memcpy (inferred from return
  addresses), feeding the graphics ring. `copy_words` (`graphics_queue.c`) copies with NEON and prefetch; gain not measured.
- The same package without the profiler, on the console: 16.6 to 21.2 fps in 30 s race windows (26.1 in the best),
  game thread 45 to 53 ms of CPU a picture, limit `cpu:game`; sound at x0.98 to x1.00 of real time; the dust has its
  cloud shape. Windows still have single pictures of 220 to 530 ms: cause not looked at yet.
- Recompiled code around calls: each call wrote back and read again every register of the caller (about 35). A C
  function cannot change them, and recompiled code keeps the callee-saved ones (`recomp.py` `kept_registers` reads
  that from its assembly), so on the Vita they stay in the locals (`RC_RELOAD_KEPT`). `$s0` stays the known scratchpad
  address in func_0021B8A8 and func_0021CC44, whose accesses then need no I/O test or page lookup. Code size: 41973 to
  37765 bytes, 9782 to 7618, func_00213C08 25062 to 21236. Speed on the console: not measured yet.
- Blocks sent by address (`vita_block_steady`, `mesh_blocks.inc`): a VIF1 block that came the same from the same place
  eight times is no longer copied into the ring; the VU thread hashes the game's own memory. One that changed since is
  left out of that picture and copied from then on (0 to 1 in a 30 s race in Vita3K). More than half of a race's
  geometry words. `DHD_VITA_BY_ADDRESS=0` turns it off.
- That package on the console: 18.2 to 23.2 fps in 30 s race windows, game thread 39 to 48 ms of CPU a picture (45 to 53
  before, on other parts of the track: not the same route). All four cores are 73 to 100 % busy.
- Dark clouds beside the rider: fog was left out of everything blended that is no mesh. `draw()` now draws the colour
  times f and adds the fog's part under the same alpha in a further pass (`fog_blended`). Lighter in Vita3K; the
  console has to confirm it, and logs a `vita cloud:` line for a big dense one.
- Jagged edges: 2x multisampling (`DHD_VITA_MSAA`, commit dcc80686) is gone again. On the console the same menus fell from 30
  to 21 fps (`gl draw` 3 to 28 ms, graphics memory 105 to 133 MiB). In a race the memory was full (150 of 153 MiB) and
  pictures took over a second each: 2.3 fps. In that run the game thread took 36 ms in the windows before the
  stalls; 44 to 65 ms in the previous run's (another part of the track, so no clean comparison).
- Tiny far objects: `host_vu0_run` calls a scene node outside when its sphere is under `DHD_VITA_TINY` pixels of radius
  (6; `leave_out_tiny`), so no thread sees its geometry. In Vita3K, the same race: 6 saves 2 % of the draws and 1 % of
  the geometry words, 16 saves 9 % and 6 % but seems to lose far riders. Most of the picture is big things: two thirds of the
  nodes in view are over 50 pixels. Not timed on the console yet.
- One console session froze in a race: the render thread stopped first, inside a draw, then all but the game thread
  slept. Cause unknown.
- Less code for the recompiled functions: `recomp.py` stores only the registers changed since the last flush, keeps the
  saved ones over calls through a pointer, and carries constants over labels; `arm_pass.cpp` looks an object's address up
  once for all its fields and keeps `ps2`'s and the scratchpad's in registers. ARM text of the recompiled functions
  1,041,871 to 640,873 bytes (`func_0021B8A8` 37,765 to 25,181). Speed on the console: not measured yet.
- `arm_pass.cpp` told LLVM that a load through a variable index (`ps2.vf[reg]`, `ps2asm.c`) never is one of `ps2`, so it
  could pass a store of it. That was wrong before too: 6 words of VU0 memory differed from a build without the claim,
  and with the smaller code a pair of points in a race moved by 0.04 (field 577). Now such an access makes no claim (`may_be_ps2`).
- State trace in Vita3K, 4200 fields: menus, the fly-by, the countdown and 25 s of riding (GO is at field 2707; the
  first 1500 fields alone are no riding). The new build against the old one with `ps2asm.c` built without the claim: VU0
  memory, GS packets, registers and memory, sound, scratchpad and hardware registers are the same in every field. RAM
  differs in 3 words in the field dumped (4200), of a stack no longer in use. The console reads a `DHD_RACE_PAD` of the
  first 20 presses, not the recipe's whole list.
- Textures do not look like what holds the frame rate back: the GS packets of one riding field name 8-bit and 4-bit ones,
  mostly 64 x 64 and 64 x 32, and ask for no smaller levels (MXL 0). The countdown's black 3, 2, 1 look like the HUD's LCD digits.
- `build_vita.py` took the first `build/host64-*` by name, an old one if there was one; now the newest.
- Single-pass fog on non-mesh draws: `scene_v.cg` now carries per-vertex fog in `texcoord.z` (`vFog : TEXCOORD1`) and
  `scene_f.cg` applies `lerp(fogColor.rgb, saturate(c.rgb), vFog)` directly, removing `fog_blended`, `mesh_fog()`,
  `WPOS`, and all extra fog passes in `gl_render.c`. `host_vita.c` also logs per-thread real CPU time (`runClocks`
  via `sceKernelGetThreadInfo`, `vita cpu:`). Enlarging vitaGL's GXM rings (+5.4 MiB) was tried and reverted: it
  pushed graphics memory to 152 of 153 MiB mid-race and doubled `gl draw` from 18 to 35+ ms. Without the ring bump,
  and with `DHD_VITA_ZLOAD=0` removed from `vita.txt` (which had been hiding Z occlusion on the dust clouds): median
  race at 444 MHz (`DHD_SCALE=1.5`) rose from 19.4 to 22.4 fps (peaks 27.3), `gl draw` dropped from 23.1 to 19.1 ms,
  `GL` stayed at 121 of 153 MiB, and the blocking cloud disappeared. `vita cpu:` showed real per-picture CPU medians
  of `game` 37.5 ms (c0), `vu` 31.4 ms (c1), `native` 22.7 ms (c2), `gs` 22.3 ms (c2/c3), and `sound` 19.2 ms (c2/c3) —
  proving sound mixing is real CPU load saturating cores 2 and 3, not scheduler wait.
- Sound mixer & contiguous `MODULE` optimization (`port/hle/sound.c`, `port/hle/sound_reverb.h`, `port/vita/arm_pass.cpp`):
  replaced the 40-tap SIMDe reverb FIR with a bit-exact 10-multiply symmetric scalar `reverb_fir_even()`, exploited the
  alternating-zero upsample parity invariant so one channel per step reduces to a single multiply, dropped per-200-sample
  reverb state `memcpy`s, kept cold ADPCM/ADSR helpers out-of-line (`SND_NOINLINE`) while keeping `mix_block`/`reverb_block`
  inline for native stack allocas, added a held-sustain fast path, replaced per-block 64-bit modulo with incremental `mod800`,
  and added `module_host()` in `arm_pass.cpp` so contiguous `[0x70000000, 0x78000000)` accesses load `vita_pages[0x1C0]`
  once instead of dynamic `lsr #22` lookups. `w2c_core_render` shrank 13.8 -> 9.9 KiB (0 `vmov.32`, 0 `lsr #22` in
  `reverb_block`, `smull` 29 -> 14); verified bit-exact by `test_sound` (native & `PS2_VITA_ARM`) and `test_arm_pass.py`.
  On retail PS Vita at 444 MHz (`DHD_SCALE=1.5`, 81 race samples, >3M draws across two tracks, `error 0`, `0 without room`,
  GL max 128/153 MiB): real-time sound CPU load dropped 26 % (43.5 % -> 32.0 % of one core; 14.5 -> 10.7 ms normalized to
  30 fps; start gate 8.7-9.1 -> 6.7-7.4 ms). The two-track run also exposed two separate stalls queued for the next fix:
  `gl_render.c:timing()`'s double `mallinfo()`/`vglMemFree(VGL_MEM_ALL)` calls grew past 3 s on the second track and
  self-retriggered every frame (0.3 fps) because `since` stored entry time, and `sceGsExecStoreImage` still drains VU+GS
  synchronously on Vita (`host_fault_guard_here() == 0`) for the lens flare Z probe (`+10-17 ms` pipeline bubbles).
- Where the frame rate stands before the build below (console log of 2026-12-26, 107 race windows, 444 and 500 MHz): median 18.1 fps; CPU
  a picture `game` 43.8 ms, `vu` 40.6, `gs` 27.7, `native` 25.7, `sound` 16.1, 159 ms in all. 30 fps gives each thread 33.3 ms and
  the four cores 133 ms; 60 fps gives 16.7 and 67. The threads run side by side, so `game` and `vu` set the rate: a renderer on
  sceGxm instead of vitaGL lowers `native` alone and was not started. Left4Dead2Vita (GPL-3.0-or-later, no code taken) measured 2 to 4 us
  of vitaGL a draw on a PS Vita; ours takes about 45 us a draw, so most of that is not proven to be vitaGL's.
- Host units compile with GCC LTO (`DHD_VITA_LTO=0` turns it off); GCC's own profile use breaks with it and is gone.
- The core's units were compiled one by one, without a word on what runs. Now `build_arm.py` uses clang's profile
  (`port/vita/core.profdata`) and optimises the 416 units the race calls most as one (`merge`). To make the profile: build with
  `DHD_VITA_PGO=generate`, race (`pgo.inc` writes `pgo.counts` every 10 s), then `pgo_profile.py GAME.ELF PGO.COUNTS... OUT`.
  The profile is not in the repository (5.6 MB, `check_tree.py`): a build without it is unprofiled.
  Trained in Vita3K on two tracks. State trace: 4200 of 4200 fields as without it. Speed on the console: not measured yet.
- The units the graphics threads spend their time in (`HOT_HOST` in `build_vita.py`) go through clang the same way.
- The HUD waits in `gl_render.c` (`HudDraw`) and is drawn on the screen itself, 960 x 544, after the softened scene: it was drawn
  at 768 x 672 and stretched, which broke thin strokes and lost a line of the bike computer. No scene more than before. The sharp
  font (`font_sharp.c`), made and never drawn on the Vita, is drawn now, at twice its size. Seen in Vita3K; not yet on the console.
  State trace of all this: 4200 fields, the same but for VU1's memory and registers in 4 of them (2319, 2320, 2326, 2377; the same
  4 in two runs), where the game's memory, the CPU, the sound and the GS packets are the same. Which word differs was not looked for.
- Smaller texture levels (`mipmaps.inc`, `test_mipmaps.c`): the scene's indexed textures had none, so the ground, rocks and trees
  glittered. All levels share the picture's palette; colours in between take its unused entries. The picture itself stays exact,
  which DXT would not give; it costs at most a third more memory. Two levels mixed, 1.5 levels sharper (`DHD_VITA_MIP_BIAS=-12`): with
  no bias the ground was a smear. Vita3K ignores the texture's bias, so the value was chosen there with `tex2Dbias` in test
  shaders; the console has not shown it yet. `DHD_VITA_MIPS=0` turns them off.
- `smooth_f.cg` makes the parts without an edge clearer, from the pixels it read already.
- `DHD_VITA_HOLD=n` keeps the n-th picture on the screen: the same scene drawn by two settings.
- `feed_words` hands its packets over 2 KB at a time, at a marker or before a wait, not one by one with two barriers each.
- Long songs keep their start and a window of 384 KB in memory: a song of 1.5 MB found no memory on the console and was silent.
- `timing()` no longer walks the heap (`DHD_VITA_MEM_STATS=1` does,
  and only then are the log's MiB real), and the lens flare's Z probe answers 0 without waiting for the VU and GS threads.
  State trace in Vita3K, 4200 fields with riding: every column the same as the build of 2026-12-25 (a trace keeps the old Z probe path).
  A race without a trace runs there too. Speed on the console: not measured yet.
- That build (LTO, no Z probe wait) on the console, 500 MHz: 22.4 fps median in a race; with a like number of draws at 500 MHz 17.6 became
  20.6. LTO itself changed the cycles a picture of no thread that sets the rate. A second race with the profiler on: 24.5 fps median,
  slowest thread 36.6 ms (median). The game thread has no single big function: `func_0021B8A8` 9.1 %, VU0 programs 14 %, `func_00213C08` 4.4 %.
- `block_hash` was 10.7 % of the VU thread: it read all of the blocks sent by address, 800 KB a picture, to find them unchanged.
  `block_source.inc` now compares a quarter of each in turn (`test_blocks.c`: a changed word is seen within four looks), and the
  record's VIF codes every time. State trace, 4200 fields: the same. Speed on the console: not measured yet.
- Jagged edges: the picture is 768 x 672 (`DHD_SCALE=1.5`) stretched to 960 x 544. `smooth_f.cg`, on the last copy to the screen,
  softens edges in the way of FXAA (`DHD_VITA_SMOOTH=0`: off). Three versions: on the whole picture it was free on the console (`gl draw`
  19.3 ms, as before) but broke up the letters. Softening the target before the HUD was drawn (commit 1450fb3f) kept them, but took the
  render thread from 21.8 to 34.3 ms, and the console froze in a race after 2,520 pictures, no error in the log: vitaGL makes a target this
  big for one scene a picture, and this drew three; that it caused the freeze is likely, not proven. Now the HUD's draws mark their
  pixels in the target's alpha (`hud_draw`) and the last copy leaves those as they are: no further scene. Not on the console yet.
  Mount & Blade: Warband Vita (looked at, no code taken) has no anti-aliasing either: it draws at the screen's own 960 x 544.
- Pictures of 0.5 to 1.3 s in a race: the profile has the game thread in one long `read`. `sound.c` read each song whole as it began.
  It now reads 96 KB, and the rest as it plays (`streams_fill`); `test_sound.c`: the same samples as the file read whole. State
  trace: 4200 fields the same. That it ends the stalls is not confirmed on the console yet.
- Shorter ways through the code (2026-12-26), none measured on the console yet:
  - `host_vu0_run` keeps, for each address, the VU0 program that `ps2_vu0_run` would choose, and calls it (`DHD_VU0_DIRECT` set: the old way).
  - `recomp.py` `AHEAD`: the scene walk (`func_0021B8A8`) asks for the next node before it tests this one. The profile has its
    samples at the first load of a node.
  - `vif_words` does an UNPACK with all its data at hand without `command()`; `block_feed` rests a place whose block is another one
    each time, some 85 % of the words hashed in vain (counted in Vita3K).
  - `mix_block` renders a steady voice or stream to the end of its decoded block in one loop (`test_sound.c` `test_runs`: the same samples).
  - `getenv` keeps its answers (`host_vita.c`): it was close to 1 % of the game thread in a race.
  - Not done: joining draws. Of 466 neighbours in a race picture 14 have the same state; most change texture or object.
  - `PS2_VU0_FINITE_ACC`: the VU0 programs no longer clamp an accumulator they have just made (Vita only).
- The VU0 programs can be timed without the console: the build's own ARM code run in Unicorn on a race's memory dump, its instructions
  then timed by `llvm-mca -mcpu=cortex-a9` (no cache misses counted). Cycles a call, before the direct way, with it, and without that clamp:
  0x0 264, 237, 225; 0x5E8 525, 506, 349; 0x2E0 608, 559, 473; 0x8D0 881, 839, 733; 0xBD0 260, 179, 151. The registers and memory
  left are the same in the ten programs of the scene walk.
- The sun's flare showed through mountains: its Z probe was always answered 0, "nothing before it". Now `vita_depth_answer`
  (`gl_render.c`) reads the Z buffer that the GPU stored last, a picture or two old, and waits for nobody. The widest Z buffer at the
  probe's page is the scene's: one of 64 x 64 starts there too. With every probe answered "covered" (`DHD_VITA_SUN=2`) the flare goes.
  Vita3K does not show the CPU the GPU's depth, so whether the real answer is right is for the console to say (`vita sun:` lines in the log).
  An earlier note here said that "covered" did not help: that test ran a build without the change (next point).
- `build_arm.py` built the core's ARM units anew only when `dhd_core.wasm`, `ps2asm*` or `recomp.h` changed. A change under
  `PS2_VITA_ARM` in any other file leaves the wasm as it was, and was left out without a word. All of the port's sources count now.
- Those, traced over 4200 fields against the build before: the game's memory, the CPU, the sound column, the GS registers and its memory are
  the same. With `DHD_VITA_BLOCKS=0` every column is the same (900 fields). With blocks on, VU1's memory differs (it is owed), and so do
  the GS packets of a few menu fields: 588 and 591 with either build, 589 and 597 with the new one. There one or two words of a vertex
  differ (at 597 the bit that leaves a triangle out). None does in the race. A real fault of the block reuse, older than this; cause unknown.
- A unit that clang refused was left out by `build_arm.py` without a word and ran from the core instead: a missing semicolon did that to
  the scene walk, and only the trace showed it (one bit of an FPU register). It stops the build now.
- The Vita plays alone (the owner, 2026-12-26): `net.c` offers no rooms there, so the main menu has no ONLINE row, and MULTI-PLAYER
  is grey and skipped (`port_main_multiplayer_off`). Seen in Vita3K.
- VU0 by hand (`port/vita/vu0_neon.inc`): the two programs called most, 0x0 (about 1000 a picture) and 0x7B8 (about 1200), and a short way
  in for the programs that touch registers only. Simulated cycles 212 to 123, 99 to 48, and 75 to 51 for 0x808: about 0.35 ms of a picture
  at 500 MHz, not measured on the console. Registers the same over 980 random runs (denormals and -0 among them, no infinities); the race
  the same, 4201 fields.
- The core's vector instructions (`ps2a_`, `ps2x_`, `aot_run_`) are 14.6 % of the game thread over 219 functions, none above 1.2 %.
  `vu_arith` clamps its operands and no longer its result too: 4 % less code there, the race the same, 4201 fields.
- Leaving out more small objects (`DHD_VITA_TINY`, 6 now) does not pay: 14 leaves out 35 of 650 nodes and with them the clock's colon and
  the map's marker; 24 leaves out 80, and the clock, the score and a cable car's pulley go. The HUD's parts are nodes of the same walk.
- Six UNPACKs in ten that reach `vif_words` in a race bring one to four vectors (about 3400 a picture): `unpack_small` stores them without
  the general way. Simulated: 76 to 39 cycles for one V4-32 vector, 85 to 50 for two masked bytes, about 0.25 ms of the VU thread at 500
  MHz, not measured on the console. `test_unpack.c` compares it with the rules; the race the same, 4201 fields.
- Dropped, measured first: leaving out whole groups of nodes. The game does it already (a group node out of view skips its children).
- `host_wait_wall` on the game thread is 0.7 % of the race; the 8.5 % of the whole console profile is menus and loading.
- Two more by hand: 0x5E8 (an object's axes by four matrices) 329 to 252 cycles, 0x2E0 (a box against the view) 477 to 398, simulated.
  The CPU's state is the same after 60 random runs of each.
- Blocks sent by address: an eighth of each is compared a look, not a quarter. A change of a few words may show up to seven turns late.
- On the console (2026-12-26, 500 MHz, race medians): with the mipmaps, the sharper `smooth_f`, the profile-guided build and the work above
  19.5 fps, against 22.5 of the build before all that. CPU a picture at like places of the race: `game` the same (28-35 ms), `vu` some
  10 % less, `native` 21 to 45 ms. Making the smaller levels took 4.3 ms a texture, up to 10 ms a picture. The mipmaps are off by
  default again and `smooth_f` is the one of 1450fb3f; which of the two cost the most is not known.
  Tried there too, and taken back: helper threads kept off the first two cores. Those cores were no freer for it.
- That build without mipmaps and with the old `smooth_f`, on the console: 22.6 fps, `native` 27 ms, no stall in the race. The flare's probe
  reads real depths there. The game's thread works 28 to 32 ms a picture in the first minute and waits some 9 ms more; the sound's cost goes
  from 8 to 23 ms a picture at times, and some of the drops to 17-19 fps come then.
- `mix_block` mixes four samples of a voice or a stream at once (`gaussian_four`), and its short way takes voices that end, moving envelopes
  and a voice block's last three samples too. `llvm-mca`: some 50 to 75 cycles a sample before, 20 to 34 now. The same samples as the long
  way (`test_sound.c` `test_run_envelopes`); the race the same, 4201 fields. The log says how long the game waits for the sound:
  every sound command waits for all the ticks asked for.
- On the console, over the same stretch of a race as the build before (25 samples each, one run each): the sound's worst cost 14.3 ms
  a picture instead of 23.9, its median 9.8 instead of 12.3; two samples under 20 fps instead of seven; the median fps the same
  (23.6 and 23.2). The game waited some 4 ms a picture for the sound there, 5 to 8 later, up to 16. The race's end, not reached
  before, runs at 14.5 to 16 fps with some 60 % more geometry.
- Taken back: `sif_poll` putting a sound command off while the sound's thread mixes. The console froze in a race with it, the log
  ending without a word; whether it was the cause is not known.
- The host's own code is no longer built with the profile taken in Vita3K: it put hot code of the console far away as cold.
- What is no mesh (particles, the HUD) goes to the GPU as it is (`flat_v.cg`, `flat_f.cg`; `DHD_VITA_FLAT=0`: `draw()` cuts and
  converts it on the CPU as before). In Vita3K the race picture differs in 0.02 % of its pixels; the state is the same, 4201 fields.
- A console race stopped for good at picture 2063, the log going on: `game` in `graphics_vblank`'s wait, `vu` and `gs` asleep on their
  empty queues' semaphores (`exit.log`'s `vita stall` lines and the profile's last samples). A worker slept with no time limit, and
  `SIGNALLED` kept anyone from signalling twice, so one lost signal was the end. A queue test that loses one signal in 50 hangs
  the old code and not the new: a worker looks again after 8 ms (`CONSUMER_NAP`), clears `SIGNALLED` and logs `a queue's wakeup was lost`.
  Why a signal was lost is not known; that run had `DHD_VITA_PROF=1`, which stops each thread 50 times a second.
- A race gets slower as it goes on (console, a whole race with `wake1`: 153 log lines). `vu` rose from about 40 to 76 ms a picture as the
  models "given up" went from 31 to 36. A model of more vertices than a pool holds comes in parts, and the last part's strips use entries that
  the part before left; `mesh_static_keep` took that for a form the shader does not have, and the pool was the VU's for the rest of the
  session. `mesh_reach` now allows them, with their words in the batch's key. Vita3K, same race: 16 given up became 2, trace of 4200 fields the
  same. `gs` follows the words that are never kept (correlation 0.92): the game sends up to 500 KB of textures a picture again, nearly all
  seen before. `write_ct32` and `native_page_hash` now prefetch.
  On the console (`pre1`, the same race): given up 36 became 10, no freeze, and the speed hardly changed: 13.5 fps in the slowest half minute
  (12.1 before). So the given-up models were not what makes `vu` slow there: it still took 65 to 76 ms with nothing built by the CPU.
  That stretch has twice the vertices of effects (water, dust), so `vita vu programs:` now logs what each VU1 program costs. Open.
- Textures that come again are not written again (`port/gs/known_uploads.inc`, `test_known.c`): 134 different ones made 15,000 uploads, up to 1.1 MB
  a picture on the console. The second time one comes its pages are kept; then an upload is a hash and a pointer a page, and GS memory is written
  only before something reads it. Vita3K: 498 KB known and 1 KB written a picture; trace of 4200 fields the same. Not on the console yet.
- That race ended in a freeze after picture 10073. Not the lost wakeup: `native` waited in the system (wait type 10, an event flag, not one of our
  semaphores) and the others waited for it. Probably the GPU did not finish; the cause is not known. The `vita stall:` line now says
  which command was being drawn (`vita_drawing_at`).
- That run's profile, race samples of `game`: recompiled code 51 %, waiting 10, the PS2's system calls 10, geometry into the queue 9, VU0 6.
  3 % was `sceIoRead`: a song's 32 KB pieces, some 70 times in the race, each stopping the game for the card. A thread of its own now
  reads the piece that follows (`vita_file_read`); in Vita3K 152 of 159 were ready and none differed (`DHD_VITA_READ_CHECK=1`). Files
  opened for reading go through `sceIoPread`, not the C library. `copy_words` also prefetches what it writes: half of its samples
  were at its stores. Neither measured on the console yet.
- Every VU1 program of the two overlays is compiled (`port/tools/vu1c.py` writes `vu1c.inc`, `port/vita/vu1c.h` is what it needs): one C
  function a start and loop, the pipelines (MAC and clip flags, Q, integer branches) worked out by the compiler and not while it runs. Constants
  are read from the program in memory, since the port changes some (widescreen). `DHD_VU1C=0`: the translated blocks as before.
  - Proof: `port/vita/test_vu1c.c` runs a program and `vu0_interp.c`'s interpreter from the same state and compares all memory, registers and
    kicks: 31 captures from races, each changed at random 20,000 times, no difference. In the game, `DHD_VU1C_CHECK=1` does the same.
  - Loop `0x011` (starts 1040 and 1CB0) is left to the old code: in one race with every loop forced onto the VU, at least 8 of some 260,000 batches
    differed by a word or two of memory. The unit test has not reproduced it. Open.
  - Simulated cycles (llvm-mca, cortex-a9), old to new: the setups 4550 to 890, B:1040 with loop 2C9 131,651 to 28,271, A:02D0 107,959 to 2,990,
    A:0E10 45,996 to 11,912. A:0020 and A:29C0 gain nothing.
- Loop 28E0 (trees) is drawn as a mesh too.
- The effects draw 70 % of their motes (`port_fx_density`). Cutting the puffs' rate as well left half of the dust, in pulses, and drawing the haze's
  textures every other pair of pictures did the same to it: the dust flickered on the console. Both are gone.
- Patched vertex and fragment programs are kept by what they were made from (the idea is Tenkaichi3Decomp-Vita's): none is searched for in a race.
- The console with these, one race of 117 log windows against one of 161 before (not the same track): fps median 21.2 to 25.5, the worst tenth 11.6 to
  21.6; `vu` 39.5 to 29.0 ms (its worst tenth 71.6 to 36.7), `gs` 26.9 to 25.0, `native` 18.2 to 14.0, `game` 38.3 to 36.1. `perf:` names the
  game's thread as the limit in 9 of 11 lines.
- The ground was gone for two or three pictures in that race (a phone's video, race time 3:59): the kept meshes' store was full then
  (`vita static:`'s "emptied") and was written over while the GPU still drew from it. It has two halves now, and the full one stays as it is.
- The scene walk (`func_0021B8A8`, the largest function of the game's thread: 15 % of its work in the console's profile) is written by hand with
  what only it calls, `func_0021CC44` and `func_0021D194` (`port/vita/scene_walk.c`, which `build_arm.py` compiles in place of the recompiled one;
  `DHD_ARM_OLD=func_0021B8A8` at build time: that one). 44,720 bytes of code became 9,204: registers of 32 bits, no hardware-register test at each access,
  the next child asked for while the one before is drawn. State trace: 4201 fields the same; the race picture is the same. Not timed on the console.
- What that profile's samples of `game` wait for, by the instruction they stand at: stores 20 %, loads 33 %, of which the table of
  guest pages (`vita_pages`) is only 4 %. `feed_words` stands at its stores for two thirds of its time.
- The two drawing queues are 1 MiB each on the Vita, not 8: the game wrote round 8 MiB, four times the console's L2, so each store went to memory. The
  game now waits for `vu` sooner when that falls behind. State trace: 4201 fields the same; the race picture is the same. Not timed on the console.
- How much of `game` still goes through wasm2c: 11,815 functions are compiled straight to ARM and 248 are not, which take 0.34 % of the profile's race
  samples. Recompiled MIPS code (`rc_`, the `aot_run`s) takes 31 %: `func_0021B8A8` 16 (by hand since), `func_00213C08` 5.6, `func_00220DA0` 2.2.
- By hand too, with the VU's arithmetic in locals (`port/vita/vec.h`) and not in the PS2's registers: a ball against a model's triangles
  (`func_00213C08`, `hit_mesh.c`), against one triangle (`func_00213658`, `hit_triangle.c`) and the track's nearest light sample (`func_00220DA0`,
  `light_at.c`). They took 9 % of `game`'s work in the console's profile. Their code: 41,098 bytes before, 6,692 now; the old one moved some 130
  instructions of registers at each triangle. State trace: 4201 fields the same; the race picture has no pixel changed. That race meets
  turned models too (`hit_mesh.c`'s matrix): 81,409 of 155,000 calls by picture 4,200, with 15,979 hits. Not timed on the console.
- The particles too: `func_0022B708` (a cloud's move, with `patches_fps.py`'s changes; `particles.c`) and `func_0022B028` (`particles_fade.c`). State
  trace: 4201 fields the same; the race picture is the same. Not timed on the console. In commit dd2fe5a8 the first was not in use: its call of
  `func_0022A168` had another signature, so the pass left it out and wasm2c's took its place without a word. `build_arm.py` now stops at that.
- `hot_functions.txt` is in the order of the console's profile by thread, the game's functions first: 24 % of `game`'s samples were in functions that the
  list did not have (`feed_words`, the VU0 programs).
- `gs`: a palette met before is known by 64 bits of its words, not by reading its words again (memcmp was 13 % of this thread, nearly all cache
  misses), and the copy of the kept meshes' indices is prefetched (`native_mesh`, 16 %). Not timed on the console.
- A mistake in the known textures (`known_uploads.inc`, since 87d1c906): two textures that differed only in the top bits of two words had one hash,
  so one could be drawn in the other's place. `test_known.c` has such textures now: 970 wrong with the old hash, 0 with the new one. Nobody has
  seen it in the game.
- The animation curves by hand: `func_002628A0` (`curve_smooth.c`) and `func_002627A0` (`curve_even.c`), 3,368 -> 1,092 bytes. With them every
  recompiled function that had more than 0.5 % of `game`'s samples is written by hand. `gs` also prefetches its next packet (`gs_consume`). State
  trace: 4201 fields the same. Not timed on the console.
- `vu`: a block sent by address whose eighths have all been seen the same is compared one picture in four (`BLOCK_REST`), and the check of its
  programs is prefetched: the two were 7 % of this thread. A change of a few words may now show a second late; the console's race had one change
  in all. `test_blocks.c` finds every change within 32 looks. Not timed on the console.
- `kernel.c`: a thread switch looked at all 256 thread places twice, a cache miss each (0.8 % of `game`); now only at those ever used. `vu` prefetches a kept
  block's next batch. State trace: 4201 fields the same. Not timed on the console.
- Memory: 80 of the renderer's 432 busy samples in the console's race were in `sceKernelAllocMemBlock`, all in 35 s after the race begins (1.6 s of them):
  vitaGL asks the system for a block (`vgl_memalign`, phycont) for each piece its pools have no room for. The start log says why they have none:
  of the RAM pool's 31 MiB some 0.8 are left after the picture buffers, and the system refused the 12 MiB and 3.75 MiB ones too, which went to
  VRAM. Not known: which pieces found VRAM full as well. A refusal is now remembered for a second (`__wrap_vgl_memalign`), and the `vita memory:`
  line counts them and names the caller. Vita3K has another memory and never gets there, so this is not tested where it matters.
- The `gs` time of `vita time:` counted its wait for the renderer to take a picture: 10 ms more than its CPU time in the last console race, and some
  `vita limit:` lines blamed it for that. It is left out now and printed in `vita cpu:`.
- The course's textures go by address. In the console's slowest stretches the game sent 700 to 1,060 KB of known textures a picture; the game's
  thread copied them, the VU's copied them again and the GS's read them all for their hash. In Vita3K they are packets of 8,218 words (registers and
  one 128x64 image) and none ever changed at its address. One that came the same eight times is now an address and a hash
  (`texture_feed` in `mesh_blocks.inc`, `gs_known_key` in `known_uploads.inc`); the VU thread compares an eighth of it each time, so another
  texture in its place is seen at once and is copied again until it is steady. A place not used for 600 pictures is given to another block:
  they were never freed, so a second race had fewer. In Vita3K up to 697 of some 920 KB a picture go this way (`KB by address`). State trace:
  4,201 fields the same; pictures at fields 2,260, 2,280 and 3,420 the same but for a few pixels, as two runs of one version. Not timed on the console.
- A race enters the kernel some 480 times a picture (counted in Vita3K; nearly all are the scene walk's `FlushCache` calls), and each took and
  gave back a mutex to look for posted callbacks and swapped an atomic for a dump asked for. Both look first now. Under 1 % of the game's
  thread in the profile. State trace: 4201 fields the same, the race picture is the same. Not timed on the console.
- Tried and left out: the game's inline assembly (7 % of `game`'s samples, `ps2a_` and `aot_run_`) as C in the functions it is in. 1,701 of 2,199
  statements translate, 294 of them checked bit for bit against `ps2asm.c`, and the code is 113 KB smaller, but the race picture at 3,420 is another
  one, the same each time (the rider at 35 mph, not 39). Not explained. The state trace said 4201 fields the same all the while, its `cpu` column
  too, although those statements no longer write the PS2's registers: until that is understood, a change of the game's code needs the race picture
  as well as the trace. The changes above had both.
- The console with the night's work (27 December 2026, code of 585a0d1e, 444 MHz, two sessions, 59 race windows of the log against
  108 of the build before; the tracks may differ): fps median 25.4 to 29.0, the slowest tenth 21.6 to 25.1, the lowest 19.3 to 21.8,
  windows at 28 fps or more 30 % to 72 %. CPU ms a picture: game 36.3 to 29.7, vu 29.8 to 25.6, gs 25.9 to 21.2, native 14.3 to 15.8,
  sound the same. No stall, no refused memory. With 950 scene nodes or more in view (4 windows against 6) nothing was gained: 22.8 fps
  against 23.1, game 34.9 ms, vu 36.0.
- Release 0.1.0 is that code. The Vita port's version is `VERSION` in `build_vita.py`, apart from the PC port's.
- Release 0.1.1 (28 December 2026): plain draws go to sceGxm directly, a governor takes far detail away near 33 ms a picture, and the
  frame rate is held at 30. On the console, five race windows of one session: 29.4 to 29.8 fps, 1.1 to 2.2 % of the pictures over 40 ms, the worst
  82 to 126 ms. L and R are L2 and R2, the rear panel's quarters L1, R1, L3 and R3; OPTIONS > CONTROLS and How to Play open a guide drawn by
  `port/vita/guide/draw.py`. In menus the game keeps one press a pad (`00220640.c`), so a finger resting on the panel would silence every
  button: the panel counts only while riding, and a finger for 2 s at most. Seen in Vita3K; the panel itself is not confirmed on the console.
- The renderer without vitaGL (28 December 2026, the owner's order). `gl_render.c` is now `gxm_render.c` (the picture), `gxm.inc` (sceGxm's start,
  scenes, fences, draws, the screen) and `gpu_memory.inc` (memory). vitaGL's source was read for the order of its start; no code of it was taken.
  - Memory: all of CDRAM, the contiguous memory and the main memory but 32 MiB are taken once, as three pools; a block is found through
    lists by size, in a time that does not grow with their number, and the system is not asked again in a race. What the GPU may still
    read is given back when its scene is drawn: each scene writes its number (a notification) when it ends. `test_gpu_memory.c`.
  - Textures go straight from the palette and bytes to the GPU's memory at their first draw, without a copy between. When memory is full, those not
    drawn for longest leave it and come back at their next draw (`textures_evict`).
  - Draws: only what changed is set, uniforms included, and a draw that goes on where the last one stopped joins it. With the console's way of the
    vertices, forced in Vita3K, that joins 13 to 35 of 230 to 510 draws a picture (5 to 8 %): the GS thread already groups most.
  - Shaders: the packaged GXPs, and one fragment program a blend and mask, made once (`blended`). Nothing compiles on the console.
  - A Z surface has one buffer, not one for each colour surface drawn with it plus one a colour surface. The picture's buffers wait for the GPU before
    they are written again, which vitaGL's way never checked.
  - Gone: the way that worked out vertices on the CPU (`gather` and the rest, `DHD_VITA_FLAT=0`), `DHD_VITA_GL_TIMERS`, five of the linker's `--wrap`s,
    and the vitaGL test programs `smoke.c` and `viewer.c` with `build_app.sh`.
  - Checked in Vita3K against 0.1.1: the race pictures at 3,420 and 2,260 differ only as two runs of one version do, the state trace has 4,201 fields the
    same, and with 60 MiB in place of 231 some 2,100 textures went out and came back with the same picture. Its first run on the console is below. The log's new line is `vita gxm:`.
- Sharper textures from near (28 December 2026, the owner's order: HD, 30 fps, and not at the CPU's cost). `mesh_hd_f.cg` is all of it: for
  the scene's opaque, filtered meshes the GPU makes the texture's edges steeper without passing the texels around, and gives a repeated texture
  (ground, rock, snow) a finer grain out of itself. No texture is changed, sent or kept for it; the CPU sets one uniform more. It reads the
  texture 5 times a pixel, not once: the cost is the GPU's.
  - `hd_for_load` puts the plain shader back for 10 s, then twice as long each time, when a picture takes over 35 ms and the GPU is still at the
    one before it (`gpu_late`); a late CPU does not count. It acts after 16 slow pictures, so it shortens a dip and does not prevent it.
    `DHD_VITA_HD`: 0 never (the default since the console's figures below), 1 always, 2 as said.
  - The scale without a `vita.txt` is 1.5 now (it was 1), what the console was measured at. 2 has 78 % more pixels and looked nearly the same in Vita3K.
  - Seen in Vita3K: snow and rock clearer, the rider nearly the same.
  - The first build on the console: menus 26 to 27 fps, the race mostly 30 with windows of 25 to 28, but objects missing in both (next line), so
    these are not the figures of a whole picture. The shader read the texture 8 times then and was taken away three times, off for most of the race.
- Objects missing on the console, not in Vita3K: `sceGxmDraw` said 805b0011 (uniform buffer not reserved). What
  `sceGxmReserveVertexDefaultUniformBuffer` gives was kept from one draw to the next, which the console refuses. The uniforms have memory of
  their own now (`uniforms` in `gxm.inc`), its address set before every draw, and the `vita gxm:` line counts the calls refused, which
  Vita3K may not show. **The build with this has not run on the console yet.**
- Larger textures, made on the computer (28 December 2026). `DHD_TEXTURE_DUMP=folder` writes the textures a run draws; `port/vita/make_textures.py`
  enlarges them 2 or 4 times with Real-ESRGAN (its model is BSD-3-Clause; not in the repository), keeps the original's colours and writes `.p8` files:
  256 colours and the smaller levels ready, so the console only copies them. They go in the texture pack's folder (`texpack.c`) and come from
  the player's own disc: never in the repository or the package. 252 textures (the menus and one course) are 46 MB, from 8.
  - `smooth_f.cg` also sharpens the inside of surfaces, from the reads it already had. It added contrast and colour at first: too
    saturated on the console (the owner), so gone. Vita3K ignores the levels' bias, so its pictures were compared with the bias in the shaders.
- The picture went blurred with the speed power-up (the owner, on the console). Its ring reads the picture it is drawn on, and `hud_settle` then
  took the softened edges and the HUD at the screen's own size away for as long as the ring was there. Now only when a HUD already waits. The
  recorded race never takes the power-up; the game's own code for it (117: Codes, then Adrenaline Boost) shows it at field 2,078. The slowdown with
  it was the GPU's: the ring read a copy made halfway through the picture, and the wait for the GPU went from 0.2 to 5 to 9 ms a picture in most windows
  with rings. It reads the picture on the screen now, one older. `vita time:` gives the slowest picture and the rings.
- The console with the whole picture (28 December 2026, `hd6`): the race at 29.5 to 30.3 fps in most windows, 2.5 to 2.8 % of its pictures over 40 ms; no
  call refused; the game's clock at 0.984 of real time. Each try of the HD shader cost a window at 28.7 to 29.5 fps, so `DHD_VITA_HD` is 0 now.
  The game's thread takes some 28 of the 33 ms. **The build with the older picture in the ring and without the colour has not run on the console yet.**
- Even pictures: the game's 30 a second knew nothing of the screen's refreshes, so a picture could stay for three and the next for one. `screen_show`
  keeps each for two, unless the next waits already, and the period is two refreshes of 59.94 Hz. `vita screen:` in the log counts how long pictures
  stayed. In Vita3K's menus none stayed for one. On the console, in one session's races: 4,448 of 4,822 pictures stayed two, 2 stayed one, 372
  three or more. The pad's answer may come up to a refresh later.
- The logo's three textures are left as the game has them: made larger, a thin line showed where they meet.
- Loading, from the console's log: of 86 ms a picture the game's thread computes 68 and waits 19, so reading can win no more than those. A
  course comes in chains of up to 58 pieces, mostly 128 KB, each unpacked before the next is asked for. The thread that read songs ahead
  (`file_read`) reads these ahead too, and single sectors (195 of 813 reads) come from a 32 KB window. In Vita3K 256 of 283 pieces were ready
  and none wrong (`DHD_VITA_READ_CHECK=1`). `vita disc:` in the log has all reads, the wait a picture and the longest. The idea is from
  PS2RC-Vita (its licence is not GPL: no code taken); the game's calls and their order are as before. On the console
  555 of 589 pieces were ready and none wrong; the load's length was not compared.
- `order.ld` goes on after `hot_functions.txt` with all the profile's races ran, the most called first: the 1,340 functions with 100 calls or
  more that were not listed went from 267 pages of 4 KiB to 141. The profile already makes the rarely run code small. Not timed on the console.
- `DHD_VITA_ANISO=2` or `3`: the chip's anisotropic filter for textures with smaller levels, off by default (textures
  not from the pack have those only with `DHD_VITA_MIPS=2`). Known from Melee HD
  (github.com/CBOC-Vita-Lab/melee-hd, GPL-3.0), which calls it free on the console at 960x544. Not looked at there with this game.
- The larger textures ran on the console once, on one course: the player found them worse and they were taken off it.
- Hills and rocks were missing in races on the console: under load `vita_detail` (up to 9, a third of the distance; median 5.4 in one log) let every
  object under 400 pixels of radius go past its last detail. In Vita3K at 9, one race picture: 207 draws instead of 405 and 5.91 % of the pixels off.
  It chose the player's own rider too: on the console the rider turned thin and fat as the value rose and fell (1.80 to 7.63 in one log line), and
  Vita3K at 9 shows the thin one at field 3,100.
  With the objects kept in their farthest detail it was 406 draws, so nothing was won: the load governor is gone (`detail_for_load`,
  `DHD_VITA_DETAIL`, `DHD_VITA_LOAD`, `DHD_VITA_BIG`), and each object's detail is the game's own choice. The figures measured with it (29 to
  30 fps in a race) are not this version's. **Not timed on the console.**
- `check.py quick` builds the wasm core again, and the Vita's build then mixes it with the C of the one before: a game that stops at its disc image. Run
  `build_wasm.py`, `build_host64.py` and `build_vita.py` in that order after it.
- One of five menu runs in Vita3K with the pack ended inside the emulator while two threads opened files; the four others did not. Cause not proven.
- `test_runtime.py`'s `ps2asm` test exits 1 on this Mac, at commit 8b23ff89 as well as with Round 6. Cause unknown.
- `check.py quick` needs `llvm-nm` and `wasm-ld` in the PATH.
- Release 0.1.2 (29 December 2026): sceGxm renderer without vitaGL, full game detail restored (no load governor), even 30 fps
  pacing, disc read-ahead, doubled static mesh pool (24 MiB vertices, 4 MiB indices, 2,048 skins; 0 mid-race empties, 89-91 of
  156 MiB GPU used), and four profile-backed speedups (`prof.bin` on console): `load_clut` skips its 1 KiB `memcmp` when GS
  VRAM `page_writes` are unchanged, `native_mesh` uses inline NEON 16-byte compares and XYZ early-reject, `scene_walk.c` calls
  `host_vu0_run` directly without `ps2_vcallms`, and `view_send` builds palettes/rows in cached RAM before burst-copying to
  uncached CDRAM. Pinning `gs` to Core 3 alone (`CORE_FOURTH`) was tried and reverted: OS work on Core 3 preempted `gs` by
  10-12 ms/picture while Core 2 sat at 71 %. On the console (`hd15`): `gs` dropped ~2 ms/picture (0 `gs`-bound windows, down
  from 16), `game` dropped ~1.1-1.2 ms/picture, 30 s race stretches reached 28.7-29.4 fps (30.1 fps median, 2.5 % over 40 ms,
  max 98.2 ms). All 4,200 trace fields match in Vita3K.
- Release 0.1.3 (31 December 2026): the direct nodes, no 30 fps limit, songs and texture decoding off the game's way, the scenery walk on the other
  core, and the game thread's functions by hand. The console's figures (34 fps median) are those of the builds before the last of these;
  the release itself has only run in Vita3K.
- Release 0.1.4 (1 January 2027): 30 pictures a second again. The console's figures are those of the build before it, the same but for the version: in six half minutes of
  racing 29.7 to 30.0 fps, 99 % of the pictures on the screen for two refreshes, the slowest 107 ms, `game` 24.7 ms in the middle.

- Direct nodes (31 December 2026, the owner's order: the engine draws without the PS2's format, piece by piece). An unlit node of the scenery goes
  from `scene_walk.c` (`mesh_direct`) into the queue as its mesh, matrix, colour and textures; `port/vita/draw_node.inc` draws it from the kept
  meshes, one GS item for each texture. No VIF packet, no VU1 program. For the packets around it the node is one that was culled, so VU1's memory
  and registers stay right. A mesh not kept yet, one with a pose or light, or one with an upload before it goes as a packet, as before.
  In Vita3K, race picture 3,420: 121 nodes a picture direct, 106 blocks left as packets instead of 227. With and without
  (`DHD_VITA_DIRECT=0`) that picture, 2,260 and 3,000 are the same in every pixel. `vita direct:` in the log counts them. **Not timed on the console.**
- All of the scenery, the riders and the bikes since then (31 December 2026), each step compared in Vita3K with the same picture drawn from packets:
  - Nodes with GS registers of their own (the blend and tests that they set for those after them too): the record brings them, sent whether the node is seen or not.
  - Lit and turned nodes (1110, 13A0, 1510) bring their eight quads of light; the riders bring their bones too, and their parts go one behind another in one item.
  - See-through nodes keep their place: the record waits in the sorted list behind a CALL tag marked `NODE_TAG`, by which `graphics_feed` knows it.
  - Trees (28E0; 2748 when near, all in view and of one colour: raw colour, constant fog) and sprites that face the camera (2CE0, 2BC0): kept as quads whose
    corners the vertex shader moves in clip space (`GS_MESH_LEAN`, `shift.z`). A sprite's texture coordinates are texels (FST), kept as parts of
    its texture, whose size is kept with it (`MeshStatic.size`).
  - A kept block may come again after another setup than the one it was kept with: 2738 leaves VI13 at 0x4E9, which was no native loop, and the VU
    then ran a batch whose memory had never been filled and did not end (field 1,143, only with `DHD_VITA_DIRECT=0`). `block_loop` asks now.
  - Meshes are looked at every time until they are kept (`block_place`), and one recorded again counts as seen.
  In race pictures 2,260 / 3,000 / 3,420: 410 / 275 / 276 nodes a picture direct, 14 / 4 / 4 as packets (new in view: their first pictures teach the store), 0 that cannot be.
  Pixels unlike the packets': 0 at 1,300, 2,260 and 2,600; 414 at 3,000 and 3,420, by 5 of 255 at most (the VU rounds a sprite's corner to 1/16).
  The kept meshes themselves, direct or not, differ from the VU's by up to 60 at 1,300 and 2,600, as before this work (`DHD_VITA_NO_STATIC=1` with `DHD_VITA_BLOCKS=0`: none).
  - Particles (`particles.inc`, `DHD_VITA_PARTICLES=0`: the VU's): the trails (2E48) and the clouds (0E10) are built from the program's data as mesh items, without VU1.
    `test_particles.c` compares both with the programs themselves: within 0.2 of a pixel. 0E10 kicks 49 sprites at a time; when a packet's last one is hidden the
    next gets a step twice and comes bigger and brighter, and so it does here. The bursts (29C0 with 2CE8) and 02D0's still run as C, and their packet of sprites
    becomes a mesh item (`particles_packet`; w carries a sprite's fog).
  - Posed nodes without light (`POSE_PLAIN`: the riders at the start and in the fly-by) and nodes of several bone transfers. Their pools bring no normals: what another
    model left at 373 was in their keys, so each picture had a new pose and none was kept (1,345 poses at 2,600, now some 200).
    At 1,300 the VU thread went from 2.5 to 1.2 ms a picture in Vita3K.
  Pictures 1,300, 1,700, 2,260, 2,600, 3,000 and 3,420 against the build before the particles: 0 to 421 pixels unlike, by 8 of 255 at most, but for a trail seen from its
  edge (3,000 and 3,420: 8,900 pixels, 669 of them by 16 to 63) and the snow at 2,260 (59,000 pixels by 1 or 2, 79 by 5 to 13: many see-through layers).
  The HUD needed nothing: at 3,420 it is 1CB0's kept meshes. The GIF packets left there set registers (some 150 of 16 to 24 words, 0.08 ms), but for a few full sprites
  (the glare's texture, the clear). Not seen in any of these pictures, so still packets: special nodes (`flags & 0xE`), nodes with extra words, and `func_0021DE28`'s.
  `DHD_VITA_DIRECT=0` now leaves before the packet list is touched: until then it sent waiting uploads early, and the EE's memory differed from field 15. With it and
  `DHD_VITA_PARTICLES=0`, against the build before the direct nodes, 3,000 fields of a race: memory, scratchpad, hardware registers, CPU, GS memory and sound equal; VU memory and the GS stream not.
  The VU1 path stays: a mesh's first picture goes through it, and that is what fills the store. **None of it timed on the console.**
- The console's first race with all of that (31 December 2026, one session): 34 pictures a second in the middle, 28 in the slowest twentieth (an earlier session, another race: 32 and
  22). A picture costs `game` 27 ms on a core 97 % busy, `vu` 11.7 (25 before), `gs` 13.5 and `native` 10.9 on one core. Drawing is no longer what holds it back.
- The two stops of 0.2 s in that race were reads of the card (90 and 103 ms the longest) with the game waiting for a song's next 32 KB, though 256 KB lay ready. Now
  `host_file_ahead` asks for a read and says whether it is there; `streams_fill` takes a chunk when it is, and waits only for a stream that plays within 0.1 s. A new stream's
  first 96 KB come that way too (it sounds 0.2 s after it is asked for). With 60 ms added to each read, in Vita3K's race to picture 3,420: 41 stops before, 17 now, none
  for the music; 12 are a voice's header, which the game's call needs at once. Race state equal in 3,000 fields.
- On the console that made the stops longer (31 December 2026): 559 and 600 ms, the game waiting for the card 521 and 562 of them. A stereo song starts with six chunks, and when it
  was due the game read every missing one, some 90 ms each. Now `streams_fill` never waits: a stream without its next 12 sectors is held, silent, until
  they are there, and all missing chunks are asked for at once. With 90 ms added to each read, in Vita3K to picture 3,420: 11 stops, 0.1 to 0.27 s, all a voice's header.
  `test_sound.c` plays from a slow disc: every sample in order, only silence between. **Not timed on the console.**
- The short stops (50 to 90 ms) go with new textures: a log window in which 4 MB or more were sent has 4.5 to 7 pictures over 50 ms, one with less than 0.5 MB 0.1; `gs` takes some
  4.5 ms more a picture there. The likely cost is the decoding, which worked out an address and wrote four bytes for every index. `gs_image_bytes` takes PSMT8 and
  PSMT4 a block at a time with NEON table lookups, straight into the texture: 5 to 9 times faster on the Mac, the same bytes in 6,000 random cases.
- Both on the console (31 December 2026, a race before and after, about 12,000 and 11,000 pictures): pictures over 50 ms 105 before, 22 now; the slowest 600 ms before, 118 now. In windows
  with 4 MB of textures or more `gs` takes 14.0 ms, not 17.4, and 0.5 pictures are over 50 ms, not 4.9. The songs' part is not proven: the card's longest read in this race was 20 ms,
  120 in the one before. The middle stays at 34.3 pictures a second and the game's thread at 27.2 ms.
- Where those 27 ms may be: over 206 log windows of two races, a fit against what is in view gives some 20 ms that do not change with it and 7 that do (R2 0.30 to 0.45, so roughly).
  In the console's last profile (29 December, before the direct nodes) recompiled assembly is 1 % of the game's thread, the decompiled C 21 % over 373 functions, and the 15 %
  outside the program is nearly all one wait, not work. Finding a guest address's memory (`vita_pages`) is some 6 %. `profile.py` is of no use in Vita3K: it only sees system calls.
- A pose's curves missed the cache (65 of `func_00204CE0`'s 305 samples right after a curve's first load): the next two are now asked for (`patches.py`, the Vita only).
  Race state equal in 3,000 fields. On the console it gave nothing: 34.2 pictures a second, the game's thread 26.7 ms.
- That race's profile (31 December 2026, 14,657 samples of the game's thread): decompiled C 35 %, C by hand 9 %, VU0 9 %, the draw queue 8 % (`feed_words` alone 6.7, on some 170 KB a
  picture), waiting 5.5 %, the game's inline VU0 assembly 5 %, recompiled MIPS 1.6 %. The collision is some 12 % over its functions. What it led to, **not timed on the console**:
  - A direct node is made in the queue itself, not made and copied (`node_room`, `node_sent`). `host_vu0_run` is called directly, not by way of the core's import, which looked the
    thread up at each call. What the game's thread asks of a block is in one cache line, read without a barrier.
  - Guest memory and `ps2` are told apart in the decompiled units too (`arm_pass.cpp`). It changed next to nothing: the ways out to `ps2_asm` keep the VU's registers in memory.
    So the loops that matter are written with the registers in locals: the trails' box (`func_00239178`, `patches.py`), a vector by a matrix's rows (`turn_back.c`, 475 instructions, now 70)
    and a point into a collider's space (`into_space.c`, 817, now 172). `BY_HAND` takes decompiled units as well.
  - `func_00214BA0` gave two operations as a macro's argument, which is no literal template: each call was looked up and interpreted. They are literals now.
  - Race state equal to the version before in 3,000 fields but for leftover registers in 18 of the menus'; six race pictures the same as the reference, pixel by pixel.
- Tekken: Dark Resurrection for the Vita (github.com/Rinnegatamante/tekken5-vita, read, nothing copied) runs a PSP game at 60: recompiled MIPS with some ten hot functions by hand in NEON,
  decoding on core 1, GL on core 2, sound on core 3 where a plugin opens it. That is what this port does. Two differences may be worth a try: its units are `-Os` but for the hot ones (the
  instruction cache), and its matrix code leaves out the per-operand checks for infinities that `fin` in `vec.h` makes.
- What 60 would take (1 January 2027, from the last console log, 102 race windows, build s7): `game` 26.8 ms of CPU a picture, `vu` 12.8, `gs` 12.8, `native` 10.8, sound 9.0. That is 73 ms,
  18.3 on each of four cores if they were shared out evenly, against 16.7: moving work between cores cannot reach 60 alone. Rinnegatamante's GT3, GT4 and ICO ports promise
  "up to 60" or 30, and only Tekken's source is there to read.
- The guest's memory in bigger pages (`guest_memory_vita.c`): **no gain on the console**. The RAM and the module are 56 MiB; if the system maps them in 4 KiB pages, the Cortex-A9's TLB
  reaches 0.5 MiB of them, and every thread would pay for it. No public source says what it does, so the log now does: `vita memory`, ns a read takes on another page and beside. The module
  takes the contiguous memory (24 of 26 MiB; the GPU's pool gets plain memory instead), the RAM asks for 1 MiB alignment. `DHD_VITA_BIG_PAGES=0` is the old way.
  The console says 116 ns on another page and 62 beside for the RAM, 124 and 62 for the module in contiguous memory: the same, so nothing was won. It stays only because 0.1.4 is what was raced with.
  Race state equal to s8 in 3,000 fields and race picture 3,420 the same. Vita3K has no TLB to show a gain with.
- 30 pictures a second again (1 January 2027, the owner's order, over that of 31 December): `DHD_FPS` and `DHD_FPS_MAX` are 30, each picture stays two refreshes (`screen_show`). In the s7 log
  the game's thread takes 26.8 ms in the middle and over 31 in 5 of 102 race windows, of 33.3. `DHD_FPS=60` with `DHD_FPS_MAX=60` in `vita.txt` takes the limit away.
- `func_002167C0` waits for its list's next object at a few loads (244 samples, 1.7 % of the game's thread): the next one is asked for (`patches.py`). Race state equal to s8 at 30 in 3,000
  fields and picture 3,420 the same. Not timed by itself on the console. The first build left it out without a word: `build_arm.py`'s key did not have the game's patched sources, so a change
  for `PS2_VITA_ARM` only was "up to date". It has them now.
- A player's PCSX2 texture pack, made smaller and put on the console (1 January 2027): **rejected by the owner** for its look, and its code is not kept. The Vita stays with the disc's
  own textures. For who tries again: `pack_scan` asks the card about each file, and with 6,181 in one folder the game had not started after two minutes; a list in a file took 88 ms.
- The scenery's walk on the VU thread's core (`walk_ahead.inc`): in a race the game's thread went through some 1,650 of its nodes a picture, 800 of them
  choices by distance, to draw some 290. A thread on that core now does the choosing and the tests against the view, by the same NEON code, and hands over what is
  in view; the game's thread draws that, and walks models, bones and other special nodes itself. It only reads the game's memory and is done before the walk ends.
  In Vita3K it takes 0.5 to 0.6 ms a picture off a game thread of 5.4 to 6.8, which waits 0.04 to 0.13 for it. RAM, VU0 and the packets drawn (`DHD_VITA_DIRECT=0`)
  equal in 3,000 fields; in the scratchpad only what the walk leaves in its own waiting list differs. The first version passed the pictures but not the
  trace: a special node got its level's count of matrices instead of the walk's, so a matrix could pass for sent. The log line `vita walk` has its times, `DHD_VITA_AHEAD=0`
  keeps the walk on the game's thread. On the console (31 December 2026) it brought no more pictures: the walk is only 0.6 ms a picture, the game waits 0.14 for it, and its
  thread still takes 27.0 ms (34.5 pictures a second in the middle against 34.0, another race). What fills those 27 ms needs a new profile from the console.
- `DHD_VITA_HOLD=n` shows only every 64th picture on the way to n: the emulator's window waits for the Mac's screen, which fell to 9 a second when it was locked. A comparison takes 25 s.
- The log has a thread of its own (`log_vita.inc`): the race waited for its file to be opened again every 3 s. Not confirmed on the console.
- The state trace differs with direct nodes: at fields 666, 1,700 and 4,200, 53 to 214 words of the EE's memory, which are the two packet lists and
  the pointers to them, the game's load meter (`D_0029E3E0` to `D_0029E3F8`) and the sound's two command buffers, whose turn follows the
  frame clock's kernel calls. CPU, GS memory and sound are equal in all 4,200 fields; with `DHD_VITA_DIRECT=0` all columns are. The meter feeds
  only the scene's own detail (`func_0020EE30`). So compare game changes with `DHD_VITA_DIRECT=0`.
- No 30 fps limit any more (31 December 2026, the owner's order): `DHD_FPS` and `DHD_FPS_MAX` are 60, the screen's rate, and `screen_show` holds no
  picture for a second refresh. The step follows real time, up to two fields, so under 30 the game still runs slow. The start of a race
  keeps two fields a step (`whole_step`), or a console under 60 would count down in slow motion. In Vita3K a race at 58 to 59.5 fps, the
  game's clock at 0.999 of real time and the sound at 1.002. `DHD_FPS=30` in `vita.txt` brings the even 30 back. **Not on the console yet:**
  between 30 and 60 the pictures stay one or two refreshes in turn, which may look less even than a steady 30.

## Next

The state on 2026-12-29, after release 0.1.2:

1. **Resolved:** the floating rock/trees and half-sunk rider reported on the console with the load governor did not recur on
   the console without it (owner confirmed).
2. **Open:** measure `view_send` burst-copying on the console at race start, test `DHD_VITA_MIPS=2` + `DHD_VITA_ANISO=2`
   on the console, and trim the remaining heavy-stretch spikes in `game` and `vu` at 444 MHz.
2. The version without the governor has not run on the console. With it, one session had 37 of 55 race windows at 29.5 fps or more, and 27.6 to
   29.6 fps over each 30 s of race. `vita time`, `vita screen` and `vita disc` in the log give the new figures.
3. When both are good: a release after 0.1.1, which has the governor and so the missing hills and the changing rider.
4. Ideas not begun: the pad read 60 times a second at 30 fps, the disc's files kept in RAM, `DHD_VITA_ANISO` looked at on the console,
   animation on another core.

## Result

Filled in at the merge.

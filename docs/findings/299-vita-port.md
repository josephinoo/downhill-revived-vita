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
- [ ] Page conversions and alpha uploads of the native renderer are not drawn; colours differ in places.
- [ ] A race in Vita3K, then on the console with times per thread; GO or NO-GO for 30 FPS.

## Decisions

- 30 FPS locked cap (owner's choice, 2026-12-05): a frame costs 33.3 ms; 60 was rejected with the
  budget numbers, per the "warn once, then proceed" rule.
- Render path (owner, 2026-12-24, replacing 2026-12-05's native sceGxm): **vitaGL** behind the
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

## Result

Filled in at the merge.

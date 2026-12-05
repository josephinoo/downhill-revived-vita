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
- [ ] T1: pin vitasdk 2026.08 (Docker on macOS arm64), hello-world VPK, vita-agent-use pairing and
  first screenshot on the console.
- [ ] T2: `vita-arm32` host build: wasm2c + HLE units compile and link with vitasdk clang
  (`fiber_arm32.c` new, no Vita services yet).
- [ ] T3: guest memory on Vita blocks: two-part placement without mmap; boot the core to the
  first host_api imports; measured RAM/VMEM numbers.
- [ ] T4: visible boot: libvita2d placeholder present, sceCtrl input, sceAudio output,
  `host_file_*` on `ux0:data` (the owner's ISO); screenshot of the game's boot.
- [ ] T5: feasibility report vs the contract numbers; GO/NO-GO written here.

## Decisions

- 30 FPS locked cap (owner's choice, 2026-12-05): a frame costs 33.3 ms; 60 was rejected with the
  budget numbers, per the "warn once, then proceed" rule.
- Render path: placeholder via libvita2d only. The real path is native sceGxm behind the
  `dhd_render.h` C ABI (55 exports, layouts already checked i686-safe), with vitaGL as fallback;
  vkvita is out — the project targets neither Vulkan nor SDL3's GPU API (owner's contract).
- The Native VU translated loops (finding 194, WGSL in `port/gs`) are part of the renderer slice
  cost, not the spike; the spike may lean on the emulated VU1 only because it is a measurement
  target, never a shipping path (AGENTS decision table).
- Game data stays the owner's retail ISO (SHA-1 checked, finding 053), copied by them to the
  memory card; nothing game-related is ever committed.
- All lane work runs inline or through native OpenCode agents; no agy delegation (owner's call).
- Toolchain: vitasdk release 2026.08 pinned (Docker image, multi-arch) for reproducible builds;
  the machine's `/usr/local/vitasdk` is for exploration only.

## Surprises

None yet; the mmap absence is expected and owned by T3.

## Result

Filled in at the merge.

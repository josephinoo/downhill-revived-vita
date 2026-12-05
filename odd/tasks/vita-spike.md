# ODD tracker: PS Vita viability spike (finding 299)

Objective: prove the port's core (wasm2c + HLE) builds, boots and maps memory on a PS Vita
(ARMv7 32-bit, 381 MiB DMR pool) before any GXM renderer investment. Branch `vita/core-spike`
from `main` 15f0cccc. Delivery strategy: ask-on-risk (forecast 1500-2500 authored lines across
T2-T5; ask the chain question when the running count passes ~400). Test runner: vitasdk 2026.08
Docker (macOS arm64) + on-device checks through vita-agent-use; `python tools/check.py docs` for
docs, `check.py matching` untouched, port builds stay additive.

## Specs

- S1 — scope, the owner's chosen option verbatim: "Spike de viabilidad (Recommended)": "Armar el
  toolchain vitasdk, compilar el core (wasm2c + HLE) para ARM32 y ver memoria/guest mapping antes
  de invertir en el renderer GXM." Acceptance: findings/299 "Goal and acceptance".
- S2 — frame budget, the brief: "Ask me to pick 30 FPS or 60 FPS before you start." — answered:
  30 FPS, cap locked.
- S3 — memory, verbatim: "381 MiB RAM (via DMR) and 112 MiB VMEM. Keep peak usage under these,
  and report it in every build summary."
- S4 — clocks, verbatim: "Default to 500 MHz CPU / 222 MHz GPU. Tell me every time that this
  requires overclocking my Vita, and that I have to do it myself."
- S5 — CPU, verbatim: "Unlock the fourth core with CapUnlocker and use all four cores.
  Multithread aggressively and keep the work balanced. Report per-core load."
- S6 — render path, verbatim: "Use it [vkvita] only when the project already targets Vulkan or
  SDL3's GPU API; otherwise use vitaGL." Plus: "Choose between vitaGL, vkvita, and native sceGxm
  based on the source API and the frame budget. Explain the choice and its trade-offs before
  writing code." Recorded decision in finding 299 Decisions.
- S7 — audio, verbatim: "Audio must cost under 1 ms per frame."
- S8 — logs, verbatim: every performance or error log line says what is bound in brackets
  ([CPU-bound], [GPU-bound], [VMEM-bound], [RAM-bound], [bandwidth-bound]) plus the specific cause.
- S9 — loop, verbatim: "After each build, deploy it through the bridge, take a screenshot, and
  tell me in one or two sentences what you see and whether it hit the targets." Bridge =
  vita-agent-use (needs 3.65, VitaShell, own plugin build).
- S10 — honesty, verbatim: "Don't call anything 'working' unless you've seen it work on the Vita"
  and "If the game can't reach its budget on Vita hardware, say so and show the numbers."
- S11 — legality, verbatim: "Only work with games I own legally." The game data is the owner's
  retail `SCUS_971.77` disc image; never committed (repo rule).
- S12 — delegation, verbatim: "para no l emande nada agy" — no agy; inline or native agents only.

## Tasks

- T1 — S1,S9 — inline — pending — toolchain + bridge: vitasdk 2026.08 Docker hello-world VPK;
  vita-agent-use build/pair; first console screenshot. Commit: -.
- T2 — S1 — inline — pending — `vita-arm32` target: wasm2c + HLE + runtime units compile and link
  with vitasdk clang (iOS-style bounds-check defines; new `fiber_arm32.c`). Commit: -.
- T3 — S1,S3 — inline — pending — guest memory without mmap: two-part placement on real
  `sceAppMgr` blocks, reduced wasm `MAX_MEMORY`; core reaches first host_api call; RAM/VMEM
  numbers. Commit: -.
- T4 — S2,S6,S9 — inline — pending — visible boot: libvita2d placeholder present + sceCtrl +
  sceAudio + `host_file_*` on `ux0:data`; screenshot of the game booting. Commit: -.
- T5 — S3,S4,S5,S8,S10 — inline — pending — feasibility report vs contract numbers with the
  bracketed-log format in place; GO/NO-GO for the renderer slice. Commit: -.

## Log

- L1 2026-12-05 — owner: "pasalo de port de psvita" → scope question → chose "Spike de viabilidad".
- L2 2026-12-05 — owner's Vita working-contract brief received (English); verbatim constraints
  captured as S2-S11. Console assumptions verified true against sources: vitaGL requires a
  decrypted libshacccg.suprx (its README); DMR caps MAIN at 381 MiB, tested on 3.65 only;
  CapUnlocker unlocks the 4th core (both `*KERNEL` plugins); vitasdk 2026.08 with multi-arch
  Docker; vita-agent-use is the deploy/screenshot bridge (3.65 + VitaShell); psp2-tooling is
  Linux/DevKit profiling, not our bridge.
- L3 2026-12-05 — owner chose the frame budget: 30 FPS, locked.
- L4 2026-12-05 — owner: "para no l emande nada agy" — agy killed and removed from the loop
  (agy-first skill's configured model is also stale; agy CLI no longer knows it).
- L5 2026-12-05 — repo map (native explorer + parent spot-check): `guest_memory_posix.c:24`
  reserves 8 GiB (impossible on ARMv7); the iOS two-part scheme (`HOST64_TWO_PARTS`,
  `memory_access.h:50`, findings 258/267) is the only layout that fits a 32-bit space;
  `build_wasm.py:68` wasm `MAX_MEMORY` 2 GiB must shrink; renderer seam `dhd_render.h` ~55
  exports with i686 layout checks (32-bit-safe); Native VU loops are WGSL shaders in `port/gs`
  (renderer-slice cost); game data needs the full ~4.4 GB ISO readable from the memory card.
- L6 — next: T1. Open question for the owner: Vita firmware (needs 3.60-3.65 for DMR/hacks) and
  whether they already have libshacccg.suprx extracted.

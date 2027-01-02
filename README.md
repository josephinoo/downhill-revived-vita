# Downhill Revived for PS Vita

A work-in-progress PS Vita port of *Downhill Domination* (PlayStation 2, Incognito Entertainment /
SCEA, 2003), drawn straight with the console's own graphics library, sceGxm.

It is built on [Downhill Revived](https://github.com/skuza-oss/downhill-revived), the PC port made from
a matching decompilation: the game's own code, compiled for the Vita's ARM processor, with the PS2
hardware replaced by native code. It is not an emulator.

**[Version 0.1.5](https://github.com/josephinoo/downhill-revived-vita/releases/latest) is the newest release**, still an
early one. It keeps the even 30 fps of 0.1.4, saves in-game settings to `dhd.ini`, refreshes the
PS Vita controls guide (`PSV_Layout.svg`) with cached pages, and enables sharp fonts and full
particles by default.

## State

| Area | State (January 2027) |
|---|---|
| Menus, rider and bike selection | Work with the console's buttons |
| Races | Load and can be ridden; a whole race has not been tested |
| Picture | Full width of the 960x544 screen; some colours and effects still differ from the original |
| Speed on a PS Vita | Menus about 30 fps, less while they load; races an even 30 fps, with a short stop now and then (the longest seen 0.11 s). Speed in Vita3K says nothing about the console's |
| Buttons | All of the PS2 pad's, see [Controls](#controls) |
| Sound | Works |
| Memory card saves | Not tested |
| Movies | Skipped at the start |
| Online | Not planned for the Vita |

Shadows are off, to save time on the console.

## Controls

The buttons are the PS2 pad's. The Vita has four fewer, so L and R are L2 and R2 (the hop
needs a real button) and the rear panel's quarters are the other four
(its middle does nothing, nor does a finger that rests there, nor any of it in the menus):

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="port/vita/guide/controls-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="port/vita/guide/controls-light.png">
  <img alt="PS Vita controls: front buttons and rear touch panel" src="port/vita/guide/controls-dark.png">
</picture>

<sub>PS Vita drawing adapted from <a href="https://commons.wikimedia.org/wiki/File:PSV_Layout.svg">PSV Layout</a> by Tokyoship, Wikimedia Commons, <a href="https://creativecommons.org/licenses/by/3.0/">CC BY 3.0</a>.</sub>

| PS Vita | PS2 pad | In a race |
|---|---|---|
| Cross | Cross | Pedal (twice: sprint), confirm |
| Triangle | Triangle | Brake, tweak in the air, back |
| Square / Circle | Square / Circle | Combat, left / right |
| L / R | L2 / R2 | Tricks (R2: bunny hop) |
| Rear panel, top left / top right | L1 / R1 | Tricks |
| Rear panel, bottom left / bottom right | L3 / R3 | Powerslide / sprint |
| Right stick | The same | Up: pedal, down: brake, left / right: combat |
| Left stick, D-pad | The same | Steer, lean |
| START / SELECT | The same | Pause / camera (with up or down) |

OPTIONS > CONTROLS shows them, move by move; so does OPTIONS > REVIVED SETTINGS > How to Play.

## Installing

You need a PS Vita that runs homebrew, [VitaShell](https://github.com/TheOfficialFloW/VitaShell),
about 2.6 GB free and your own dump of the **USA disc (SCUS-97177)**.

1. Copy your disc image to `ux0:data/downhill/game.iso`. In VitaShell USB is much faster than FTP.
2. Download the `.vpk` of the [latest release](https://github.com/josephinoo/downhill-revived-vita/releases/latest),
   copy it to `ux0:` and install it from VitaShell.
3. Start **Downhill Revived**. If it fails, its log is `ux0:data/downhill/dhd.log`.

The shaders are in the package, so the port does not ask for `libshacccg.suprx`.

Changes in **OPTIONS > REVIVED SETTINGS** and **OPTIONS > AUDIO / OTHER** are saved to
`ux0:data/downhill/dhd.ini`. Optional overrides go in `ux0:data/downhill/vita.txt` (they take
precedence over `dhd.ini`):

```
DHD_FPS=60
DHD_FPS_MAX=60
DHD_SHADOWS=1
DHD_PARTICLES=0
```

`DHD_FPS=60` with `DHD_FPS_MAX=60` takes the 30 fps limit away, as in 0.1.3: about 34 fps in races, less even.

## Building

The Vita code is in [`port/vita`](port/vita):

| File | What it does |
|---|---|
| `build_vita.py` | Compiles everything with [vitasdk](https://vitasdk.org) and makes `game.vpk` |
| `build_arm.py`, `arm_pass.cpp` | Compile the game's own code straight to ARM, without the recompiled core in between |
| `gxm_render.c`, `gxm.inc`, `gpu_memory.inc`, `shaders/` | The renderer on sceGxm: the picture, the GPU's scenes and draws, its memory |
| `mesh_static.inc` | Keeps the geometry that comes again in GPU memory |
| `mesh_blocks.inc` | Sends the geometry that comes again without unpacking it |
| `vu0_native.c`, `../runtime/vu1_native_pass.h` | The physics' and the riders' vector programs, native |
| `unpack_neon.inc` | Unpacks the game's geometry several values at a time |
| `scene_walk.c`, `hit_mesh.c`, `turn_back.c`, `into_space.c` and others | Busy functions of the game written by hand for the Vita |
| `profile.inc`, `profile.py` | Show where each thread's time goes on a real console |
| `guest_memory_vita.c`, `host_vita.c` | The PS2's memory and the console's services |
| `rust_vita.c` | The Vita's default settings |
| `run_vita3k.py` | Installs a build in Vita3K, runs it and takes pictures |

`build_vita.py` uses the core that `port/tools/build_host64.py` prepares from your own disc
([docs/BUILDING.md](docs/BUILDING.md)), and the variables `VITASDK`, `WABT_DIR`, `SIMDE_DIR` and
`CLANG`. How it works, what was decided and what went wrong:
[docs/findings/299-vita-port.md](docs/findings/299-vita-port.md).

## Legal notice

- This is a fan project. It is not made, endorsed or supported by Sony Interactive
  Entertainment, Incognito Entertainment or anyone who holds rights to the game.
- This repository contains **no game data**: no disc image, no game executable or data from it, no
  IOP modules, no textures, sound, music or movies, and no BIOS.
- To play you need your own dump of the USA disc. Other regions and modified images are not
  supported (why: [docs/findings/100-other-releases.md](docs/findings/100-other-releases.md)).

## Decompilation progress

<!-- progress:start -->
| Region | What | Code matched | Functions |
|---|---|---|---|
| crt0 | startup code | 0.00% | 0 / 5 |
| game | game code | 98.17% | 3439 / 3474 |
| libgcc | compiler runtime (library, not decompiled) | 0.00% | 0 / 145 |
| engine | engine (same toolchain as the game) | 92.76% | 1088 / 1119 |
| sdk | Sony SDK + C/math libraries (not decompiled) | 0.00% | 0 / 802 |
| handwritten | game/engine functions written in assembly (not decompilable) | 0.00% | 0 / 7 |
| remnant | dead-strip leftovers of removed functions (not decompilable) | 0.00% | 0 / 138 |
| **target** | **game + engine: everything there is to decompile** | **97.03%** | **4527 / 4593** |
| **total** | whole executable, libraries included | **85.76%** | **4527 / 5690** |
<!-- progress:end -->

This is the PC project's decompilation, which this port uses. A function counts only when a tool confirms its compiled bytes are identical to retail; what
"matching" means and how it is checked: [docs/CONTRIBUTING.md](docs/CONTRIBUTING.md).

## Credits and licence

The decompilation and the port this one is built on are
[Downhill Revived](https://github.com/skuza-oss/downhill-revived)'s. The Vita version also uses
vitasdk, vitaShaRK (only to compile [its shaders](port/vita/shaders/README.md) on the builder's side) and SDL. How
`gxm.inc` sets sceGxm up was learnt from vitaGL (LGPL-3.0), which drew this port until 0.1.1. The full list for the rest is in [docs/CREDITS.md](docs/CREDITS.md).

[GPL-3.0-or-later](LICENSE). The original game, its data, names and trademarks belong to their
owners and are not covered by this licence. Code adapted from other projects keeps its own
notice (see [Credits](docs/CREDITS.md)). PS Vita drawing adapted from
[PSV Layout](https://commons.wikimedia.org/wiki/File:PSV_Layout.svg) by Tokyoship, Wikimedia
Commons, [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/).

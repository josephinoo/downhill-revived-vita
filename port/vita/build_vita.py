#!/usr/bin/env python3
"""Build the game for the PS Vita: build/vita/game/game.vpk (finding 299).

The recompiled core's C comes from a desktop build (port/tools/build_host64.py, which must have run:
build/host64-*/chunks); this compiles it and the host for ARMv7 with vitasdk and packs the VPK.
Needs VITASDK, WABT_DIR, SIMDE_DIR, CLANG (LLVM's, 22) and ninja. The game's disc image is the player's own, on the console.
"""
import os
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / "build/vita/game"
# port/tools/build_host64.py's host units, less those port/vita replaces (host_posix.c, guest_memory.c)
UNITS = (ROOT / "port/vita/units.txt").read_text().split()
LIBS = """SDL3 vitaGL vitashark SceShaccCgExt SceShaccCg_stub mathneon taihen_stub SceKernelDmacMgr_stub
SceGxm_stub SceDisplay_stub SceCtrl_stub SceTouch_stub SceMotion_stub SceAudio_stub SceAudioIn_stub
SceCamera_stub SceHid_stub SceIme_stub SceCommonDialog_stub SceAppMgr_stub SceAppUtil_stub SceSysmodule_stub
ScePower_stub SceIofilemgr_stub SceProcessmgr_stub SceKernelThreadMgr_stub SceRtc_stub SceNet_stub
SceNetCtl_stub ScePspnetAdhoc_stub SceVshBridge_stub SceLibKernel_stub""".split()


def own_picture(path):
    """The builder's own LiveArea picture of the same name in build/vita/sce_sys (never committed), or ours."""
    own = OUT.parent / path.relative_to(ROOT / "port/vita")
    return own if own.is_file() else path


def pack(tools):
    """game.elf -> game.vpk. ATTRIBUTE2=12: the extended memory budget, which the guest's memory needs."""
    for command in (["vita-elf-create", "game.elf", "game.velf"], ["vita-make-fself", "-c", "game.velf", "eboot.bin"],
                    ["vita-mksfoex", "-d", "ATTRIBUTE2=12", "-s", "TITLE_ID=DHDV00003", "Downhill Revived", "param.sfo"],
                    ["vita-pack-vpk", "-s", "param.sfo", "-b", "eboot.bin",
                     *(a for s in ("scene_v.gxp", "scene_f.gxp", "mesh_v.gxp", "mesh_f.gxp", "mesh_opaque_f.gxp", "skin_v.gxp", "smooth_f.gxp") for a in ("-a", f"{ROOT}/port/vita/shaders/{s}={s}")),
                     # the LiveArea: made from port/res/icon.png; the console takes only 8-bit indexed PNGs
                     *(a for s in sorted((ROOT / "port/vita/sce_sys").rglob("*.*")) if s.suffix in (".png", ".xml")
                       for a in ("-a", f"{own_picture(s)}={s.relative_to(ROOT / 'port/vita').as_posix()}")), "game.vpk"]):
        subprocess.run([tools + command[0], *command[1:]], cwd=OUT, check=True, stdout=subprocess.DEVNULL)
    print(OUT / "game.vpk")


def main():
    env = {k: os.environ[k] for k in ("VITASDK", "WABT_DIR", "SIMDE_DIR", "CLANG")}
    prepared = max((p for p in ROOT.glob("build/host64-*") if (p / "chunks").is_dir()), key=lambda p: (p / "prepared.json").stat().st_mtime, default=None)
    if not prepared:
        sys.exit("no prepared core: run port/tools/build_host64.py first")
    OUT.mkdir(parents=True, exist_ok=True)
    arm = ROOT / "build/vita/arm"
    subprocess.run([sys.executable, str(ROOT / "port/vita/build_arm.py")], check=True)
    wabt = pathlib.Path(env["WABT_DIR"])
    runtime = wabt / "share/wabt/wasm2c"
    includes = [prepared, wabt / "include", runtime, *(ROOT / d for d in (
        "port/host64", "port/runtime", "port/include", "port/host", "port/render/include",
        "port/third_party/libmpeg2")), env["SIMDE_DIR"]]
    flags = ("-w -std=gnu17 -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -mthumb -fno-strict-aliasing -fwrapv "
             "-ffp-contract=off -ffunction-sections -fdata-sections "
             "-DWASM_RT_STACK_DEPTH_COUNT=1 -DWASM_RT_MAX_CALL_STACK_DEPTH=512 -DWASM_RT_THREAD_LOCAL= "
             "-DWASM_RT_MEMCHECK_BOUNDS_CHECK=1 -DWASM_RT_SKIP_BOUNDS_CHECKS=1 -DWASM_RT_SKIP_SIGNAL_RECOVERY=1 "
             "-DWASM_RT_TRAP_HANDLER=host64_trap -DHOST64_TWO_PARTS=0 -DPS2_VU_AOT "
             + " ".join(f"-I{i}" for i in includes))
    # GCC LTO (default on when PGO is off) and GCC PGO (DHD_VITA_PGO=generate|use; GCC 15.2 lto1 crashes on PGO+LTO)
    pgo = os.environ.get("DHD_VITA_PGO", "off")
    if pgo not in ("off", "generate", "use"):
        sys.exit(f"bad DHD_VITA_PGO={pgo!r}: use off, generate, or use")
    lto = pgo == "off" and os.environ.get("DHD_VITA_LTO", "1") != "0"
    host_opt = "-O2 -fno-math-errno"
    link_extra = ""
    if lto:
        host_opt += " -flto=4"
        link_extra = " -flto=4 -flto-partition=balanced -ffp-contract=off -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard"
    elif pgo == "generate":
        pf = f"-fprofile-generate=profile-data -fno-profile-values -fprofile-update=single -fprofile-info-section=dhd_gcov_info -fprofile-prefix-path={OUT}"
        host_opt += " " + pf
        link_extra = " " + pf + " -Wl,-z,nostart-stop-gc"
    elif pgo == "use":
        pf = f"-fprofile-use=profile-data -fno-profile-values -fprofile-correction -fprofile-partial-training -fno-lto -Wno-missing-profile -Wno-coverage-mismatch -fprofile-prefix-path={OUT}"
        host_opt += " " + pf
        link_extra = " -fprofile-use=profile-data"
    # the call depth is one count for all threads: the sound's and the game's would spoil it, so it is not kept
    sources = [(p, "-O2 -ftrivial-auto-var-init=zero -UWASM_RT_STACK_DEPTH_COUNT -DWASM_RT_NONCONFORMING_UNCHECKED_STACK_EXHAUSTION=1") for p in sorted((prepared / "chunks").glob("*.c"))]
    sources += [(ROOT / u, host_opt + (" -DDHD_PGO_GENERATE=1" if pgo == "generate" and u == "port/vita/host_vita.c" else "") + (" -fno-lto" if lto and u == "port/host64/fiber_arm32.c" else "")) for u in UNITS]
    sources += [(prepared / "imports_gen.c", f"-O2 -include {ROOT}/port/vita/thread_self.h"), (arm / "arm_tables.c", "-O2"), (runtime / "wasm-rt-impl.c", f"-O2 -I{ROOT}/port/vita/include")]
    cc = f"{env['VITASDK']}/bin/arm-vita-eabi-gcc"
    lines = [f"cc = {cc}", f"objcopy = {env['VITASDK']}/bin/arm-vita-eabi-objcopy", f"flags = {flags}",
             "rule cc", "  command = $cc -c $flags $opt -MMD -MF $out.d $in -o $out", "  depfile = $out.d", "  deps = gcc",
             # the core's recompiled functions give way to the ones compiled straight to ARM (build_arm.py)
             "rule chunk", "  command = $cc -c $flags $opt -MMD -MF $out.d $in -o $out && $objcopy --weaken $out", "  depfile = $out.d", "  deps = gcc",
             f"rule link", f"  command = $cc{link_extra} -Wl,-q,--gc-sections,--section-ordering-file=$order,--wrap=sceAppMgrAppParamGetString,--wrap=_lseek_r,--wrap=_exit,--wrap=sceGxmBeginScene,--wrap=memcmp,-Map=$out.map @$out.rsp -o $out",
             "  rspfile = $out.rsp", "  rspfile_content = $in $libs"]
    objects = []
    for source, opt in sources:
        o = OUT / "obj" / ((str(source.relative_to(ROOT)) if source.is_relative_to(ROOT) else source.name).replace("/", "_") + ".o")
        objects.append(str(o))
        lines += [f"build {o}: {'chunk' if source.parent.name == 'chunks' else 'cc'} {source}", f"  opt = {opt}"]
        if source.name in ("vu0_interp.c", "vu0_native.c", "vu1_native.c"):
            # vu1_aot.inc stays at -O1 in vu0_interp.c (compile time); vu0_native and vu1_native compile at -O2
            opt_level = "-O1 -DPS2_VU1_NATIVE_EXTERNAL" if source.name == "vu0_interp.c" else "-O2"
            lines += [f"  cc = {env['CLANG']}", f"  opt = {opt_level} -fno-math-errno --target=armv7a-none-eabihf -fno-short-enums -D__vita__ "
                      f"-isystem {env['VITASDK']}/arm-vita-eabi/include -idirafter {ROOT}/build/wasm"]   # vu0_aot.inc
    objects += (arm / "objects.txt").read_text().split()
    libs = "-Wl,--start-group " + " ".join("-l" + l for l in LIBS) + \
           " -Wl,--end-group -Wl,--whole-archive -lpthread -Wl,--no-whole-archive -lstdc++ -lm -lz"
    # the functions a race runs, side by side: they were spread over 16 MB of code, on 693 of its 4 KiB pages. The
    # list is from the console's own profile (DHD_VITA_PROF=1), the busiest first
    order = OUT / "order.ld"
    names = (ROOT / "port/vita/hot_functions.txt").read_text().split()
    order.write_text(".text : {\n" + "".join(
        f"  *port_vita_gl_render.c.o(.text.draw)\n" if n == "draw" else f"  *(.text.{n})\n" for n in names
    ) + "}\n")
    lines += [f"build {OUT}/game.elf: link {' '.join(objects)} | {order}", f"  libs = {libs}", f"  order = {order}"]
    (OUT / "build.ninja").write_text("\n".join(lines) + "\n")
    subprocess.run(["ninja", "-C", str(OUT), *sys.argv[1:]], check=True)
    pack(f"{env['VITASDK']}/bin/")


if __name__ == "__main__":
    main()

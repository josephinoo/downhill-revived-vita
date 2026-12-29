#!/usr/bin/env python3
"""Build the game for the PS Vita: build/vita/game/game.vpk (finding 299).

The recompiled core's C comes from a desktop build (port/tools/build_host64.py, which must have run:
build/host64-*/chunks); this compiles it and the host for ARMv7 with vitasdk and packs the VPK.
Needs VITASDK, WABT_DIR, SIMDE_DIR, CLANG (LLVM's, 22) and ninja. The game's disc image is the player's own, on the console.
"""
import os
import pathlib
import struct
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / "build/vita/game"
# port/tools/build_host64.py's host units, less those port/vita replaces (host_posix.c, guest_memory.c)
UNITS = (ROOT / "port/vita/units.txt").read_text().split()
LIBS = """SDL3 vitashark SceShaccCgExt SceShaccCg_stub taihen_stub
SceGxm_stub SceDisplay_stub SceCtrl_stub SceTouch_stub SceMotion_stub SceAudio_stub SceAudioIn_stub
SceCamera_stub SceHid_stub SceIme_stub SceCommonDialog_stub SceAppMgr_stub SceAppUtil_stub SceSysmodule_stub
ScePower_stub SceIofilemgr_stub SceProcessmgr_stub SceKernelThreadMgr_stub SceRtc_stub SceNet_stub
SceNetCtl_stub ScePspnetAdhoc_stub SceVshBridge_stub SceLibKernel_stub""".split()


# what the race spends its time in: clang, as one (build_arm.py does the same with the core). Without the profile, which
# is Vita3K's: the renderer's console paths never run there, so it made them cold
HOT_HOST = ("port/hle/vif.c", "port/hle/graphics_queue.c", "port/gs/gs.c", "port/gs/gpu_rust.c", "port/gs/memory.c",
            "port/vita/gxm_render.c", "port/vita/vu0_native.c", "port/vita/vu1_native.c")

def own_picture(path):
    """The builder's own LiveArea picture of the same name in build/vita/sce_sys (never committed), or ours."""
    own = OUT.parent / path.relative_to(ROOT / "port/vita")
    return own if own.is_file() else path


def code_gap(elf):
    """The bytes free between the code segment's end and the data segment."""
    data = elf.read_bytes()
    at, size, count = struct.unpack_from("<I", data, 28)[0], *struct.unpack_from("<HH", data, 42)
    loads = [struct.unpack_from("<8I", data, at + i * size) for i in range(count)]
    code, rest = [h for h in loads if h[0] == 1][:2]
    return rest[2] - code[2] - code[5]


VERSION = "0.1.2"   # the Vita port's own (port/include/version.h is the PC port's): the release's tag and the package's version

def pack(tools):
    """game.elf -> game.vpk. ATTRIBUTE2=12: the extended memory budget, which the guest's memory needs."""
    major, minor, patch = VERSION.split(".")
    shown = f"{int(major):02}.{minor}{patch}"   # the console's form: 0.1.0 is 00.10
    for command in (["vita-elf-create", "game.elf", "game.velf"], ["vita-make-fself", "-c", "game.velf", "eboot.bin"],
                    ["vita-mksfoex", "-d", "ATTRIBUTE2=12", "-s", "TITLE_ID=DHDV00003", "-s", f"APP_VER={shown}", "-s", f"VERSION={shown}", "Downhill Revived", "param.sfo"],
                    ["vita-pack-vpk", "-s", "param.sfo", "-b", "eboot.bin",
                     *(a for s in ("scene_v.gxp", "scene_f.gxp", "mesh_v.gxp", "mesh_f.gxp", "mesh_opaque_f.gxp", "mesh_hd_f.gxp", "skin_v.gxp", "flat_v.gxp", "flat_f.gxp", "smooth_f.gxp") for a in ("-a", f"{ROOT}/port/vita/shaders/{s}={s}")),
                     *(a for s in sorted((ROOT / "port/vita/guide/pages").glob("*.png")) for a in ("-a", f"{s}=guide/{s.name}")),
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
    from build_arm import ARM, profile_flags, profile_runs
    sys.path.insert(0, str(ROOT / "port/tools"))
    import vu1c
    vu1c.generate(ROOT / "build/wasm/vu1c.inc")   # beside vu0_aot.inc
    wabt = pathlib.Path(env["WABT_DIR"])
    runtime = wabt / "share/wabt/wasm2c"
    includes = [prepared, wabt / "include", runtime, *(ROOT / d for d in (
        "port/host64", "port/runtime", "port/include", "port/host", "port/render/include",
        "port/third_party/libmpeg2")), env["SIMDE_DIR"]]
    flags = ("-w -std=gnu17 -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -mthumb -fno-strict-aliasing -fwrapv "
             "-ffp-contract=off -ffunction-sections -fdata-sections "
             f"-ffile-prefix-map={ROOT}=. -ffile-prefix-map={wabt}=wabt "   # __FILE__ without this machine's folders
             "-DWASM_RT_STACK_DEPTH_COUNT=1 -DWASM_RT_MAX_CALL_STACK_DEPTH=512 -DWASM_RT_THREAD_LOCAL= "
             "-DWASM_RT_MEMCHECK_BOUNDS_CHECK=1 -DWASM_RT_SKIP_BOUNDS_CHECKS=1 -DWASM_RT_SKIP_SIGNAL_RECOVERY=1 "
             "-DWASM_RT_TRAP_HANDLER=host64_trap -DHOST64_TWO_PARTS=0 -DPS2_VU_AOT "
             + " ".join(f"-I{i}" for i in includes))
    pgo = os.environ.get("DHD_VITA_PGO", "use")   # clang's units only (build_arm.py): GCC's LTO breaks with a profile
    host_opt = "-O2 -fno-math-errno"
    link_extra = ""
    lto = os.environ.get("DHD_VITA_LTO", "1") != "0"
    if lto:
        host_opt += " -flto=4"
        link_extra = " -flto=4 -flto-partition=balanced -ffp-contract=off -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard"
    if pgo == "generate":
        link_extra += " -Wl,-z,nostart-stop-gc"
    sources = [(p, "-O2 -ftrivial-auto-var-init=zero -UWASM_RT_STACK_DEPTH_COUNT -DWASM_RT_NONCONFORMING_UNCHECKED_STACK_EXHAUSTION=1") for p in sorted((prepared / "chunks").glob("*.c"))]
    sources += [(ROOT / u, host_opt + (" -DDHD_PGO_GENERATE=1" if pgo == "generate" and u == "port/vita/host_vita.c" else "") + (" -fno-lto" if lto and u == "port/host64/fiber_arm32.c" else "")) for u in UNITS]
    sources += [(prepared / "imports_gen.c", f"-O2 -include {ROOT}/port/vita/thread_self.h"), (arm / "arm_tables.c", "-O2"), (runtime / "wasm-rt-impl.c", f"-O2 -I{ROOT}/port/vita/include")]
    cc, llvm = f"{env['VITASDK']}/bin/arm-vita-eabi-gcc", pathlib.Path(env["CLANG"]).parent
    lines = [f"cc = {cc}", f"objcopy = {env['VITASDK']}/bin/arm-vita-eabi-objcopy", f"flags = {flags}",
             "rule cc", "  command = $cc -c $flags $opt -MMD -MF $out.d $in -o $out", "  depfile = $out.d", "  deps = gcc",
             # the core's recompiled functions give way to the ones compiled straight to ARM (build_arm.py)
             "rule chunk", "  command = $cc -c $flags $opt -MMD -MF $out.d $in -o $out && $objcopy --weaken $out", "  depfile = $out.d", "  deps = gcc",
             f"rule merge", f"  command = {llvm}/llvm-link $in -o $out.bc && {llvm}/opt '-passes=lto<O2>' -mcpu=cortex-a9 -mattr=+neon $out.bc -o $out.bc && "
             f"$cc {' '.join(ARM)} -O2 -femulated-tls -Xclang -disable-llvm-passes -x ir -c $out.bc -o $out",
             f"rule link", f"  command = $cc{link_extra} -Wl,-q,--gc-sections,--section-ordering-file=$order,--wrap=_lseek_r,--wrap=_exit,--wrap=memcmp,--wrap=getenv,--wrap=setenv,--wrap=unsetenv,-Map=$out.map @$out.rsp -o $out",
             "  rspfile = $out.rsp", "  rspfile_content = $in $libs"]
    objects, hot = [], []
    for source, opt in sources:
        o = OUT / "obj" / ((str(source.relative_to(ROOT)) if source.is_relative_to(ROOT) else source.name).replace("/", "_") + ".o")
        merged = source.is_relative_to(ROOT) and str(source.relative_to(ROOT)) in HOT_HOST
        (hot if merged else objects).append(str(o))
        lines += [f"build {o}: {'chunk' if source.parent.name == 'chunks' else 'cc'} {source}{f' | {ROOT}/build/wasm/vu1c.inc' if source.name == 'vu1_native.c' else ''}", f"  opt = {opt}"]
        if merged or source.name == "vu0_interp.c":
            # vu1_aot.inc stays at -O1 in vu0_interp.c (compile time); vu0_native and vu1_native compile at -O2
            opt_level = "-O1 -DPS2_VU1_NATIVE_EXTERNAL" if source.name == "vu0_interp.c" else "-O2 -flto -emit-llvm"
            lines += [f"  cc = {env['CLANG']}", f"  opt = {opt_level} -fno-math-errno --target=armv7a-none-eabihf -fno-short-enums -femulated-tls -D__vita__ -include stdint.h "
                      f"-isystem {env['VITASDK']}/arm-vita-eabi/include -idirafter {ROOT}/build/wasm " + " ".join(profile_flags() if pgo == "generate" else [])]   # vu0_aot.inc
    lines += [f"build {OUT}/hot.o: merge {' '.join(hot)}", f"  cc = {env['CLANG']}"]
    objects.append(f"{OUT}/hot.o")
    objects += (arm / "objects.txt").read_text().split()
    libs = "-Wl,--start-group " + " ".join("-l" + l for l in LIBS) + \
           " -lpng -Wl,--end-group -Wl,--whole-archive -lpthread -Wl,--no-whole-archive -lstdc++ -lm -lz"
    # the functions a race runs, side by side: they were spread over 16 MB of code, on 693 of its 4 KiB pages. The
    # list is from the console's own profile (DHD_VITA_PROF=1), the busiest first
    order = OUT / "order.ld"
    names = (ROOT / "port/vita/hot_functions.txt").read_text().split()
    runs = profile_runs()   # then the rest of what the profile's races ran, the most called first: they lay among 14 MB
    names += sorted((f"w2c_core_{n}" for n in runs if runs[n] and f"w2c_core_{n}" not in set(names)), key=lambda n: -runs[n.removeprefix("w2c_core_")])
    order.write_text(".text : {\n" + "".join(
        f"  *port_vita_gxm_render.c.o(.text.draw)\n" if n == "draw" else f"  *(.text.{n} .text.hot.{n})\n" for n in names
    ) + "  *(.text.hot.*)\n}\n")
    lines += [f"build {OUT}/game.elf: link {' '.join(objects)} | {order}", f"  libs = {libs}", f"  order = {order}"]
    (OUT / "build.ninja").write_text("\n".join(lines) + "\n")
    subprocess.run(["ninja", "-C", str(OUT), *sys.argv[1:]], check=True)
    if code_gap(OUT / "game.elf") < 0x2000:   # vita-elf-create puts the module's tables there; which build has room is chance
        order.write_text(order.read_text().replace(".text : {\n", ".text : {\n  . += 0x4000;\n", 1))
        subprocess.run(["ninja", "-C", str(OUT), *sys.argv[1:]], check=True)
    pack(f"{env['VITASDK']}/bin/")


if __name__ == "__main__":
    main()

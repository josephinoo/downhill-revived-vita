"""The core's units compiled straight to ARM (arm_pass.cpp, finding 299): build/vita/arm/*.o define wasm2c's functions
over again, and build_vita.py makes the recompiled ones weak. Runs after build_wasm.py and build_host64.py's
prepare step, whose sources, link map and headers it reads. report.txt lists what stayed in the core, and why."""
import collections, hashlib, os, pathlib, re, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "port/tools"))
import build_wasm as wasm, eefloat, wasm_retail_names
OUT, WASM = ROOT / "build/vita/arm", ROOT / "build/wasm"
LLVM = pathlib.Path(os.environ["CLANG"]).parent
LETTER = {"void": "v", "u32": "i", "u64": "l", "f32": "f", "f64": "d"}
NATIVE = {"runtime/vu0_interp.c"}   # vu0_native.c
PASSES = "function(indirectbr-expand),always-inline,function(sroa,early-cse),dhd-arm,verify"
ARM = ["--target=thumbv7a-none-eabihf", "-mcpu=cortex-a9", "-mfpu=neon", "-mfloat-abi=hard", "-mthumb", "-ffp-contract=off",
       "-ffunction-sections", "-fdata-sections", "-fno-short-enums", "-w",
       "-mllvm", "-trap-unreachable", "-mllvm", "-no-trap-after-noreturn"]   # not on into the next function
# written by hand in place of the recompiled ones, or of the decompiled ones with VU0 assembly (DHD_ARM_OLD=func_0021B8A8,...: those, to compare)
BY_HAND = {"func_0021B8A8": "scene_walk.c", "func_00213C08": "hit_mesh.c", "func_00213658": "hit_triangle.c",
           "func_00220DA0": "light_at.c", "func_0022B708": "particles.c", "func_0022B028": "particles_fade.c",
           "func_002628A0": "curve_smooth.c", "func_002627A0": "curve_even.c",
           "func_00221888": "turn_back.c", "func_00212500": "into_space.c"}
HOT_UNITS = set()
MERGED = set()   # the units the race runs most, optimised as one (merge)
PROFILE = ROOT / "port/vita/core.profdata"   # pgo_profile.py made it from a training version's race


def profile_flags():
    """DHD_VITA_PGO: generate counts what runs (pgo.inc), off leaves the profile out."""
    mode = os.environ.get("DHD_VITA_PGO", "use")
    names = ["-mllvm", "-static-func-full-module-prefix=false"]
    if mode == "generate":
        return ["-fprofile-generate", "-mllvm", "-disable-vp", *names]
    return [f"-fprofile-use={PROFILE}", *names] if mode == "use" and PROFILE.exists() else []


MERGE_RUNS = 20000   # calls in the profile's races


def profile_runs():
    """How often the profile's races called each of the core's functions."""
    if os.environ.get("DHD_VITA_PGO", "use") != "use" or not PROFILE.exists():
        return {}
    text = run([LLVM / "llvm-profdata", "merge", "-text", PROFILE, "-o", "/dev/stdout"], check=True).stdout
    return {plain(name): int(first) for name, first in
            re.findall(r"^w2c_core_(\w+)\n# Func Hash:\n\d+\n# Num Counters:\n\d+\n# Counter Values:\n(\d+)$", text, re.M)}


def merge(parts):
    """The hot units as one object: a small function called from another unit goes into its caller."""
    whole, obj = OUT / "merged.bc", OUT / "merged.o"
    for step in ([LLVM / "llvm-link", *parts, "-o", whole],
                 [LLVM / "opt", "-passes=lto<O2>", "-mcpu=cortex-a9", "-mattr=+neon", whole, "-o", whole],
                 [LLVM / "clang", *ARM, "-O2", "-Xclang", "-disable-llvm-passes", "-x", "ir", "-c", whole, "-o", obj]):
        p = run(step)
        if p.returncode:
            sys.exit("merge: " + p.stderr[-1500:])
    return obj


def run(args, **more):
    return subprocess.run([str(a) for a in args], capture_output=True, text=True, **more)


def signature(ret, args):
    return LETTER.get(ret, "?") + "".join(LETTER.get(a.strip(), "?") for a in args.split(",")[1:])


def plain(name):
    """The name wasm2c wrote this one for ("a__b" is a_0x5Fb there), or its own where that is no C name."""
    before = re.sub(r"0x([0-9A-F]{2})", lambda m: chr(int(m[1], 16)), name)
    return before if re.fullmatch(r"\w+", before) else name


def table(prepared):
    # ps2asm.c's own for these units (PS2_VITA_ARM): the core, compiled without them, has none
    lines, tables, core_funcs = ["f ps2_vita_io_address ii", "f ps2_vita_io_load ii"], {}, set()
    for name, kind in (("chunks/core-impl.h", "core"), ("core.h", "env")):
        for ret, f, args in re.findall(rf"^(\w+) w2c_{kind}_(\w+)\(([^)]*)\);", (prepared / name).read_text(), re.M):
            lines.append(f"{'f' if kind == 'core' else 'e'} {plain(f)} {signature(ret, args)}")
            if kind == "core":
                core_funcs.add(plain(f))
            if plain(f) != f and kind == "core":
                lines.append(f"x {plain(f)} {f}")
    for chunk in (prepared / "chunks").glob("*.c"):
        for n, ret, args in re.findall(r"CALL_INDIRECT\(instance->w2c_T(\d+), (\w+) \(\*\)\(([^)]*)\)", chunk.read_text()):
            tables[signature(ret, args)] = n
    lines += [f"t {s} {n}" for s, n in sorted(tables.items())]
    # where the function table has each function, for the code that takes a function's address
    code = "".join(p.read_text() for p in (prepared / "chunks").glob("core_module.c"))
    segment, first = re.search(r"funcref_table_init\(&instance->w2c_0x5F_indirect_function_table, (\w+), \d+, (\d+)u, 0,", code).groups()
    entries = re.search(re.escape(segment) + r"\[\] = \{\n(.*?)\n\};", code, re.S)[1].splitlines()
    places = collections.defaultdict(list)
    for n, entry in enumerate(entries):
        for f in re.findall(r"\(wasm_rt_function_ptr_t\)(?:wrap_)?w2c_core_(\w+)", entry):
            places[plain(f)].append(int(first) + n)
    lines += [f"i {f} {at[0]}" for f, at in places.items() if len(at) == 1]
    unit, common = "", collections.defaultdict(set)
    code_count, code_unit = collections.Counter(), {}
    for row in (WASM / "dhd.map").read_text().splitlines():
        cm = re.match(r"\s*-\s+[0-9a-f]+\s+[0-9a-f]+\s+.*/build/wasm/obj/(.+?)\.o:\(([^)]+)\)$", row)
        if cm:
            code_count[cm[2]] += 1
            code_unit[cm[2]] = cm[1]
        m = re.match(r" *([0-9a-f]{8}) +\S+ +\S+ (\s*)(.*)$", row)
        if not m:
            continue
        if ":(" in m[3]:
            unit = m[3].split(":(")[0].partition("/build/wasm/obj/")[2].removesuffix(".o")
        elif re.fullmatch(r"[\w.$]+", m[3]) and m[1] != "00000000":
            lines.append(f"d {unit}|{m[3]} {m[1]}")
            common[m[3]].add(m[1])
    lines += [f"d |{n} {min(at)}" for n, at in common.items() if len(at) == 1]
    lines += [f"l {code_unit[fn]}|{fn} 1" for fn, n in code_count.items() if n == 1 and fn in core_funcs]
    hot = {n.removeprefix("w2c_core_") for n in (ROOT / "port/vita/hot_functions.txt").read_text().split()}
    HOT_UNITS.clear()
    HOT_UNITS.update(code_unit[fn] for fn in hot if fn in code_unit)
    MERGED.clear()
    MERGED.update(code_unit[fn] for fn, runs in profile_runs().items() if runs >= MERGE_RUNS and fn in code_unit)
    calls = "".join(f"""wasm_rt_function_ptr_t *arm_table_{n}(w2c_core *core, u32 at)
{{
    if (at >= core->w2c_T{n}.size || !core->w2c_T{n}.data[at].func) {{
        fprintf(stderr, "arm: no function %u in table {n} (from %p)\\n", (unsigned)at, __builtin_return_address(0));
        wasm_rt_trap(WASM_RT_TRAP_CALL_INDIRECT);
    }}
    return &core->w2c_T{n}.data[at].func;
}}
""" for n in sorted(set(tables.values()), key=int))
    wasm.write(str(OUT / "arm_tables.c"), f"""/* made by port/vita/build_arm.py: the core's indirect calls */
#include <stddef.h>
#include <stdio.h>
#include "core.h"
_Static_assert(offsetof(w2c_core, w2c_env_instance) == 0 && offsetof(w2c_core, w2c_0x5F_stack_pointer) == 4 &&
               offsetof(wasm_rt_funcref_t, module_instance) - offsetof(wasm_rt_funcref_t, func) == 8, "arm_pass.cpp");
{calls}""")
    return lines


def float_shim():
    """The units' float helpers without wasm's detour through doubles: the console's own FPU rounds toward zero and
    flushes denormals, as the EE's does, in the mode the game's threads run in (host_vita.c). shortcut: an addition
    keeps all its guard bits, not the EE's one, so a sum can be a bit off in its last place; DHD_ARM_EXACT=1 is the
    wasm core's own arithmetic, to compare with it."""
    text = (pathlib.Path(wasm.SHIM) / "ee_native_float_shim.h").read_text()
    if not os.environ.get("DHD_ARM_EXACT"):
        for name, op in (("fadd", "+"), ("fsub", "-"), ("fmul", "*")):
            text, n = re.subn(rf"(float ps2_native_{name}\(float a, float b\)\n)\{{.*\}}\n", rf"\1{{ return a {op} b; }}\n", text)
            assert n == 1, name
    (OUT / "float").mkdir(parents=True, exist_ok=True)
    (OUT / "float/ee_native_float_shim.h").write_text(text)
    return text


def linked(source):
    """The source the object was made from last: build_wasm.py's abi stage compiles a changed copy of some."""
    copy = source.with_name(source.stem + ".abi" + source.suffix)
    return copy if copy.exists() else source


def units():
    front = ["-S", "-emit-llvm", "-Xclang", "-disable-llvm-passes"]
    base = [f for f in wasm.BASE if f != "-c"] + front + ["-DPS2_VITA_ARM"] + ["-DPS2_VITA_EXACT"] * bool(os.environ.get("DHD_ARM_EXACT"))
    game = ["-I", wasm.PORT_OUT + "/include", "-I", wasm.INC_OUT, "-I", str(ROOT / "include"), "-I", wasm.SHIM, "-DPS2_ASM_DIRECT",
            "-include", str(OUT / "float/ee_native_float_shim.h")]
    port = ["-I", wasm.PORT_OUT + "/runtime", "-I", wasm.PORT_OUT + "/include", "-I", wasm.INC_OUT, "-I", wasm.SHIM]
    for p in sorted(pathlib.Path(wasm.SRC_OUT).rglob("*.c*")):
        if ".abi." in p.name:
            continue
        name = "func_" + p.stem
        if name in BY_HAND and name not in os.environ.get("DHD_ARM_OLD", "") and not (WASM / "recomp" / (name + ".c")).exists():
            yield "src/" + str(p.relative_to(wasm.SRC_OUT)), ROOT / "port/vita" / BY_HAND[name], base + port, False
            continue
        cpp = p.suffix != ".c"
        yield "src/" + str(p.relative_to(wasm.SRC_OUT)), p, base + (wasm.OPT_LANG_CPP if cpp else wasm.OPT_LANG_C) + game, True
    for p in sorted((WASM / "recomp").glob("*.c")):
        if ".abi." in p.name:
            continue
        by_hand = ROOT / "port/vita" / BY_HAND[p.stem] if p.stem in BY_HAND and p.stem not in os.environ.get("DHD_ARM_OLD", "") else p
        yield "recomp/" + p.name, by_hand, base + port, False
    for name in ("intra.c", "thunks.c"):
        yield "abi/" + name, WASM / "abi" / name, base, False
    for u in wasm.MODULE_UNITS:
        if u in NATIVE:
            continue
        more = ["-DPS2_ASM_AOT", "-I", str(WASM)] if u == "runtime/ps2asm.c" else []
        if u not in ("runtime/libc_shims.c", "runtime/wasi_adapter.c"):
            more.append("-fbuiltin")
        yield "port/" + u, pathlib.Path(wasm.PORT_OUT) / u, base + wasm.port_include(None) + more, False


def label_tables(ir):
    """A table of labels (goto *table[i]) becomes the unit's own constant: LLVM numbers the labels when it turns the
    jump into a switch, and the core's table has the numbers of the core's compile."""
    for line, name in re.findall(r"^((@[\w.$]+) = .*\bblockaddress\(.*)$", ir, re.M):
        own = re.sub(r', section "[^"]*"', "", line.replace(" global ", " constant ", 1))
        ir = re.sub(re.escape(name) + r"(?![\w.$])", lambda _: name + ".labels", ir.replace(line, own))
    return ir


def compile_unit(job):
    unit, source, front, game = job
    obj = OUT / (re.sub(r"\W", "_", unit) + ".o")
    p = run([LLVM / "clang", *front, linked(source), "-o", "-"])
    if p.returncode:
        return unit, None, [], "front: " + p.stderr[-300:]
    ir = label_tables(p.stdout)
    if game:
        ir = wasm.fmul_rewrite(eefloat.rewrite(wasm.align_aggregate_allocas(ir))[0])
    env = {**os.environ, "DHD_ARM_TABLE": str(OUT / "table.txt"), "DHD_ARM_UNIT": unit, "DHD_ARM_REPORT": "1"}
    mangled = sorted(set(re.findall(r"@(_Z\w+)", ir)))
    if mangled:   # the names wasm_retail_names.py gives them
        plain = run([LLVM / "llvm-cxxfilt"], input="\n".join(mangled)).stdout.splitlines()
        mine = obj.with_suffix(".table")
        mine.write_text(TABLE + "".join(f"m {m} {wasm_retail_names.retail_name(n)}\n" for m, n in zip(mangled, plain) if wasm_retail_names.retail_name(n)))
        env["DHD_ARM_TABLE"] = str(mine)
    p = run([LLVM / "opt", f"-load-pass-plugin={OUT / 'arm_pass.dylib'}", f"-passes={PASSES}", "-S"],
            input=ir, env=env)
    if mangled:
        mine.unlink()
    if p.returncode:
        return unit, None, [], "pass: " + (p.stderr[:900] if "Stack dump" not in p.stderr else p.stderr[:300] + p.stderr[p.stderr.index("Stack dump"):][200:1500])
    rows = [r.split("\t") for r in p.stderr.splitlines() if r.startswith(("arm\t", "core\t"))]
    if not any(r[0] == "arm" for r in rows):
        obj.unlink(missing_ok=True)
        return unit, None, rows, ""
    opt = "-O2" if PROFILE.exists() or unit.startswith("port/") or unit in HOT_UNITS else "-Os"   # the profile says what is cold
    if unit in MERGED:
        obj.unlink(missing_ok=True)
        obj = obj.with_suffix(".bc")
        opt = ["-O2", "-flto", "-emit-llvm"]
    else:
        opt = [opt]
    p = run([LLVM / "clang", *ARM, *opt, *profile_flags(), "-x", "ir", "-c", "-", "-o", obj], input=p.stdout)
    return (unit, None, rows, "back: " + p.stderr[-400:]) if p.returncode else (unit, obj, rows, "")


def main():
    global TABLE
    OUT.mkdir(parents=True, exist_ok=True)
    prepared = max((p for p in ROOT.glob("build/host64-*") if (p / "chunks").is_dir()), key=lambda p: (p / "prepared.json").stat().st_mtime)
    TABLE = "\n".join(table(prepared)) + "\n"
    source = pathlib.Path(__file__).with_name("arm_pass.cpp")
    key = hashlib.sha256(b"".join([" ".join(profile_flags()).encode(), PROFILE.read_bytes() if PROFILE.exists() else b"", pathlib.Path(__file__).read_bytes(), source.read_bytes(), *(source.with_name(n).read_bytes() for n in ("vec.h", "walk_ahead.h", *sorted(BY_HAND.values()))), os.environ.get("DHD_ARM_OLD", "").encode(), TABLE.encode(), float_shim().encode(), (WASM / "dhd_core.wasm").read_bytes(),
                                   # all of the port's sources and the game's as patched: what is there for PS2_VITA_ARM only leaves dhd_core.wasm as it was
                                   *(p.read_bytes() for p in sorted(p for p in pathlib.Path(wasm.PORT_OUT).rglob("*") if p.suffix in (".c", ".h", ".inc"))
                                     + sorted((WASM / "recomp").glob("*.c"))
                                     + sorted(pathlib.Path(wasm.SRC_OUT).rglob("*.c*")))])).hexdigest()
    if (OUT / "key").exists() and (OUT / "key").read_text() == key:
        print("arm: up to date")
        return
    (OUT / "key").unlink(missing_ok=True)
    (OUT / "table.txt").write_text(TABLE)
    plugin = run([LLVM / "clang++", "-shared", "-fPIC", "-O1", *run([LLVM / "llvm-config", "--cxxflags"]).stdout.split(), "-w",
                  *(["-undefined", "dynamic_lookup"] if sys.platform == "darwin" else []), source, "-o", OUT / "arm_pass.dylib"])
    if plugin.returncode:
        sys.exit(plugin.stderr[-2000:])
    with ThreadPoolExecutor(int(os.environ.get("DHD_JOBS", "6"))) as pool:
        done = list(pool.map(compile_unit, [j for j in units() if re.search(os.environ.get("DHD_ARM_ONLY", ""), j[0])]))
    objects = [str(o) for _, o, _, _ in done if o and o.suffix == ".o"]
    parts = [o for _, o, _, _ in done if o and o.suffix == ".bc"]
    if parts:
        objects.append(str(merge(parts)))
        print("arm: %d units merged" % len(parts))
    (OUT / "objects.txt").write_text("\n".join(objects) + "\n")
    count, why = collections.Counter(), collections.Counter()
    with open(OUT / "report.txt", "w") as f:
        for unit, _, rows, error in done:
            if error:
                f.write(f"{unit}\tFAILED\t{error!r}\n"); count["units failed"] += 1
            for kind, name, reason in rows:
                count[kind] += 1
                if kind == "core":
                    why[re.sub(r"(calls|data|signature:) .*", r"\1 ...", reason)] += 1
                f.write(f"{unit}\t{kind}\t{name}\t{reason}\n")
    left = [f"{name}: {reason}" for _, _, rows, _ in done for kind, name, reason in rows if kind == "core" and name in BY_HAND]
    if left:   # the recompiled one would run in its place, without a word
        sys.exit("arm: written by hand but not used: " + "; ".join(left))
    if count["units failed"]:   # they would run from the core, several times slower, without a word
        sys.exit("arm: units failed: " + "; ".join(f"{u}: {e[-300:]}" for u, _, _, e in done if e))
    print("arm:", dict(count), "| stayed in the core:", why.most_common(8))
    if not os.environ.get("DHD_ARM_ONLY"):
        (OUT / "key").write_text(key)


if __name__ == "__main__":
    main()

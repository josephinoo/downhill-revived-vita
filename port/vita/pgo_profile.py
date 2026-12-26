"""Counters of a training version -> the profile build_vita.py uses (finding 299):
python port/vita/pgo_profile.py GAME.ELF PGO.COUNTS... OUT.profdata   (needs CLANG and VITASDK)

A raw profile (llvm/ProfileData/InstrProfData.inc) is a header, then the sections of the program: the functions'
records and names are in the ELF, only the counters are the run's."""
import os, pathlib, re, struct, subprocess, sys, tempfile

elf, *counts, out = sys.argv[1:]
llvm, vita = pathlib.Path(os.environ["CLANG"]).parent, os.environ["VITASDK"] + "/bin/arm-vita-eabi-"
image = pathlib.Path(elf).read_bytes()
table = subprocess.run([vita + "readelf", "-SW", elf], capture_output=True, text=True, check=True).stdout


def section(name):
    at, offset, size = (int(n, 16) for n in re.search(rf" __llvm_prf_{name} +\w+ +(\w+) (\w+) (\w+) ", table).groups())
    return at, image[offset:offset + size]


data_at, data = section("data")
names_at, names = section("names")
counters_at, zeros = section("cnts")
inc = (llvm.parent / "include/llvm/ProfileData/InstrProfData.inc").read_text()
version = int(re.search(r"#define INSTR_PROF_RAW_VERSION (\d+)", inc)[1])
fields = re.findall(r"^INSTR_PROF_RAW_HEADER\(uint64_t, (\w+),", inc, re.M)
record = 48   # INSTR_PROF_DATA in a 32-bit program
assert len(data) % record == 0, (len(data), record)
with tempfile.TemporaryDirectory() as tmp:
    raws = []
    for n, path in enumerate(counts):
        counters = pathlib.Path(path).read_bytes()
        assert len(counters) == len(zeros), "counters of another build"
        values = {"Magic": int.from_bytes(b"\xfflprofR\x81", "big"), "Version": version | 1 << 56, "NumData": len(data) // record,
                  "NumCounters": len(counters) // 8, "NamesSize": len(names), "CountersDelta": (counters_at - data_at) & 0xFFFFFFFF,
                  "NamesDelta": names_at, "ValueKindLast": 2}
        raw = b"".join(struct.pack("<Q", values.get(f, 0)) for f in fields) + data + counters + names + bytes(-len(names) % 8)
        raws.append(pathlib.Path(tmp) / f"{n}.profraw")
        raws[-1].write_bytes(raw)
    text = subprocess.run([llvm / "llvm-profdata", "merge", "-text", *raws, "-o", f"{tmp}/a"], check=True) and pathlib.Path(tmp, "a").read_text()
    text = re.sub(r"^/.*/([^/;]+;)", r"\1", text, flags=re.M)   # as -static-func-full-module-prefix=false: no machine's paths
    pathlib.Path(tmp, "b").write_text(text)
    subprocess.run([llvm / "llvm-profdata", "merge", f"{tmp}/b", "-o", out], check=True)
subprocess.run([llvm / "llvm-profdata", "show", "--topn=12", out], check=True)

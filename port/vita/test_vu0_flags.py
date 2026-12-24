"""Checks PS2_VU0_NO_STICKY (port/runtime/vu0_interp.c): the VU0 programs leave the same registers and memory with
and without it, but for the two sticky status bits nothing reads. Runs every program, as its native routine and as
compiled, on random states. Needs clang, SIMDE_DIR, assets/vutext.bin and the generated build/wasm/vu*.inc files."""
import os, pathlib, struct, subprocess, sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "port/tools"))
OUT = ROOT / "build/vita/vu0-flags"
DRIVER = r"""
#include "ps2asm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
uintptr_t guest_base;
unsigned host_fp_csr(void) { return 0xFFC0; }
void host_fp_set_csr(unsigned csr) { (void)csr; }
uint64_t host_cycles(void) { return 0; }
void host_vu1_file(uint32_t address) { (void)address; }
static unsigned rng = 81257;
static unsigned next(void) { rng = rng * 1664525u + 1013904223u; return rng ^ (rng >> 15); }
static unsigned value(void)
{
    static const unsigned edges[] = {0, 0x80000000, 1, 0x80000001, 0x7fffff, 0x800000, 0x80800000, 0x7f7fffff,
                                     0xff7fffff, 0x7f800000, 0xff800000, 0x7fffffff, 0xffffffff, 0x3f800000, 0xbf800000, 2};
    unsigned x = next();
    return x >> 16 & 3 ? next() % 0x20000000 + 0x30000000 + (x & 0x80000000) : edges[x >> 28];
}
static unsigned char vutext[1 << 20], code[4096];
int main(int argc, char **argv)
{
    FILE *f = fopen(argv[1], "rb"); fread(vutext, 1, sizeof vutext, f); fclose(f);
    f = fopen(argv[2], "rb"); fread(code, 1, sizeof code, f); fclose(f);
    ps2_vu_aot_load(vutext);
    for (int native = 0; native < 2; native++)
        for (int k = 3; k < argc; k++) {
            unsigned hash = 2166136261u;
            ps2_vu0_native_mode = native;
            for (int t = 0; t < 20000; t++) {
                static ps2_cpu c; static ps2_q128 memory[256];
                for (int i = 0; i < 128; i++) c.vf[i / 4].w[i % 4] = value();
                for (int i = 0; i < 4; i++) { unsigned x = value(); memcpy(&c.vacc[i], &x, 4); }
                for (int i = 0; i < 1024; i++) memory[i / 4].w[i % 4] = value();
                for (int i = 1; i < 16; i++) c.vi[i] = (uint16_t)next();
                for (int i = 0; i < 16; i++) c.vu0_ctrl[i] = next();
                c.vi[0] = 0; c.vu0_code = code; c.vu0_mem = memory;
                ps2_vu0_run(&c, (unsigned)strtoul(argv[k], 0, 16));
                c.vu0_ctrl[0] &= ~0xC0u; c.vu0_code = 0; c.vu0_mem = 0;
                const unsigned *w = (const unsigned *)&c;
                for (unsigned i = 0; i < sizeof c / 4; i++) hash = (hash ^ w[i]) * 16777619u;
                for (int i = 0; i < 1024; i++) hash = (hash ^ memory[i / 4].w[i % 4]) * 16777619u;
            }
            printf("%s %s %08x\n", native ? "routine" : "compiled", argv[k], hash);
        }
    printf("%llu %llu\n", ps2_vu0_native_runs, ps2_vu0_compiled_runs);
}
"""


def main():
    from vu0_aot import PACKAGE, entries
    from vu1_aot import program
    OUT.mkdir(parents=True, exist_ok=True)
    vutext = ROOT / "assets/vutext.bin"
    pairs, _ = program(vutext.read_bytes(), PACKAGE)
    image = bytearray(4096)
    for pc, words in pairs.items():
        struct.pack_into("<II", image, pc * 8, *words)
    (OUT / "code.bin").write_bytes(image)
    (OUT / "driver.c").write_text(DRIVER)
    said = []
    for name, flags in ("with", []), ("without", ["-DPS2_VU0_NO_STICKY"]):
        subprocess.run([os.environ.get("CLANG", "clang"), "-w", "-O2", "-std=gnu17", "-fno-strict-aliasing", "-fwrapv",
                        "-ffp-contract=off", "-DPS2_VU0_NATIVE", "-DPS2_VU0_COMPILED", *flags, *sys.argv[1:],
                        *(f"-I{ROOT / d}" for d in ("port/runtime", "port/include", "port/host", "build/wasm")),
                        f"-I{os.environ['SIMDE_DIR']}", str(ROOT / "port/runtime/vu0_interp.c"), str(OUT / "driver.c"),
                        "-o", str(OUT / name)], check=True)
        said.append(subprocess.run([str(OUT / name), str(vutext), str(OUT / "code.bin"), *(f"{e:x}" for e in entries(pairs))],
                                   check=True, capture_output=True, text=True).stdout.splitlines())
    wrong = [f"{a} | {b}" for a, b in zip(*said) if a != b]
    print(f"{len(said[0]) - 1} programs, runs {said[0][-1]}, {len(wrong)} differ", *wrong, sep="\n")
    if wrong or len(said[0]) != len(said[1]) or "0" in said[0][-1].split():
        raise SystemExit(1)


if __name__ == "__main__":
    main()

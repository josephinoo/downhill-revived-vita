"""ps2asm.c's NEON forms (PS2_VITA_ARM, finding 299) against the core's own, after build_wasm.py has made
ps2asm_aot.inc: python port/vita/test_ps2asm_native.py [TRIALS]
Every generated program of the game's inline assembly runs in both on the same registers and memory, ordinary numbers
and the VU's odd ones (exponent 255, denormals, zeros), on an ARM host that flushes denormals as the console does. The
state after must be the same word for word; an infinity counts as the largest number, a denormal as zero. The programs
of the EE's own FPU have the console's (build_arm.py's float_shim): ordinary numbers only, and close."""
import collections, os, pathlib, struct, subprocess, sys
ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / "build/vita/pass/ps2asm"
SOURCE = r"""
#include "ps2asm.c"
#include <setjmp.h>
#include <signal.h>
#include <sys/mman.h>
int ps2_vu0_run(ps2_cpu *c, unsigned a) { (void)c; (void)a; return 0; }
ps2_cpu *ps2_vu1_regs;
void (*ps2_vu1_regs_sync)(void);
unsigned host_fp_csr(void) { return 0; }
void host_fp_set_csr(unsigned v) { (void)v; }
static uint64_t seed;
static uint32_t next(void) { seed = seed * 6364136223846793005u + 1442695040888963407u; return (uint32_t)(seed >> 33); }
static uint32_t number(int odd)
{
    const uint32_t sign = next() << 31, mantissa = next() & 0x7fffff;
    if (odd) switch (next() % 8) {
    case 0: return sign;
    case 1: return sign | mantissa;                       /* a denormal */
    case 2: return sign | 0x7f800000 | mantissa;          /* exponent 255: a number to the VU */
    case 3: return sign | 0x7f7fffff;
    case 4: return sign | 0x3f800000;
    }
    return sign | (120 + next() % 16) << 23 | mantissa;
}
static sigjmp_buf out;
static void fault(int s) { (void)s; siglongjmp(out, 1); }
enum { ARENA = 1 << 16, PLACE = 4096 };
int main(int argc, char **argv)
{
    const int trials = atoi(argv[1]);
    uint8_t *arena = mmap((void *)0x7000000000, ARENA, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_ANON | MAP_PRIVATE, -1, 0);
    if (arena == MAP_FAILED) return 2;
    uint64_t fpcr; __asm__("mrs %0, fpcr" : "=r"(fpcr)); fpcr |= 1u << 24; __asm__("msr fpcr, %0" :: "r"(fpcr));
    signal(SIGSEGV, fault); signal(SIGBUS, fault);
    for (unsigned i = 0; i < sizeof aot_programs / sizeof *aot_programs; i++) for (int t = 0; t < trials; t++) {
        seed = i * 7919u + (unsigned)t * 104729u + 1;
        const int odd = t & 1;
        for (unsigned k = 0; k < ARENA / 4; k++) ((uint32_t *)arena)[k] = number(odd);
        uint8_t *const mem0 = (uint8_t *)ps2.vu0_mem, *const code = ps2.vu0_code;
        for (unsigned k = 0; k < sizeof ps2 / 4; k++) ((uint32_t *)&ps2)[k] = number(odd);
        ps2.vu0_mem = (ps2_q128 *)mem0; ps2.vu0_code = code;
        ps2.vf[0] = (ps2_q128){.f = {0, 0, 0, 1}}; memset(&ps2.gpr[0], 0, 16);
        for (unsigned k = 0; k < 1024; k++) ((uint32_t *)mem0)[k] = number(odd);
        for (unsigned k = 1; k < 64; k++) ps2.gpr[k].d[0] = (uintptr_t)arena + PLACE + (next() % 3000) * (next() % 4 ? 16 : 4);
        ps2_op ops[32];
        for (unsigned k = 0; k < 32; k++) ops[k] = (ps2_op){arena + PLACE + (next() % 3000) * 16, 16};
        Prog p = {.tmpl = "test"};
        uint32_t skipped = 0;
        for (int k = 0; k < aot_programs[i].n; k++) if (aot_programs[i].ins[k].op >= F_ADD && aot_programs[i].ins[k].op <= F_MSUB) skipped = 2;
        if (skipped && odd) skipped = 1;
        if (skipped == 1 || sigsetjmp(out, 1)) skipped = 1; else aot_programs[i].run(&p, ops);
        ps2.vu0_mem = 0; ps2.vu0_code = 0;
        fwrite(&skipped, 4, 1, stdout); fwrite(&ps2, sizeof ps2, 1, stdout); fwrite(mem0, 4096, 1, stdout); fwrite(arena, ARENA, 1, stdout);
        ps2.vu0_mem = (ps2_q128 *)mem0; ps2.vu0_code = code;
    }
    fprintf(stderr, "%zu %zu", sizeof aot_programs / sizeof *aot_programs, 4 + sizeof ps2 + 4096 + ARENA);
    return 0;
}
"""


def main():
    trials = int(sys.argv[1]) if len(sys.argv) > 1 else 24
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / "test.c").write_text(SOURCE)
    for name in ("xmmintrin.h", "emmintrin.h"):
        (OUT / name).write_text('#define SIMDE_ENABLE_NATIVE_ALIASES\n#include "simde/x86/sse2.h"\n')
    simde = os.environ.get("SIMDE_DIR") or str(pathlib.Path.home() / "DevCaches/simde-src")

    def built(name, *flags):
        exe = OUT / name
        subprocess.run([os.environ.get("CLANG", "clang"), "-O2", "-w", "-ffp-contract=off", "-fno-strict-aliasing", "-DPS2_ASM_AOT", *flags,
                        "-I", str(OUT), "-I", str(ROOT / "port/runtime"), "-I", str(ROOT / "build/wasm"), "-I", simde, str(OUT / "test.c"), "-o", str(exe)], check=True)
        return exe

    jobs = [subprocess.Popen([built(*n), str(trials)], stdout=open(OUT / (n[0] + ".bin"), "wb"), stderr=subprocess.PIPE, text=True)
            for n in (("exact",), ("native", "-DPS2_VITA_ARM"))]
    said = [j.communicate()[1] for j in jobs]
    assert all(j.returncode == 0 for j in jobs) and said[0] == said[1], said
    programs, size = map(int, said[0].split())
    skipped, wrong, words = 0, collections.Counter(), 0
    first = {}
    with open(OUT / "exact.bin", "rb") as a, open(OUT / "native.bin", "rb") as b:
        for i in range(programs):
            for t in range(trials):
                x, y = a.read(size), b.read(size)
                assert x[0] == y[0], f"program {i}: only one faults"
                if x[0] == 1:
                    skipped += 1
                    continue
                words += size // 4
                if x == y:
                    continue
                for at, (u, v) in enumerate(zip(struct.unpack(f"<{size // 4}I", x), struct.unpack(f"<{size // 4}I", y))):
                    if u == v:
                        continue
                    canon = [w & 1 << 31 | 0x7f7fffff if w & 0x7fffffff == 0x7f800000 else 0 if not w & 0x7f800000 else w for w in (u, v)]
                    if canon[0] != canon[1]:
                        if x[0] == 2:
                            f, g = (struct.unpack("<f", struct.pack("<I", w))[0] for w in canon)
                            if abs(f - g) <= 1e-4 * max(abs(f), abs(g), 1e-3):
                                continue
                        wrong[i, t & 1] += 1
                        first.setdefault((i, t & 1), (t, at * 4 - 4, f"{u:08x} {v:08x}"))
    for key, n in sorted(wrong.items()):
        print("program", key[0], "odd" if key[1] else "ordinary", n, "words, first at trial, byte, exact, native:", *first[key])
    for name in ("exact.bin", "native.bin"):
        (OUT / name).unlink()
    print(f"ps2asm: {programs} programs, {trials} trials each, {skipped} runs skipped (an address the test cannot give), {len(wrong)} differ")
    return bool(wrong)


if __name__ == "__main__":
    sys.exit(main())

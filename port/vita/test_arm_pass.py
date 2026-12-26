"""arm_pass.cpp's traps (finding 299), after a build: python port/vita/test_arm_pass.py
A structure with a 16-byte quantity keeps the game's size and offsets, a table of labels jumps somewhere,
and a string literal can be written."""
import os
import re

import build_arm as arm

SOURCE = r"""
typedef unsigned int Quad __attribute__((mode(TI)));
typedef struct { Quad at; int rest[2]; } Particle;           /* 32 bytes in the game, 24 by ARM's rules */
extern Particle D_0067E180[];
int stride(int slot) { return D_0067E180[slot].rest[1]; }
void upper(char *text);
int literal(int x) { upper("mega"); return x; }
static int helper(int x) { return x + 7; }
static int hidden(int x) { return x + 9; }
int use_static(int x) { return helper(x) + hidden(x); }
int labels(int which)
{
    static const void *table[3] = {&&a, &&b, &&c};
    goto *table[which];
a:  return 11;
b:  return 22;
c:  return 33;
}
"""


def main():
    front = [f for f in arm.wasm.BASE if f != "-c"] + ["-S", "-emit-llvm", "-Xclang", "-disable-llvm-passes"]
    ir = arm.run([arm.LLVM / "clang", *front, "-x", "c", "-", "-o", "-"], input=SOURCE).stdout
    table = arm.OUT / "test_table.txt"
    table.write_text("f stride ii\nf labels ii\nf literal ii\nf upper vi\nf helper ii\nf use_static ii\nl test|helper 1\n")
    p = arm.run([arm.LLVM / "opt", f"-load-pass-plugin={arm.OUT / 'arm_pass.dylib'}", f"-passes={arm.PASSES}", "-S"],
                input=arm.label_tables(ir), env={**os.environ, "DHD_ARM_TABLE": str(table), "DHD_ARM_UNIT": "test"})
    table.unlink()
    assert p.returncode == 0, p.stderr[:800]
    code = arm.run([arm.LLVM / "clang", "-O2", *arm.ARM, "-x", "ir", "-S", "-", "-o", "-"], input=p.stdout).stdout
    assert re.search(r"lsl #5|lsls\s+r\d+, r\d+, #5", code) and not re.search(r"#24\b", code), "the structure's size:\n" + code
    assert all(n in p.stdout for n in ("11", "22", "33")) and "indirectbr" not in p.stdout, "the label table:\n" + p.stdout
    assert re.search(r"\.section\s+\.data\.own[^\n]*\n(?:[^\n]*\n){0,6}[^\n]*mega", code), "a literal in read-only memory:\n" + code
    assert "define i32 @w2c_core_helper(" in p.stdout and "define internal i32 @hidden.arm(" in p.stdout, "local export:\n" + p.stdout
    rsrc = "extern struct { unsigned gpr[32]; } ps2; void rc_test(unsigned *p) { ps2.gpr[1] = 1; *p = 2; ps2.gpr[1] = 3; }"
    rir = arm.run([arm.LLVM / "clang", *front, "-x", "c", "-", "-o", "-"], input=rsrc).stdout
    table.write_text("f rc_test vi\nd |ps2 10000\n")
    rp = arm.run([arm.LLVM / "opt", f"-load-pass-plugin={arm.OUT / 'arm_pass.dylib'}", f"-passes={arm.PASSES}", "-S"],
                 input=arm.label_tables(rir), env={**os.environ, "DHD_ARM_TABLE": str(table), "DHD_ARM_UNIT": "recomp/test"})
    # a register chosen by an index is one of ps2's too: marked as guest memory, its store passed a load of ps2
    isrc = "extern struct { unsigned gpr[32]; } ps2; void rc_test(unsigned n) { ps2.gpr[n] = 1; }"
    iir = arm.run([arm.LLVM / "clang", *front, "-x", "c", "-", "-o", "-"], input=isrc).stdout
    ip = arm.run([arm.LLVM / "opt", f"-load-pass-plugin={arm.OUT / 'arm_pass.dylib'}", f"-passes={arm.PASSES}", "-S"],
                 input=arm.label_tables(iir), env={**os.environ, "DHD_ARM_TABLE": str(table), "DHD_ARM_UNIT": "recomp/test"})
    assert ip.returncode == 0 and "store i32 1" in ip.stdout and not re.search(r"store i32 1,.*!noalias", ip.stdout), "indexed ps2:\n" + ip.stdout
    # an indexed access into the contiguous module block [0x70000000, 0x78000000) loads vita_pages[0x1C0] directly (no lshr 22)
    msrc = "extern short mod_ram[65536]; int mod_read(int n) { return mod_ram[n]; }"
    mir = arm.run([arm.LLVM / "clang", *front, "-x", "c", "-", "-o", "-"], input=msrc).stdout
    table.write_text("f mod_read ii\nd |mod_ram 70820000\n")
    mp = arm.run([arm.LLVM / "opt", f"-load-pass-plugin={arm.OUT / 'arm_pass.dylib'}", f"-passes={arm.PASSES}", "-S"],
                 input=arm.label_tables(mir), env={**os.environ, "DHD_ARM_TABLE": str(table), "DHD_ARM_UNIT": "test"})
    assert mp.returncode == 0 and "lshr" not in mp.stdout and "i32 1792" in mp.stdout, "module contiguous:\n" + mp.stdout
    table.unlink()
    assert rp.returncode == 0 and "!alias.scope" in rp.stdout and "!noalias" in rp.stdout, "recomp noalias:\n" + rp.stdout
    print("arm_pass: structure layout, label tables, literals, owned locals, module contiguous and recomp noalias OK")


if __name__ == "__main__":
    main()

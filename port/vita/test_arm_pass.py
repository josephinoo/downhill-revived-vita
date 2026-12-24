"""arm_pass.cpp's two layout traps (finding 299), after a build: python port/vita/test_arm_pass.py
A structure with a 16-byte quantity keeps the game's size and offsets, and a table of labels jumps somewhere."""
import os
import re

import build_arm as arm

SOURCE = r"""
typedef unsigned int Quad __attribute__((mode(TI)));
typedef struct { Quad at; int rest[2]; } Particle;           /* 32 bytes in the game, 24 by ARM's rules */
extern Particle D_0067E180[];
int stride(int slot) { return D_0067E180[slot].rest[1]; }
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
    table.write_text("f stride ii\nf labels ii\n")
    p = arm.run([arm.LLVM / "opt", f"-load-pass-plugin={arm.OUT / 'arm_pass.dylib'}", f"-passes={arm.PASSES}", "-S"],
                input=arm.label_tables(ir), env={**os.environ, "DHD_ARM_TABLE": str(table), "DHD_ARM_UNIT": "test"})
    table.unlink()
    assert p.returncode == 0, p.stderr[:800]
    code = arm.run([arm.LLVM / "clang", *arm.ARM, "-x", "ir", "-S", "-", "-o", "-"], input=p.stdout).stdout
    assert re.search(r"lsl #5|lsls\s+r\d+, r\d+, #5", code) and not re.search(r"#24\b", code), "the structure's size:\n" + code
    assert all(n in p.stdout for n in ("11", "22", "33")) and "indirectbr" not in p.stdout, "the label table:\n" + p.stdout
    print("arm_pass: structure layout and label tables OK")


if __name__ == "__main__":
    main()

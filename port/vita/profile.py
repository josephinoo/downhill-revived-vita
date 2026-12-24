"""profile.py prof.bin game.elf dhd.log [LINES]: the functions each thread was in (port/vita/profile.inc), and who called the
first ones. The log says where the console put prof_spin, so how far the program is from its addresses in the ELF."""
import bisect, collections, re, struct, subprocess, sys
data = open(sys.argv[1], "rb").read()
lines = int(sys.argv[4]) if len(sys.argv) > 4 else 25
table = []
for row in subprocess.run(["arm-vita-eabi-nm", "-n", sys.argv[2]], capture_output=True, text=True, check=True).stdout.splitlines():
    if len(row.split()) < 3:
        continue
    at, kind, name = row.split(maxsplit=2)
    if kind in "tTwW" and not name.startswith("$"):
        table.append((int(at, 16) & ~1, name))
starts = [at for at, _ in table]
end = starts[-1] + 65536
spin = int(re.search(r"spin at ([0-9a-f]+)", open(sys.argv[3], errors="replace").read())[1], 16) & ~1
moved = spin - next(at for at, called in table if called == "prof_spin")
def name(pc):
    pc -= moved
    i = bisect.bisect_right(starts, pc & ~1) - 1
    return table[i][1] if i >= 0 and pc < end else "(system)"
threads = collections.defaultdict(collections.Counter)
for thread, pc, lr in struct.iter_unpack("<3I", data[:len(data) // 12 * 12]):
    threads[thread][name(pc), name(lr)] += 1
for thread, both in sorted(threads.items()):
    total, one = sum(both.values()), collections.Counter()
    for (f, _), n in both.items():
        one[f] += n
    print(f"thread {thread & 255} in {'a race' if thread & 256 else 'the menus'}: {total} samples")
    for f, n in one.most_common(lines):
        callers = sorted(((m, c) for (g, c), m in both.items() if g == f and c != f), reverse=True)[:3]
        print(f"  {100 * n / total:5.1f}% {f}   <- " + ", ".join(f"{c} {100 * m / total:.1f}" for m, c in callers))

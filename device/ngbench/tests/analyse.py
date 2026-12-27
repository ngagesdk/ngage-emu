"""Turns ngbench results into cycles.

Usage: analyse.py results.txt [more results.txt]

For each timed test: cycles per loop iteration (timer 0 ticks x the bus's
divider, which the log's clock register gives: 4 on a NEM-4, 3 on a QD; without
one 4, or x D in a test whose name ends in @MHz/D) and per copy of the body, (iteration - 4) / copies, the loop's
subs + bne being 4 cycles. For each test, the registers after one iteration."""
import sys


def main(*files):
    seen = {}
    for name in files:
        bus = 4.0
        for line in open(name):
            f = line.split()
            if not f:
                continue
            if f[0] == "timer0" and " clock " in line:
                bus = float((int(line.split(" clock ")[1].split()[0], 16) >> 15 & 0x1F) + 1)
            elif f[0] == "T":
                test, copies, iters = f[1], int(f[2]), int(f[3])
                ticks = [int(x) for x in f[5:11]]
                seen.setdefault(test, {})["t"] = (copies, iters, ticks, bus)
            elif f[0] == "R":
                seen.setdefault(f[1], {})["r"] = f[2:]
    for test, d in seen.items():
        if "t" in d and d["t"][1]:
            copies, iters, ticks, bus = d["t"]
            k1, k2 = min(ticks[:3]), min(ticks[3:])
            div = float(test.rsplit("/", 1)[1]) if "@" in test else bus
            it = (k2 - k1) * div / iters
            spread = max(ticks[3:]) - k2
            print("%-20s iter %7.2f  per copy %6.3f  (spread %d ticks)" % (test, it, (it - 4) / copies, spread))
        elif "r" in d:
            print("%-20s regs %s" % (test, " ".join(d["r"])))


if __name__ == "__main__":
    main(*sys.argv[1:])

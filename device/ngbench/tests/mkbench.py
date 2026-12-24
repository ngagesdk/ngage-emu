"""Assembles an ngbench test list into the phone's bench.txt.

Usage: mkbench.py [--speeds speeds.txt] <tests.txt> <bench.txt> [first test]

Each line of tests.txt is one test:

    name copies iters [rN=value ...] :: setup; setup; ... :: body; body; ...

copies and iters are decimal, register values hex (B+offset: an address in
the scratch buffer, L+offset: one in the loop). The setup and body are ARM assembly, assembled with the
ngage-toolchain's llvm-mc (NGAGESDK). Lines starting with # are comments.

--speeds puts that file's "speed" lines before the tests: each test then runs
at every one of those clocks (see speeds.txt)."""
import os
import subprocess
import sys
import tempfile


def tool(name):
    return os.path.join(os.environ["NGAGESDK"], "llvm", "bin", name)


def assemble(src, tmp):
    if not src.strip():
        return []
    s = os.path.join(tmp, "t.s")
    o = os.path.join(tmp, "t.o")
    b = os.path.join(tmp, "t.bin")
    with open(s, "w") as f:
        f.write(".syntax unified\n.arm\n" + src.replace(";", "\n") + "\n")
    subprocess.run([tool("llvm-mc"), "-triple=armv4t-none-eabi", "-filetype=obj", "-o", o, s], check=True)
    relocs = subprocess.run([tool("llvm-readelf"), "-r", o], check=True, capture_output=True, text=True).stdout
    if "R_ARM" in relocs:
        sys.exit("code needs relocation (write a bl to a label as a .word): " + src)
    subprocess.run([tool("llvm-objcopy"), "-O", "binary", "-j", ".text", o, b], check=True)
    data = open(b, "rb").read()
    return [int.from_bytes(data[i:i + 4], "little") for i in range(0, len(data), 4)]


def main(*args):
    args, out = list(args), []
    if args[0] == "--speeds":
        out = [line.strip() for line in open(args[1]) if line.startswith("speed ")]
        args = args[2:]
    src, dst, first = args[0], args[1], args[2] if len(args) > 2 else None
    speeds = len(out)
    with tempfile.TemporaryDirectory() as tmp:
        for line in open(src):
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            head, setup, body = (part.strip() for part in line.split("::"))
            fields = head.split()
            name, copies, iters, regs = fields[0], int(fields[1]), int(fields[2]), fields[3:]
            if first:
                if name != first:
                    continue
                first = None
            sw = assemble(setup, tmp)
            bw = assemble(body, tmp)
            text = "%s %x %x %s" % (name, copies, iters, " ".join(regs))
            if sw:
                text += " setup=" + ",".join("%x" % w for w in sw)
            text += " body=" + ",".join("%x" % w for w in bw)
            out.append(text)
    with open(dst, "w", newline="\r\n") as f:
        f.write("\n".join(out) + "\n")
    print("%d tests" % (len(out) - speeds))


if __name__ == "__main__":
    main(*sys.argv[1:])

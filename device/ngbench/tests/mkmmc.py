"""Compiles mmcbench.c's operations into a list of ngbench tests:

  mkmmc.py reads|clocks OUT.txt
  mkmmc.py writes ADDRESS OUT.txt

Then mkbench.py OUT.txt bench.txt as for any other list. NGAGESDK is the
ngage-toolchain checkout. Run it from the phone's RAM drive (README.md).

reads and clocks only read the card. "find" in reads gives, in its fifth
value, the card address of E:\\ngbench\\WTEST.BIN; make that file with
mkmmc.py pattern WTEST.BIN. writes ADDRESS writes the file's first blocks
back, each with what it holds: a test first reads its block and writes
nothing unless the pattern is there.
"""

import os
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
KEEP_CLOCK = 0xFFFFFFFF

# Calls run() with the test's registers in memory, on a stack in the buffer.
CALL = (
    "add r12, r0, #0x1F000; stmia r12, {r0-r11}; str lr, [r12, #0x40]; str sp, [r12, #0x44]; mov r4, r12; "
    "sub sp, r12, #8; mov r0, r12; adr r1, 1f; mov lr, pc; mov pc, r1; mov r12, r4; "
    "ldr sp, [r12, #0x44]; ldr lr, [r12, #0x40]; ldmia r12, {r0-r12}; b 2f; 1: "
)


def code(op):
    bin_dir = os.path.join(os.environ["NGAGESDK"], "llvm", "bin")
    with tempfile.TemporaryDirectory() as tmp:
        obj, script, elf, raw = (os.path.join(tmp, n) for n in ("m.o", "m.ld", "m.elf", "m.bin"))
        with open(script, "w") as f:
            f.write("SECTIONS { . = 0; .text : { *(.text.run) *(.text*) *(.rodata*) } "
                    "/DISCARD/ : { *(.ARM*) *(.comment) } }")
        subprocess.run(
            [os.path.join(bin_dir, "clang"), "--target=armv4t-none-eabi", "-marm", "-Os", "-ffreestanding",
             "-fno-builtin", "-fropi", "-fno-jump-tables", "-Wall", "-Wextra", "-DOP=%d" % op,
             "-ffunction-sections", "-c", os.path.join(HERE, "mmcbench.c"), "-o", obj], check=True)
        subprocess.run([os.path.join(bin_dir, "ld.lld"), "-T", script, "-e", "run", "-o", elf, obj], check=True)
        subprocess.run([os.path.join(bin_dir, "llvm-objcopy"), "-O", "binary", elf, raw], check=True)
        with open(raw, "rb") as f:
            data = f.read()
    data += b"\0" * (-len(data) % 4)
    return struct.unpack("<%dI" % (len(data) // 4), data)


def test(name, op, *regs):
    values = " ".join("r%d=%X" % (i + 1, v) for i, v in enumerate(regs))
    words = ",".join("0x%x" % w for w in code(op))
    return "%s 1 0 r0=B+0 %s :: %s.word %s; 2: :: mov r0, r0" % (name, values, CALL, words)


def reads():
    yield test("look", 0)
    yield test("cmd13", 1, 4)
    yield test("read_0", 2, 0, KEEP_CLOCK)
    for name, addr, step in (("same", 0x100000, 0), ("next", 0x100000, 0x200), ("far", 0x100000, 0x24000),
                             ("step_800", 0x400000, 0x800), ("step_4000", 0x400000, 0x4000),
                             ("step_10000", 0x400000, 0x10000)):
        yield test(name, 7, addr, 32, step)
    yield test("multi_r8", 8, 0x100000, 8, 0)
    yield test("multi_r2", 8, 0x100000, 2, 0)
    yield test("find", 3, 0)


def clocks():
    for bits in (0x480, 0x580, 0x400, 0x500, 0x600, 0x680, 0x700, 0x780):
        yield test("clk_%X" % bits, 9, 4, bits)
    yield test("read_480", 2, 0, KEEP_CLOCK)
    yield test("read_400", 2, 0, 0x400)


def writes(addr):
    for i in range(3):
        yield test("write_0_%d" % i, 4, addr, 0)
    yield test("write_1", 4, addr + 512, 1)
    for blocks in (2, 4, 4):
        yield test("multi_w%d" % blocks, 8, addr, blocks, 1)
    yield test("refused", 4, addr, 1)


def main():
    what = sys.argv[1] if len(sys.argv) > 1 else ""
    if what == "pattern" and len(sys.argv) == 3:
        with open(sys.argv[2], "wb") as f:
            for block in range(32):
                f.write(b"".join(struct.pack("<I", 0x4E475754 ^ (block << 16 | i)) for i in range(0, 512, 4)))
        return
    if what == "writes" and len(sys.argv) == 4:
        tests = writes(int(sys.argv[2], 16))
    elif what in ("reads", "clocks") and len(sys.argv) == 3:
        tests = reads() if what == "reads" else clocks()
    else:
        sys.exit(__doc__)
    with open(sys.argv[-1], "w", newline="\n") as f:
        f.write("\n".join(tests) + "\n")


if __name__ == "__main__":
    main()

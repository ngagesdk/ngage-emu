"""Builds the test system: build.py <out folder>. Needs NGAGESDK (its clang)."""
import os
import subprocess
import sys

WORDS = 300 * 1024  # 1.2 MB of pattern: many pages, so that sorting them is tested


def main(out):
    here = os.path.dirname(os.path.abspath(__file__))
    tools = os.path.join(os.environ["NGAGESDK"], "llvm", "bin")
    os.makedirs(out, exist_ok=True)
    pattern = os.path.join(out, "pattern.bin")
    with open(pattern, "wb") as f:
        f.write(b"".join((i * 0x9E3779B1 & 0xFFFFFFFF).to_bytes(4, "little") for i in range(WORDS)))
    inc = os.path.join(out, "pattern.S")
    with open(inc, "w") as f:
        f.write('.section .rodata\n.align 2\n.global image_words\n.global image_words_end\nimage_words:\n'
                '.incbin "%s"\nimage_words_end:\n' % pattern.replace("\\", "/"))
    elf = os.path.join(out, "test.elf")
    subprocess.check_call([os.path.join(tools, "clang"), "--target=armv4t-none-eabi", "-mcpu=arm9tdmi", "-marm", "-Os",
                           "-ffreestanding", "-fno-builtin", "-nostdlib", "-Wall", "-Wextra", "-fuse-ld=lld",
                           "-Wl,-T," + os.path.join(here, "payload.ld"),
                           os.path.join(here, "start.S"), os.path.join(here, "test.c"), inc, "-o", elf])
    subprocess.check_call([os.path.join(tools, "llvm-objcopy"), "-O", "binary", elf, os.path.join(out, "image.bin")])


main(sys.argv[1])

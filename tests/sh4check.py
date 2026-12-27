#!/usr/bin/env python3
"""Checks the SH-4 simulator (sh4sim.c) against QEMU's SH-4.

Makes a program out of every instruction the simulator knows, each run with
random registers, runs it in both and compares the memory afterwards.

    sh4check.py --qemu qemu-system-sh4 --sim sh4check [--seed N] [--count N]

--sim is sh4check.c, built with sh4sim.c. The sorts of instructions:
"""
import argparse
import os
import random
import socket
import struct
import subprocess
import sys
import tempfile
import time

BASE = 0xAC800000  # where QEMU's r2d board puts a kernel and starts it
SLOT = 192         # of data for each instruction: 64 before, 80 after, 48 to use

ONE = [0x4000, 0x4020, 0x4001, 0x4021, 0x4024, 0x4025, 0x4008, 0x4009, 0x4018,
       0x4019, 0x4028, 0x4029, 0x4011, 0x4015, 0x0029]
TWO = [0x6003, 0x6007, 0x6009, 0x600B, 0x600C, 0x600D, 0x300C, 0x3008, 0x300E, 0x300A, 0x300F, 0x300B,
       0x2009, 0x200A, 0x200B, 0x2008, 0x3000, 0x3002, 0x3003, 0x3006, 0x3007, 0x400C, 0x400D, 0x0007,
       0x3005, 0x300D]
IMM = [0x7000, 0xE000]         # n, 8 bits
IMM_R0 = [0xC800, 0xC900, 0xCA00, 0xCB00]
LOAD = [0x6000, 0x6001, 0x6002, 0x6006]
STORE = [0x2006]
LOAD_R0 = [0x000C, 0x000D, 0x000E]
STORE_R0 = [0x0004, 0x0005, 0x0006]
OTHER = ['ldl', 'stl', 'ldb', 'stb', 'bt', 'bf', 'bra', 'jmp', 'jsr', 'rts', 'pr', 'literal', 'clrt', 'sett']
__doc__ += "%d in all." % (len(ONE + TWO + IMM + IMM_R0 + LOAD + STORE + LOAD_R0 + STORE_R0) + len(OTHER))

# ADDV puts its result into the wrong register and SUBV gets T wrong in QEMU up to
# 9.0.0 (its issues 2317 and 2318): they are counted by themselves.
WRONG_IN_OLD_QEMU = [0x300F, 0x300B]

EDGES = [0, 1, 2, 31, 32, 33, 0x7F, 0x80, 0xFF, 0x7FFF, 0x8000, 0xFFFF, 0x7FFFFFFF, 0x80000000, 0x80000001,
         0xFFFFFFFF, 0xFFFFFFE0, 0xFFFFFFE1, 0xFFFFFFDF]


def value(rng):
    pick = rng.randrange(4)
    if pick == 0:
        return rng.choice(EDGES)
    if pick == 1:
        return rng.randrange(-40, 41) & 0xFFFFFFFF
    return rng.getrandbits(32)


def program(rng, count):
    sorts = ONE + TWO + IMM + IMM_R0 + LOAD + STORE + LOAD_R0 + STORE_R0 + OTHER
    code, data = [], bytearray()
    data_at = BASE + count * 128 + 128
    for k in range(count):
        sort = sorts[k % len(sorts)]
        here = BASE + 2 * len(code)
        slot = data_at + k * SLOT
        use = slot + 144
        regs = [value(rng) for _ in range(15)]
        t = rng.randrange(2)
        n, m = rng.randrange(15), rng.randrange(15)
        same = n == m
        if sort in ONE:
            insns = [sort | n << 8]
        elif sort in TWO:
            insns = [sort | n << 8 | m << 4]
            if rng.randrange(4) == 0:
                regs[n] = regs[m]
        elif sort in IMM:
            insns = [sort | n << 8 | rng.randrange(256)]
        elif sort in IMM_R0:
            insns = [sort | rng.randrange(256)]
        elif sort in LOAD:
            size = [1, 2, 4, 4][LOAD.index(sort)]
            regs[m] = use + rng.randrange(0, 48, size)
            insns = [sort | n << 8 | m << 4]
        elif sort in STORE:
            if same:
                m = (n + 1) % 15
            regs[n] = use + rng.randrange(4, 48, 4)
            insns = [sort | n << 8 | m << 4]
        elif sort in LOAD_R0 or sort in STORE_R0:
            size = 1 << (LOAD_R0.index(sort) if sort in LOAD_R0 else STORE_R0.index(sort))
            n, m = (n, rng.randrange(1, 15)) if sort in LOAD_R0 else (rng.randrange(1, 15), m)
            base = m if sort in LOAD_R0 else n
            regs[0] = rng.randrange(-64, 64) * 4 & 0xFFFFFFFF
            regs[base] = (use + rng.randrange(0, 48, size) - regs[0]) & 0xFFFFFFFF
            insns = [sort | n << 8 | m << 4]
        elif sort in ('ldl', 'stl'):
            off = rng.randrange(16)
            base = m if sort == 'ldl' else n
            regs[base] = use + 4 * rng.randrange(12) - 4 * off
            insns = [(0x5000 if sort == 'ldl' else 0x1000) | n << 8 | m << 4 | off]
        elif sort in ('ldb', 'stb'):
            off = rng.randrange(16)
            regs[m] = use + rng.randrange(48) - off
            insns = [(0x8400 if sort == 'ldb' else 0x8000) | m << 4 | off]
        elif sort in ('clrt', 'sett'):
            insns = [0x0008 if sort == 'clrt' else 0x0018]
        elif sort in ('bt', 'bf'):  # over one of two additions
            insns = [0x8900 if sort == 'bt' else 0x8B00, 0x7000 | n << 8 | 1, 0x7000 | m << 8 | 2]
            insns[0] |= rng.randrange(2)
        elif sort == 'bra':  # back and forth
            insns = [0xA002, 0x7001 | n << 8, 0xA002, 0x7002 | n << 8, 0xAFFC, 0x7004 | n << 8, 0x0009]
        elif sort == 'literal':
            insns = [0xD000 | n << 8 | 1, 0xA003, 0x0009, 0x0009, rng.getrandbits(16), rng.getrandbits(16), 0x0009]
        else:
            insns = [sort]
        # r15 = slot; T; r0-r14 from there; the instruction; all of it back
        if (here + 4) & 3:
            code.append(0x0009)
            here += 2
        pre = [0xDF01, 0xA003, 0x0018 if t else 0x0008, 0x0009, slot & 0xFFFF, slot >> 16]
        pre += [0x6006 | r << 8 | 15 << 4 for r in range(15)]
        at = here + 2 * len(pre)
        if sort in ('jmp', 'jsr'):  # the slot changes the register it jumps to
            regs[n] = at + 8
            insns = [(0x402B if sort == 'jmp' else 0x400B) | n << 8, 0x7000 | n << 8 | 5, 0x7000 | n << 8 | 9, 0x0009, 0x0009]
        elif sort == 'pr':  # PR from and to memory
            regs[n] = use + 4
            insns = [0x4026 | n << 8, 0x4022 | n << 8]
        elif sort == 'rts':
            regs[n] = use
            struct_at = at + 8
            insns = [0x4026 | n << 8, 0x000B, 0x7003 | n << 8, 0x7050 | n << 8, 0x0009]
        code += pre + insns
        code += [0x1000 | 15 << 8 | r << 4 | r + 1 for r in range(14)]
        code += [0x7F3C, 0x1FE0, 0x0029, 0x1F01, 0x000A, 0x1F02, 0x001A, 0x1F03]
        block = bytearray(struct.pack('<15I', *regs)) + bytes(84) + rng.randbytes(48)
        if sort == 'rts':
            struct.pack_into('<I', block, 144, struct_at)
        elif sort == 'pr':
            pass
        data += block
    end = BASE + 2 * len(code)
    code += [0xAFFE, 0x0009]
    text = b''.join(struct.pack('<H', c) for c in code)
    assert len(text) <= data_at - BASE, (len(text), data_at - BASE)
    return text.ljust(data_at - BASE, b'\0') + bytes(data), sorts, data_at - BASE, end


def run_qemu(qemu, folder, size, end):
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        port = s.getsockname()[1]
    p = subprocess.Popen([qemu, '-M', 'r2d', '-display', 'none', '-serial', 'none', '-parallel', 'none', '-net', 'none',
                          '-monitor', 'tcp:127.0.0.1:%d,server=on,wait=off' % port,
                          '-kernel', 'in.bin'], cwd=folder)
    try:
        for _ in range(100):
            try:
                mon = socket.create_connection(('127.0.0.1', port), 5)
                break
            except OSError:
                time.sleep(0.1)
        mon.settimeout(20)

        def answer():  # up to the next prompt
            text = b''
            while not text.endswith(b'(qemu) '):
                part = mon.recv(65536)
                if not part:
                    break
                text += part
            return text.decode(errors='replace')

        def ask(command):
            mon.sendall(command.encode() + b'\n')
            return answer()
        answer()
        for _ in range(300):  # until it is at the jump to itself
            regs = ask('info registers')
            if 'pc=0x%08x' % end in regs:
                break
            time.sleep(0.2)
        else:
            sys.exit('QEMU did not come to the end:\n' + regs)
        ask('pmemsave 0x%x %d out.bin' % (BASE & 0x1FFFFFFF, size))
        time.sleep(0.5)
        mon.sendall(b'quit\n')
        p.wait(10)
    finally:
        if p.poll() is None:
            p.kill()
    with open(os.path.join(folder, 'out.bin'), 'rb') as f:
        return f.read()


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument('--qemu', default='qemu-system-sh4')
    a.add_argument('--sim', required=True)
    a.add_argument('--seed', type=int, default=1)
    a.add_argument('--count', type=int, default=20000)
    o = a.parse_args()
    image, sorts, data, end = program(random.Random(o.seed), o.count)
    with tempfile.TemporaryDirectory() as folder:
        with open(os.path.join(folder, 'in.bin'), 'wb') as f:
            f.write(image)
        subprocess.run([o.sim, os.path.join(folder, 'in.bin'), os.path.join(folder, 'sim.bin'), '%x' % BASE], check=True)
        with open(os.path.join(folder, 'sim.bin'), 'rb') as f:
            ours = f.read()
        theirs = run_qemu(o.qemu, folder, len(image), end)
    bad = known = 0
    for k in range(o.count):
        at = data + k * SLOT
        if ours[at:at + SLOT] != theirs[at:at + SLOT]:
            sort = sorts[k % len(sorts)]
            if sort in WRONG_IN_OLD_QEMU:
                known += 1
                continue
            bad += 1
            if bad <= 20:
                print('test %d (%s) differs' % (k, sort if isinstance(sort, str) else '%04X' % sort))
                for i in range(0, SLOT, 4):
                    x, y, z = (struct.unpack_from('<I', b, at + i)[0] for b in (image, ours, theirs))
                    if y != z:
                        print('  +%d: %08X, here %08X, QEMU %08X' % (i, x, y, z))
    print('%d instructions of %d sorts, %d differ' % (o.count, len(sorts), bad))
    if known:
        print('and %d ADDV and SUBV, which QEMU 9.0.0 and older get wrong' % known)
    return bad != 0


if __name__ == '__main__':
    sys.exit(main())

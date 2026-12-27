/* A simulator of the Hitachi SH-4's instructions, as far as the JIT's SH-4 half
 * (src/core/arm_jit_sh4.c) uses them. It runs that half in a 32-bit program on
 * another processor (docs/BUILD.md, "The SH-4 JIT"), and is strict where a
 * real one would raise an exception: addresses that are not aligned, jumps and
 * PC-relative loads in a delay slot, instructions it does not know.
 * tests/sh4check.py compares it with QEMU. */
#include "sh4sim.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static u8 *at(Sh4 *s, u32 addr, u32 size)
{
    static u8 none[4];
    if (addr & (size - 1u)) {
        s->error = "address not aligned";
        return none;
    }
    if (s->base) {
        if (addr - s->from >= s->size) {
            s->error = "address outside the program";
            return none;
        }
        return s->base + (addr - s->from);
    }
    return (u8 *)(uintptr_t)addr;
}

static u32 rd(Sh4 *s, u32 addr, u32 size)
{
    const u8 *p = at(s, addr, size);
    return size == 4u ? ng_rd32le(p) : size == 2u ? (u32)(s32)(s16)(p[0] | p[1] << 8)
                                                  : (u32)(s32)(s8)p[0];
}

static void wr(Sh4 *s, u32 addr, u32 size, u32 v)
{
    u8 *p = at(s, addr, size);
    p[0] = (u8)v;
    if (size > 1u) {
        p[1] = (u8)(v >> 8);
    }
    if (size > 2u) {
        p[2] = (u8)(v >> 16);
        p[3] = (u8)(v >> 24);
    }
}

static u32 shift(u32 v, u32 by, int is_signed)
{
    u32 n = by & 31u, sign = is_signed && (v >> 31) ? ~0u : 0u;
    if (!(by >> 31)) {
        return v << n;
    }
    n = 32u - n; /* 1 to 32 */
    return n == 32u ? sign : v >> n | (sign << (32u - n));
}

static void run_insn(Sh4 *s, u32 pc, u32 i, int slot);

/* A jump: the instruction after it runs first. */
static void jump(Sh4 *s, u32 pc, u32 to, int slot)
{
    if (slot) {
        s->error = "jump in a delay slot";
        return;
    }
    run_insn(s, pc + 2u, rd(s, pc + 2u, 2) & 0xFFFFu, 1);
    s->pc = to;
}

static void one_register(Sh4 *s, u32 pc, u32 i, int slot)
{
    u32 *n = &s->r[(i >> 8) & 15u], v = *n;
    switch (i & 0xFFu) {
    case 0x00: /* shll */
    case 0x20: /* shal */
        s->t = v >> 31;
        *n = v << 1;
        break;
    case 0x01: /* shlr */
        s->t = v & 1u;
        *n = v >> 1;
        break;
    case 0x21: /* shar */
        s->t = v & 1u;
        *n = v >> 1 | (v & 0x80000000u);
        break;
    case 0x24: /* rotcl */
        *n = v << 1 | s->t;
        s->t = v >> 31;
        break;
    case 0x25: /* rotcr */
        *n = v >> 1 | s->t << 31;
        s->t = v & 1u;
        break;
    case 0x08:
        *n = v << 2;
        break;
    case 0x09:
        *n = v >> 2;
        break;
    case 0x18:
        *n = v << 8;
        break;
    case 0x19:
        *n = v >> 8;
        break;
    case 0x28:
        *n = v << 16;
        break;
    case 0x29:
        *n = v >> 16;
        break;
    case 0x11: /* cmp/pz */
        s->t = !(v >> 31);
        break;
    case 0x15: /* cmp/pl */
        s->t = v && !(v >> 31);
        break;
    case 0x2B: /* jmp */
        jump(s, pc, v, slot);
        break;
    case 0x0B: /* jsr */
        s->pr = pc + 4u;
        jump(s, pc, v, slot);
        break;
    case 0x22: /* sts.l pr, @-rn */
        wr(s, v - 4u, 4, s->pr);
        *n = v - 4u;
        break;
    case 0x26: /* lds.l @rm+, pr */
        *n = v + 4u;
        s->pr = rd(s, v, 4);
        break;
    default:
        s->error = "unknown instruction";
        break;
    }
}

static void two_registers(Sh4 *s, u32 i)
{
    u32 *n = &s->r[(i >> 8) & 15u], a = *n, b = s->r[(i >> 4) & 15u], r;
    u64 wide;
    switch (i & 0xF00Fu) {
    case 0x6003:
        *n = b;
        break;
    case 0x6007:
        *n = ~b;
        break;
    case 0x6009:
        *n = b << 16 | b >> 16;
        break;
    case 0x600B:
        *n = 0u - b;
        break;
    case 0x600C:
        *n = b & 0xFFu;
        break;
    case 0x600D:
        *n = b & 0xFFFFu;
        break;
    case 0x300C:
        *n = a + b;
        break;
    case 0x3008:
        *n = a - b;
        break;
    case 0x300E: /* addc */
        wide = (u64)a + b + s->t;
        *n = (u32)wide;
        s->t = (u32)(wide >> 32);
        break;
    case 0x300A: /* subc */
        wide = (u64)a - b - s->t;
        *n = (u32)wide;
        s->t = (u32)(wide >> 32) & 1u;
        break;
    case 0x300F: /* addv */
        r = a + b;
        s->t = ((a ^ r) & (b ^ r)) >> 31;
        *n = r;
        break;
    case 0x300B: /* subv */
        r = a - b;
        s->t = ((a ^ b) & (a ^ r)) >> 31;
        *n = r;
        break;
    case 0x2009:
        *n = a & b;
        break;
    case 0x200A:
        *n = a ^ b;
        break;
    case 0x200B:
        *n = a | b;
        break;
    case 0x2008:
        s->t = !(a & b);
        break;
    case 0x3000:
        s->t = a == b;
        break;
    case 0x3002:
        s->t = a >= b;
        break;
    case 0x3003:
        s->t = (s32)a >= (s32)b;
        break;
    case 0x3006:
        s->t = a > b;
        break;
    case 0x3007:
        s->t = (s32)a > (s32)b;
        break;
    case 0x400C:
        *n = shift(a, b, 1);
        break;
    case 0x400D:
        *n = shift(a, b, 0);
        break;
    case 0x0007:
        s->macl = a * b;
        break;
    case 0x3005: /* dmulu.l */
        wide = (u64)a * b;
        s->mach = (u32)(wide >> 32);
        s->macl = (u32)wide;
        break;
    case 0x300D: /* dmuls.l */
        wide = (u64)((s64)(s32)a * (s32)b);
        s->mach = (u32)(wide >> 32);
        s->macl = (u32)wide;
        break;
    case 0x6000:
        *n = rd(s, b, 1);
        break;
    case 0x6001:
        *n = rd(s, b, 2);
        break;
    case 0x6002:
        *n = rd(s, b, 4);
        break;
    case 0x6006: /* mov.l @rm+, rn: rm first, rn wins */
        s->r[(i >> 4) & 15u] = b + 4u;
        *n = rd(s, b, 4);
        break;
    case 0x2006:
        wr(s, a - 4u, 4, b);
        *n = a - 4u;
        break;
    case 0x000C:
        *n = rd(s, b + s->r[0], 1);
        break;
    case 0x000D:
        *n = rd(s, b + s->r[0], 2);
        break;
    case 0x000E:
        *n = rd(s, b + s->r[0], 4);
        break;
    case 0x0004:
        wr(s, a + s->r[0], 1, b);
        break;
    case 0x0005:
        wr(s, a + s->r[0], 2, b);
        break;
    case 0x0006:
        wr(s, a + s->r[0], 4, b);
        break;
    default:
        s->error = "unknown instruction";
        break;
    }
}

static void run_insn(Sh4 *s, u32 pc, u32 i, int slot)
{
    u32 *n = &s->r[(i >> 8) & 15u], imm = i & 0xFFu, low = i & 15u;
    u32 rel = pc + 4u + (u32)(s32)(s8)imm * 2u;
    s->count++;
    s->pc = pc + 2u;
    switch (i >> 12) {
    case 0x0:
        if (i == 0x0009u) {
            return;
        } else if (i == 0x0008u || i == 0x0018u) { /* clrt, sett */
            s->t = (i >> 4) & 1u;
        } else if (i == 0x000Bu) { /* rts: pr as it is before the slot */
            jump(s, pc, s->pr, slot);
        } else if (imm == 0x29u) {
            *n = s->t;
        } else if (imm == 0x0Au) {
            *n = s->mach;
        } else if (imm == 0x1Au) {
            *n = s->macl;
        } else {
            two_registers(s, i);
        }
        break;
    case 0x1:
        wr(s, *n + 4u * low, 4, s->r[(i >> 4) & 15u]);
        break;
    case 0x5:
        *n = rd(s, s->r[(i >> 4) & 15u] + 4u * low, 4);
        break;
    case 0x2:
    case 0x3:
    case 0x6:
        two_registers(s, i);
        break;
    case 0x4:
        if (low == 12u || low == 13u) {
            two_registers(s, i);
        } else {
            one_register(s, pc, i, slot);
        }
        break;
    case 0x7:
        *n += (imm ^ 0x80u) - 0x80u;
        break;
    case 0x8:
        switch ((i >> 8) & 15u) {
        case 0x0:
            wr(s, s->r[(i >> 4) & 15u] + low, 1, s->r[0]);
            break;
        case 0x4:
            s->r[0] = rd(s, s->r[(i >> 4) & 15u] + low, 1);
            break;
        case 0x9: /* bt, bf */
        case 0xB:
            if (slot) {
                s->error = "jump in a delay slot";
            } else if (s->t == (((i >> 8) & 15u) == 9u)) {
                s->pc = rel;
            }
            break;
        default:
            s->error = "unknown instruction";
            break;
        }
        break;
    case 0xA:
        jump(s, pc, pc + 4u + (((i & 0xFFFu) ^ 0x800u) - 0x800u) * 2u, slot);
        break;
    case 0xC:
        switch ((i >> 8) & 15u) {
        case 0x8:
            s->t = !(s->r[0] & imm);
            break;
        case 0x9:
            s->r[0] &= imm;
            break;
        case 0xA:
            s->r[0] ^= imm;
            break;
        case 0xB:
            s->r[0] |= imm;
            break;
        default:
            s->error = "unknown instruction";
            break;
        }
        break;
    case 0xD:
        if (slot) {
            s->error = "PC-relative load in a delay slot";
        } else {
            *n = rd(s, ((pc + 4u) & ~3u) + 4u * imm, 4);
        }
        break;
    case 0xE:
        *n = (u32)(s32)(s8)imm;
        break;
    default:
        s->error = "unknown instruction";
        break;
    }
}

int sh4_sim_run(Sh4 *s)
{
    s->error = NULL;
    while (s->pc != s->stop) {
        u32 pc = s->pc, i = rd(s, pc, 2) & 0xFFFFu;
        if (i == 0xAFFEu) {
            return 1;
        }
        if (!s->error) {
            run_insn(s, pc, i, 0);
        }
        if (s->error) {
            fprintf(stderr, "sh4sim: %s at %08X: %04X\n", s->error, (unsigned)pc, (unsigned)i);
            return 0;
        }
    }
    return 1;
}

#if NG_JIT_SH4
#include "arm_jit.h"

/* Calls code as C does, with two arguments: checks that it keeps the registers
 * that it has to, and runs the one function that it calls itself. */
void sh4_sim_call(const u8 *code, u32 r4, u32 r5)
{
    static u32 stack[256];
    static Sh4 s;
    u32 k, before[16];
    const u32 back = 2u, step = (u32)(uintptr_t)arm_jit_step;
    for (k = 0; k < 15u; k++) {
        before[k] = s.r[k] = 0xDEAD0000u + s.r[k] * 5u + k;
    }
    before[15] = s.r[15] = (u32)(uintptr_t)(stack + 256);
    s.r[4] = r4;
    s.r[5] = r5;
    s.pr = back;
    s.pc = (u32)(uintptr_t)code;
    for (;;) {
        /* arm_jit_step's address is one that only the call goes to. */
        s.stop = back;
        while (s.pc != step && s.pc != back) {
            const u8 *p = at(&s, s.pc, 2);
            u32 pc = s.pc, i = (u32)p[0] | (u32)p[1] << 8;
            if (!s.error) {
                run_insn(&s, pc, i, 0);
            }
            if (s.error) {
                fprintf(stderr, "sh4sim: %s at %08X: %04X\n", s.error, (unsigned)pc, (unsigned)i);
                abort();
            }
        }
        if (s.pc == back) {
            break;
        }
        s.r[0] = (u32)arm_jit_step((JitState *)(uintptr_t)s.r[4], s.r[5]);
        for (k = 1; k < 8u; k++) {
            s.r[k] = 0xBAD00000u + k; /* any function may change these */
        }
        s.mach = s.macl = 0xBAD0u;
        s.t = !s.t;
        s.pc = s.pr;
    }
    for (k = 8; k < 16u; k++) {
        if (s.r[k] != before[k]) {
            fprintf(stderr, "sh4sim: r%u is not kept\n", (unsigned)k);
            abort();
        }
    }
}
#endif

/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * What cpu.S leaves to C. In gnuboy's own cpu_emulate, which is cpu_emulate_c here, the
 * timers and the display go on after each instruction. Here they do when the first of
 * them has something to do, or when the program can see them.
 */
#include "cpu.h"
#include "cpuregs.h"
#include "defs.h"
#include "fastmem.h"
#include "hw.h"
#include "mem.h"
#include "regs.h"

int cpu_emulate_c(int cycles);
int cpu_idle(int max);

int arm_begin(int cycles);
int arm_due(int left);
int arm_one(int left);
int arm_end(void);
int arm_read(int a, int left);
void arm_write(int a, int b, int left);

static struct
{
    int cycles, rest; /* what cpu_emulate was called with, and how much is left of it */
    int left;         /* of the instructions' cycles, when the timers were right */
} arm;

static void go_on(int left)
{
    int n = (arm.left - left) << 1;

    arm.left = left;
    if (n) {
        div_advance(n);
        timer_advance(n);
        n >>= cpu.speed;
        lcdc_advance(n);
        sound_advance(n);
        arm.rest -= n;
    }
}

/* What comes before each instruction. Returns the cycles until it is needed again. */
static int look(void)
{
    while (arm.rest > 0) {
        int n = cpu_idle(arm.rest), t, bits;
        unsigned int pc, end;

        if (n) {
            arm.rest -= n;
            continue;
        }
        if (IME && (IF & IE)) {
            cpu.halt = IMA = IME = 0;
            SP -= 2;
            writew(xSP, PC);
            n = IF & IE; /* the stack can be on them */
            for (t = 0; t < 5; t++) {
                if (n >> t & 1) {
                    IF &= ~(1 << t);
                    PC = 0x40 + (t << 3);
                    break;
                }
            }
        }
        IME = IMA;

        pc = PC;
        end = pc < 0x8000 ? 0x3FFF : 0xFFF;
        if (!mbc.rmap[pc >> 12] || (pc & end) > end - 0x100) { /* see "jumps" in cpu.S */
            IME = 0;                                           /* it has looked for interrupts already; IMA is right */
            arm.rest -= cpu_emulate_c(1);
            continue;
        }

        n = cpu.lcdc < arm.rest ? cpu.lcdc : arm.rest;
        n = cpu.speed ? n : (n + 1) >> 1;
        if (R_TAC & 4) {
            bits = (((-R_TAC) & 3) << 1) + 1;
            t = ((256 - R_TIMA) << 9) - cpu.tim;
            t = (t + (1 << bits) - 1) >> bits;
            n = t < n ? t : n;
        }
        if (n < 1 || (IME && (cpu.halt || (IF & IE)))) { /* it was off until now: only one more */
            n = 1;
        }
        arm.left = n;
        return n;
    }
    return 0;
}

int arm_begin(int cycles)
{
    arm.cycles = arm.rest = cycles;
    if (cycles <= 0) { /* C does at least one instruction */
        arm.rest = cycles - cpu_emulate_c(cycles);
        return 0;
    }
    return look();
}

int arm_due(int left)
{
    go_on(left);
    return look();
}

/* The instruction at PC, and what comes after it */
int arm_one(int left)
{
    go_on(left);
    IME = 0;
    arm.rest -= cpu_emulate_c(1);
    return look();
}

int arm_end(void)
{
    return arm.cycles - arm.rest;
}

int arm_read(int a, int left)
{
    if (a >= 0xFF04) {
        go_on(left);
    }
    return mem_read(a);
}

void arm_write(int a, int b, int left)
{
    go_on(left);
    mem_write(a, (byte)b);
    arm.left = 0;
}

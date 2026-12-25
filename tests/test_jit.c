/* The JIT against the interpreter: random programs, the same for both, one
 * slice after another. Registers, cycles and memory must never differ. The
 * programs run with caches and MMU on, reach memory as every kind of page,
 * write into their own code and into the data around it, take exceptions
 * and interrupts and clean and flush caches and TLBs on the way. */
#include "arm_jit.h"
#include "test.h"

#include <stdio.h>
#include <string.h>

#define PROG_RAM    0x200000u /* the programs see the first MB, over and over */
#define PROG_CODE   0x8000u
#define PROG_WORDS  0x800u
#define PROG_TABLE  0x104000u
#define PROG_CYCLES 4000u

typedef struct Side
{
    NgBus bus;
    ArmCpu cpu;
    u8 ram[PROG_RAM];
} Side;

#ifndef JIT_PROGRAMS
#define JIT_PROGRAMS 400u
#endif

static Side side[2]; /* the interpreter, the JIT */
static u32 seed;

static u32 rnd(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

static u32 pick(u32 n) { return (rnd() >> 8) % n; }

/* r13 and r14 more seldom, r15 only where it is wanted. */
static u32 reg(void) { return pick(10) ? pick(13) : 13u + pick(2); }

/* Mostly always; the others in runs, as compilers make them. */
static u32 condition(void)
{
    static u32 last;
    if (pick(3)) {
        return last;
    }
    last = pick(4) ? 14u : pick(15);
    return last;
}

/* A tidy program writes to r0-r7 only and keeps addresses in the others, so it
 * finds most of its data in the cache; the others soon point anywhere. */
static int tidy;

static u32 dest(void) { return tidy ? pick(8) : reg(); }
static u32 base(void) { return tidy ? 8u + pick(6) : reg(); }

static u32 arm_insn(u32 at)
{
    u32 cond = condition() << 28, s = pick(2) << 20;
    switch (pick(24)) {
    case 0:
    case 1:
    case 2:
    case 3: /* data processing, immediate */
        return cond | 0x02000000u | s | (pick(16) << 21) | (reg() << 16) | (dest() << 12) | (rnd() >> 20);
    case 4:
    case 5:
    case 6:
    case 7: /* shifted by an immediate, often by none */
        return cond | s | (pick(16) << 21) | (reg() << 16) | (dest() << 12) | (pick(2) ? pick(256) << 4 & 0xFE0u : 0u) | reg();
    case 8: /* by a register */
        return cond | 0x10u | s | (pick(16) << 21) | (reg() << 16) | (dest() << 12) | (reg() << 8) | (pick(4) << 5) | reg();
    case 9: /* with r15 in it */
        return cond | (pick(2) << 25) | (pick(16) << 21) | (15u << 16) | (dest() << 12) | (pick(2) ? 15u : reg());
    case 10: /* MUL, MLA; UMULL and so on */
        return cond | 0x90u | s | (pick(2) ? pick(2) << 21 : (4u + pick(4)) << 21) | (dest() << 16) | (dest() << 12) |
               (reg() << 8) | reg();
    case 11:
    case 12:
    case 13:
    case 14: /* LDR, STR and bytes, immediate */
        return cond | 0x04000000u | (pick(2) << 24) | (pick(8) << 21) | s | (base() << 16) | (dest() << 12) |
               (pick(64) << (pick(4) ? 2 : 0));
    case 15: /* with a register */
        return cond | 0x06000000u | (pick(2) << 24) | (pick(8) << 21) | s | (base() << 16) | (dest() << 12) |
               (pick(256) << 4 & 0xFE0u) | reg();
    case 16: /* halfwords and signed ones */
        return cond | 0x90u | (pick(2) << 24) | (pick(8) << 21) | s | (base() << 16) | (dest() << 12) | ((1u + pick(3)) << 5) |
               (pick(2) << 8) | reg();
    case 17:
    case 18: /* LDM, STM */
        return cond | 0x08000000u | (pick(32) << 20 & ~(1u << 22)) | (base() << 16) |
               (rnd() >> 16 & rnd() >> 16 & (tidy ? 0x00FFu : pick(8) ? 0x7FFFu
                                                                      : 0xFFFFu));
    case 19: /* literals */
        return cond | 0x059F0000u | (pick(8) ? dest() : 15u) << 12 | (pick(64) << 2);
    case 20:
    case 21: /* branches, mostly short */
        if (at > 64u && at < PROG_WORDS - 64u && pick(6)) {
            return cond | 0x0A000000u | (pick(4) ? 0u : 1u << 24) | ((pick(48) - 30u) & 0xFFFFFFu);
        }
        return cond | 0x0A000000u | ((pick(PROG_WORDS) - at) & 0xFFFFFFu);
    case 22:
        switch (pick(12)) {
        case 0:
            return cond | 0x0F000000u; /* SWI */
        case 1:
            return cond | 0x010F0000u | (dest() << 12); /* MRS */
        case 2:
            return cond | 0x0328F000u | (pick(16) << 4 << 24 >> 20); /* MSR: flags */
        case 3:
            return cond | 0x0321F000u | (pick(4) ? 0x13u : 0x10u) | (pick(4) << 6 & 0x80u); /* MSR: a mode */
        case 4:
            return cond | 0x0E070F15u; /* flush the I-cache */
        case 5:
            return cond | 0x0E070F35u | (dest() << 12); /* a line of it */
        case 6:
            return cond | 0x0E070F3Au | (dest() << 12); /* clean a line of the D-cache */
        case 7:
            return cond | 0x0E070F3Eu | (dest() << 12); /* and flush it */
        case 8:
            return cond | 0x0E070F16u; /* flush the D-cache */
        case 9:
            return cond | 0x0E080F17u; /* the TLBs */
        case 10:
            return cond | 0x01000090u | (reg() << 16) | (dest() << 12) | reg(); /* SWP */
        default:
            return cond | 0x0E030F10u | (dest() << 12); /* domains */
        }
    default: /* BX, and MOV pc */
        return cond | (pick(3) ? 0x012FFF10u : 0x01A0F000u) | reg();
    }
}

static u32 thumb_insn(u32 at)
{
    switch (pick(20)) {
    case 0:
    case 1:
        return pick(0x2000); /* shifts, ADD and SUB */
    case 2:
    case 3:
        return 0x2000u | pick(0x2000); /* with an immediate */
    case 4:
    case 5:
    case 6:
        return 0x4000u | pick(0x400);
    case 7:
        return 0x4400u | pick(0x400);
    case 8:
        return 0x4800u | pick(0x800);
    case 9:
        return 0x5000u | pick(0x1000);
    case 10:
    case 11:
    case 12:
        return 0x6000u | pick(0x3000);
    case 13:
        return 0x9000u | pick(0x2000);
    case 14:
        return 0xB000u | pick(0x100);
    case 15:
        return pick(3) ? 0xB400u | pick(2) << 11 | pick(pick(4) ? 0x100 : 0x200) : 0xC000u | pick(0x1000);
    case 16:
    case 17:
        return 0xD000u | pick(14) << 8 | ((pick(48) - 30u) & 0xFFu);
    case 18:
        return at > 64u && at < PROG_WORDS - 64u ? 0xE000u | ((pick(48) - 30u) & 0x7FFu) : 0xE000u | ((0u - at) & 0x7FFu);
    default:
        return pick(2) ? 0xF000u | pick(2) * 0x7FFu : 0xF800u | pick(0x40);
    }
}

static void word(u32 at, u32 v)
{
    ng_wr32le(side[0].ram + at, v);
    ng_wr32le(side[1].ram + at, v);
}

/* A program, and registers that point into and around it. */
static void setup(u32 n)
{
    u32 k, i, density = 2u + n % 7u;
    tidy = (int)(n / 7u % 2u);
    seed = n * 0x9E3779B1u + 1u;
    for (k = 0; k < 2; k++) {
        memset(side[k].ram, 0, sizeof side[k].ram);
    }
    for (i = 0; i < 0x100000u; i += 4u) { /* whatever leaves the program soon finds a way back */
        word(i, pick(8) ? 0xEA000000u | (((PROG_CODE - i) / 4u + pick(PROG_WORDS) - 2u) & 0xFFFFFFu) : rnd());
    }
    for (i = 0; i < PROG_WORDS; i++) {
        word(PROG_CODE + 4u * i, i % 256u < density * 32u ? arm_insn(i) : thumb_insn(2u * i % PROG_WORDS) | thumb_insn(2u * i % PROG_WORDS) << 16);
    }
    for (i = 0; i < 8; i++) { /* the vectors go to somewhere in it */
        word(4u * i, 0xEA000000u | (((PROG_CODE >> 2) + pick(PROG_WORDS) - i - 2u) & 0xFFFFFFu));
    }
    /* Every MB is the first one: mostly cached, some without write-back or a
     * write buffer, a few not cached or for privileged code only. */
    for (i = 0; i < 4096u; i++) {
        static const u32 kind[8] = { 0xC0Eu, 0xC0Eu, 0xC0Eu, 0xC0Au, 0xC02u, 0xC06u, 0x40Eu, 0xC2Eu };
        word(PROG_TABLE + 4u * i, (i & 0x7FFu) == 0 ? 0xC1Eu : kind[pick(8)] | 0x10u);
    }
    for (k = 0; k < 2; k++) {
        Side *s = &side[k];
        NgRegion *r;
        ng_bus_init(&s->bus);
        r = ng_bus_map(&s->bus, "ram", 0, PROG_RAM, s->ram, 1, 1, 1);
        r->kind = NG_MEM_SDRAM;
        if (!s->cpu.bus) {
            arm_init(&s->cpu, &s->bus);
            if (k && !arm_set_engine(&s->cpu, ARM_ENGINE_JIT)) {
                return;
            }
        } else {
            arm_reset(&s->cpu);
        }
        s->cpu.strict = 0;
        s->cpu.cp15.ttb = PROG_TABLE & ~0x3FFFu;
        s->cpu.cp15.dacr = 0x5Du; /* domain 1: manager, the others: clients */
        s->cpu.cp15.control |= 0x1005u;
        ng_bus_changed(&s->bus);
        s->cpu.next_pc = PROG_CODE;
    }
    for (i = 0; i < 15; i++) {
        u32 v = pick(4) ? (pick(4096) << 20) | (PROG_CODE + (pick(4 * PROG_WORDS) & ~(pick(8) ? 3u : 0u)) + (tidy ? 4u * PROG_WORDS : 0u)) : pick(2) ? rnd()
                                                                                                                                                     : pick(64);
        side[0].cpu.r[i] = side[1].cpu.r[i] = v;
    }
}

static u64 left_of(u64 at, u64 now) { return at > now ? at - now : 0; }

static int differ(void)
{
    const ArmCpu *a = &side[0].cpu, *b = &side[1].cpu;
    int k, bad = a->cycles != b->cycles || a->next_pc != b->next_pc || a->cpsr != b->cpsr || a->spsr != b->spsr;
    for (k = 0; k < 15; k++) {
        bad |= a->r[k] != b->r[k] || left_of(a->reg_ready[k], a->cycles) != left_of(b->reg_ready[k], b->cycles);
    }
    return bad || left_of(a->mem.wb_last, a->cycles) != left_of(b->mem.wb_last, b->cycles) || a->mem.dirty != b->mem.dirty ||
           memcmp(a->mem.itag, b->mem.itag, sizeof a->mem.itag) != 0;
}

static void random_programs(void)
{
    u32 n, bad = 0;
    for (n = 0; n < JIT_PROGRAMS && !bad; n++) {
        u32 k, slice = 1u << n % 11u;
        u64 end;
        setup(n);
        end = side[0].cpu.cycles + PROG_CYCLES;
        if (!side[1].cpu.jit) { /* where there is one, the system must give it its memory */
            CHECK_EQ("jit: starts on this host", NG_JIT, 0);
            return;
        }
        while (side[0].cpu.cycles < end && !bad) {
            u32 cycles = 1u + pick(slice), irq = !pick(16);
            for (k = 0; k < 2; k++) {
                arm_set_irq(&side[k].cpu, (int)irq);
                (void)arm_run(&side[k].cpu, cycles);
                side[k].cpu.wfi = 0;
            }
            bad = (u32)differ();
        }
        bad |= memcmp(side[0].ram, side[1].ram, PROG_RAM) != 0;
        if (bad) {
            printf("program %u, slices of up to %u: at cycles %llu and %llu, pc %08X and %08X\n", n, slice,
                   (unsigned long long)side[0].cpu.cycles, (unsigned long long)side[1].cpu.cycles, side[0].cpu.next_pc, side[1].cpu.next_pc);
        }
    }
    CHECK_EQ("jit: random programs run as in the interpreter", bad, 0);
}

void test_jit(void)
{
    random_programs();
    if (side[1].cpu.jit) {
        (void)arm_set_engine(&side[1].cpu, ARM_ENGINE_INTERPRETER);
    }
}

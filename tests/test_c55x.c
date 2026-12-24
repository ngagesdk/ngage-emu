/* The audio DSP's C55x core and its boot: a small flash image in the
 * layout of the real one (a load table at 1000h whose first block holds the
 * vector table), hand-assembled from TI SPRU374G Table 6-1. */
#include "adsp.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

/* The program, at byte 1000h (word 800h). */
static const u8 prog[] = {
    0x76,
    0x12,
    0x34,
    0x08, /* 1000 MOV #1234h, AC0 */
    0x3C,
    0x54, /* 1004 MOV #5, T0 */
    0x24,
    0x40, /* 1006 ADD T0, AC0 */
    0x46,
    0x93, /* 1008 BSET SATD */
    0x7A,
    0x7F,
    0xFF,
    0x1A, /* 100A MOV #7FFFh << #16, AC1 */
    0x7A,
    0x00,
    0x01,
    0x50, /* 100E ADD #1 << #16, AC1: overflows */
    0xEC,
    0x31,
    0x4E,
    0x00,
    0xF0,
    0x00, /* 1012 AMAR *(#00F000h), XSP */
    0x78,
    0xE0,
    0x00,
    0x02, /* 1018 MOV #0E000h, SSP */
    0x6C,
    0x00,
    0x11,
    0x00, /* 101C CALL 001100h */
    0x3D,
    0x75, /* 1020 || MOV #7, T1 (runs before the call) */
    0x4C,
    0x03, /* 1022 RPT #3 */
    0x40,
    0x12, /* 1024 ADD #1, AC2 */
    0x16,
    0x00,
    0x29, /* 1026 MOV #2, BRC0 */
    0x4A,
    0x82, /* 1029 RPTBLOCAL 102Dh */
    0x40,
    0x13, /* 102B ADD #1, AC3 */
    0x40,
    0x26, /* 102D ADD #2, T2 */
    0x3C,
    0x0B, /* 102F MOV #0, AR3 */
    0x3C,
    0x9C, /* 1031 MOV #9, AR4 */
    0x9E,
    0x0B, /* 1033 || XCC AR3 == #0 (9Eh: controls the instruction before) */
    0x3C,
    0x9D, /* 1035 MOV #9, AR5 (skipped) */
    0x9E,
    0x1B, /* 1037 || XCC AR3 != #0 */
    0x78,
    0x12,
    0x80,
    0x00, /* 1039 MOV #1280h, DP */
    0xEB,
    0x31,
    0x08,
    0x00,
    0x20,
    0x01, /* 103D MOV AC0, dbl(*(#002001h)) */
    0x4A,
    0x7E, /* 1043 B 1043h */
};
#define PROG_END 0x1043u

/* The called routine, at byte 1100h (word 880h). */
static const u8 sub[] = {
    0x22,
    0x5A, /* MOV T1, AR2 */
    0x48,
    0x04, /* RET */
};

/* A second program: a software interrupt, memory multiplies and bit
 * instructions, POP to memory. */
static const u8 prog2[] = {
    0x46,
    0xB2, /* 1000 BCLR INTM */
    0xFB,
    0x92,
    0x00,
    0x01,
    0x98, /* 1002 MOV #1, mmap(@IVPD) */
    0xEC,
    0x31,
    0x4E,
    0x00,
    0xF0,
    0x00, /* 1007 AMAR *(#00F000h), XSP */
    0x78,
    0xE0,
    0x00,
    0x02, /* 100D MOV #0E000h, SSP */
    0x95,
    0x02, /* 1011 INTR #2 */
    0xFB,
    0x31,
    0x00,
    0x03,
    0x00,
    0x21,
    0x00, /* 1013 MOV #3, *(#002100h) */
    0x3C,
    0x54, /* 101A MOV #5, T0 */
    0xD3,
    0x31,
    0x14,
    0x00,
    0x21,
    0x00, /* 101C MPYM *(#002100h), T0, AC1 */
    0xE3,
    0x31,
    0x40,
    0x00,
    0x21,
    0x00, /* 1022 BTSTSET #4, *(#002100h), TC1 */
    0xEC,
    0x06,
    0x19, /* 1028 BTST @3, AC1, TC2 */
    0xB5,
    0x31,
    0x00,
    0x21,
    0x00, /* 102B PSH *(#002100h) */
    0xBB,
    0x31,
    0x00,
    0x21,
    0x02, /* 1030 POP *(#002102h) */
    0x4A,
    0x7E, /* 1035 B 1035h */
};
#define PROG2_END 0x1035u

/* A third: exponent, mantissa, the register-pair moves, BAND and B ACx. */
static const u8 prog3[] = {
    0x3C,
    0x10, /* 1000 MOV #1, AC0 */
    0x10,
    0x08,
    0x10, /* 1002 EXP AC0, T1 */
    0x10,
    0x89,
    0x20, /* 1005 MANT AC0, AC2 :: NEXP AC0, T2 */
    0xEB,
    0x31,
    0x5C,
    0x00,
    0x22,
    0x00, /* 1008 MOV pair(T1), dbl(*(#002200h)) */
    0xED,
    0x31,
    0x8E,
    0x00,
    0x22,
    0x00, /* 100E MOV dbl(*(#002200h)), pair(AR0) */
    0xF2,
    0x31,
    0x00,
    0x10,
    0x00,
    0x22,
    0x00, /* 1014 BAND *(#002200h), #0010h, TC1 */
    0xF3,
    0x31,
    0x00,
    0x01,
    0x00,
    0x22,
    0x00, /* 101B BAND *(#002200h), #0001h, TC2 */
    0x76,
    0x10,
    0x2A,
    0x38, /* 1022 MOV #102Ah, AC3 */
    0x91,
    0x03, /* 1026 B AC3 */
    0x4A,
    0x7E, /* 1028 B 1028h (B AC3 failed) */
    0x4A,
    0x7E, /* 102A B 102Ah */
};
#define PROG3_END 0x102Au

/* A fourth: SUBC, TI's example with AC0 = 43000000h. */
static const u8 prog4[] = {
    0xFB,
    0x31,
    0x02,
    0x00,
    0x00,
    0x23,
    0x00, /* 1000 MOV #0200h, *(#002300h) */
    0x7A,
    0x43,
    0x00,
    0x0A, /* 1007 MOV #4300h << #16, AC0 */
    0xDE,
    0x31,
    0x13,
    0x00,
    0x23,
    0x00, /* 100B SUBC *(#002300h), AC0, AC1 */
    0x4A,
    0x7E, /* 1011 B 1011h */
};
#define PROG4_END 0x1011u

/* A fifth, from the audio DSP's firmware: unsigned memory operands, a
 * pair whose second instruction reads a register the first writes, and a
 * block repeat and a branch first in a pair, whose targets count from
 * after the pair. */
static const u8 prog5[] = {
    0xFB,
    0x31,
    0xFF,
    0xFF,
    0x00,
    0x23,
    0x00, /* 1000 MOV #0FFFFh, *(#002300h) */
    0x3C,
    0x01, /* 1007 MOV #0, AC1 */
    0xDF,
    0x31,
    0x5D,
    0x00,
    0x23,
    0x00, /* 1009 ADD uns(*(#002300h)), AC1, AC1 */
    0xDF,
    0x31,
    0x6F,
    0x00,
    0x23,
    0x00, /* 100F SUB uns(*(#002300h)), AC1, AC2 */
    0x3C,
    0x5A, /* 1015 MOV #5, AR2 */
    0x3C,
    0x9B, /* 1017 MOV #9, AR3 */
    0x3C,
    0x1B,
    0x25,
    0xBA, /* 1019 MOV #1, AR3 || ADD AR3, AR2 */
    0x16,
    0x00,
    0x29, /* 101D MOV #2, BRC0 */
    0x4A,
    0x82,
    0x3D,
    0x00, /* 1020 RPTBLOCAL 1026h || MOV #0, AC0 */
    0x40,
    0x13, /* 1024 ADD #1, AC3 */
    0x40,
    0x26, /* 1026 ADD #2, T2 */
    0x16,
    0x00,
    0x7A, /* 1028 MOV #7, BRC1 */
    0x06,
    0x00,
    0x02,
    0x3D,
    0x14, /* 102B B 1032h || MOV #1, T0 */
    0x3C,
    0x9D, /* 1030 MOV #9, AR5 (skipped) */
    0x4A,
    0x7E, /* 1032 B 1032h */
};
#define PROG5_END 0x1032u

/* A sixth: a single repeat that an interrupt cuts into. */
static const u8 prog6[] = {
    0x46,
    0xB2, /* 1000 BCLR INTM */
    0x3C,
    0x00, /* 1002 MOV #0, AC0 */
    0x4C,
    0x09, /* 1004 RPT #9 */
    0x40,
    0x10, /* 1006 ADD #1, AC0 */
    0x4A,
    0x7E, /* 1008 B 1008h */
};
#define PROG6_END 0x1008u

/* A seventh, one that waits: it goes round a loop that calls the routine,
 * reads two words, and writes and reads a third. */
static const u8 prog7[] = {
    0x46,
    0xB2, /* 1000 BCLR INTM */
    0xFB,
    0x92,
    0x00,
    0x01,
    0x98, /* 1002 MOV #1, mmap(@IVPD) */
    0xEC,
    0x31,
    0x4E,
    0x00,
    0xF0,
    0x00, /* 1007 AMAR *(#00F000h), XSP */
    0x78,
    0xE0,
    0x00,
    0x02, /* 100D MOV #0E000h, SSP */
    0x6C,
    0x00,
    0x11,
    0x00, /* 1011 CALL 001100h */
    0xA0,
    0x31,
    0x00,
    0x21,
    0x00, /* 1015 MOV *(#002100h), AC0 */
    0xA5,
    0x31,
    0x00,
    0x21,
    0x01, /* 101A MOV *(#002101h), T1 */
    0xC0,
    0x31,
    0x00,
    0x21,
    0x02, /* 101F MOV AC0, *(#002102h) */
    0xA1,
    0x31,
    0x00,
    0x21,
    0x02, /* 1024 MOV *(#002102h), AC1 */
    0x4A,
    0x66, /* 1029 B 1011h */
};
#define PROG7_LOOP 0x1011u

/* The interrupt service routine for vector 2, at byte 1180h (word 8C0h). */
static const u8 isr[] = {
    0xAF,
    0x06,
    0x98, /* MOV mmap(@ST1_55), AR7 */
    0x3C,
    0x9E, /* MOV #9, AR6 */
    0x48,
    0x05, /* RETI */
};

static size_t put_block(u8 *f, size_t at, u32 word_addr, const u8 *bytes, size_t n)
{
    u32 words = (u32)((n + 1) / 2), k;
    f[at] = (u8)(word_addr >> 24);
    f[at + 1] = (u8)(word_addr >> 16);
    f[at + 2] = (u8)(word_addr >> 8);
    f[at + 3] = (u8)word_addr;
    f[at + 4] = (u8)(words >> 24);
    f[at + 5] = (u8)(words >> 16);
    f[at + 6] = (u8)(words >> 8);
    f[at + 7] = (u8)words;
    for (k = 0; k < n; k++) {
        f[at + 8 + k] = bytes[k];
    }
    return at + 8 + words * 2;
}

/* Boots an image whose program is code (with the routine above) and runs
 * it until it reaches end or stops. */
static C55xStop boot_and_run(NgAdsp *d, const u8 *code, size_t n, u32 end)
{
    static const u8 vectors[24] = {
        0xCA,
        0x00,
        0x10,
        0x00,
        0x5E,
        0x80,
        0x5F,
        0x80, /* reset: 1000h */
        0x00,
        0x00,
        0x00,
        0x00,
        0x5E,
        0x80,
        0x5F,
        0x80, /* NMI: unused */
        0x00,
        0x00,
        0x11,
        0x80,
        0x5E,
        0x80,
        0x5F,
        0x80, /* 2: 1180h */
    };
    static u8 file[0x2000];
    char err[160];
    size_t at;
    int i;
    memset(file, 0xFF, sizeof file);
    at = put_block(file, NG_ADSP_TABLE, 0x80, vectors, sizeof vectors);
    at = put_block(file, at, 0x800, code, n);
    at = put_block(file, at, 0x880, sub, sizeof sub);
    put_block(file, at, 0x8C0, isr, sizeof isr);
    memset(d, 0, sizeof *d);
    if (!ng_adsp_load(d, file, sizeof file) || !ng_adsp_boot(d, err, (int)sizeof err)) {
        CHECK_EQ("boots", 0, 1);
        return C55X_STOP_BUS;
    }
    CHECK_EQ("reset vector", d->cpu.pc, 0x1000);
    for (i = 0; i < 1000 && d->cpu.pc != end; i++) {
        C55xStop s = c55x_run(&d->cpu, 1);
        if (s != C55X_STOP_BUDGET) {
            return s;
        }
    }
    return C55X_STOP_BUDGET;
}

/* Whether two cores and their memories are in the same state. */
static int same_core(NgAdsp *a, NgAdsp *b)
{
    c55x_settle(&a->cpu);
    c55x_settle(&b->cpu);
    return !memcmp(a->cpu.mmr, b->cpu.mmr, sizeof a->cpu.mmr) &&
           !memcmp(a->cpu.arh, b->cpu.arh, sizeof a->cpu.arh) && a->cpu.reta == b->cpu.reta &&
           a->cpu.cfct == b->cpu.cfct && a->cpu.pc == b->cpu.pc &&
           a->cpu.cycles == b->cpu.cycles &&
           !memcmp(a->ram, b->ram, C55X_RAM_WORDS * sizeof *a->ram);
}

/* The decode cache and the skipping of idle loops change nothing: a core
 * with them and one that decodes and runs every instruction, through the
 * same interrupts and writes from outside. */
static void test_fast(void)
{
    static NgAdsp fast, plain;
    NgAdsp *both[2] = { &fast, &plain };
    u32 rnd = 1, idled = 0, differ = 0, i;
    int k;
    for (k = 0; k < 2; k++) {
        CHECK_EQ("the waiting program runs", boot_and_run(both[k], prog7, sizeof prog7, PROG7_LOOP),
                 C55X_STOP_BUDGET);
    }
    plain.cpu.fast = NULL;
    plain.cpu.mark = NULL;
    plain.cpu.idle_next = ~(u64)0;
    for (i = 0; i < 4000; i++) {
        u32 budget, what;
        rnd = rnd * 1103515245u + 12345u;
        budget = 1 + (rnd >> 16) % (i % 8 ? 300u : 20000u);
        what = (rnd >> 8) % 32u;
        for (k = 0; k < 2; k++) {
            C55x *c = &both[k]->cpu;
            c55x_run(c, budget);
            switch (what) {
            case 0: /* a word the loop reads */
                c55x_write(c, 0x2100, (u16)i);
                break;
            case 1:
                c55x_write(c, 0x2101, (u16)i);
                break;
            case 2: /* the word it writes and reads */
                c55x_write(c, 0x2102, (u16)i);
                break;
            case 3: /* its stack */
                c55x_write(c, 0xEFFF, (u16)i);
                break;
            case 4: /* its code: MOV T1, AR2 or AR3 */
                c55x_write(c, 0x880, (u16)(0x225A | (i & 1)));
                break;
            case 5:
            case 6: /* an interrupt */
                c55x_settle(c);
                c->mmr[C55X_IER0] = 1u << 2;
                c55x_raise(c, 2);
                break;
            default:
                break;
            }
        }
        idled += fast.cpu.idling;
        if (i % 3 == 0) {
            differ += !same_core(&fast, &plain);
        }
    }
    CHECK_EQ("the loop was skipped, most of the time", idled > 1000, 1);
    CHECK_EQ("no difference from running every instruction", differ, 0);
    CHECK_EQ("the changed routine ran", fast.cpu.mmr[C55X_AR0 + 3] != 0, 1);
    ng_adsp_free(&fast);
    ng_adsp_free(&plain);
}

void test_c55x(void)
{
    NgAdsp d;
    C55x *c = &d.cpu;
    u16 v;
    static const u8 bad_read[] = { 0xA0, 0x31, 0x70, 0x00, 0x00 }; /* MOV *(#700000h), AC0 */
    static const u8 idle[] = { 0x7A, 0x00, 0x00, 0x1C };           /* IDLE (not modelled) */

    CHECK_EQ("program runs", boot_and_run(&d, prog, sizeof prog, PROG_END), C55X_STOP_BUDGET);
    CHECK_EQ("program ends", c->pc, PROG_END);

    /* D-unit arithmetic: SXMD extends T0; M40 = 0 overflows at bit 31,
     * SATD saturates and sets ACOV1 */
    CHECK_EQ("ADD T0, AC0", (u32)c55x_ac(c, 0), 0x1239);
    CHECK_EQ("saturated AC1", (u32)c55x_ac(c, 1), 0x7FFFFFFF);
    CHECK_EQ("AC1 guard bits", (u32)(c55x_ac(c, 1) >> 32), 0);
    CHECK_EQ("ACOV1", (c->mmr[C55X_ST0] >> 9) & 1, 1);

    /* fast-return call: the paired MOV ran before the call; RETA, CFCT and
     * the stack pointers are back after the return */
    CHECK_EQ("paired MOV before the call", c->mmr[C55X_AR0 + 2], 7);
    CHECK_EQ("SP after return", c->mmr[C55X_SP], 0xF000);
    CHECK_EQ("SSP after return", c->mmr[C55X_SSP], 0xE000);
    CHECK_EQ("RETA restored", c->reta, 0);
    CHECK_EQ("RETA was pushed to the data stack", d.ram[0xEFFF], 0);

    /* repeats */
    CHECK_EQ("RPT #3 runs 4 times", (u32)c55x_ac(c, 2), 4);
    CHECK_EQ("RPTBLOCAL with BRC0 = 2 runs 3 times", (u32)c55x_ac(c, 3), 3);
    CHECK_EQ("loop's last instruction too", c->mmr[C55X_T0 + 2], 6);
    CHECK_EQ("BRC0 ends at 0", c->mmr[C55X_BRC0], 0);
    CHECK_EQ("no loop left", c->loops, 0);

    /* conditional execution */
    CHECK_EQ("XCC true executes", c->mmr[C55X_AR0 + 4], 9);
    CHECK_EQ("XCC false skips", c->mmr[C55X_AR0 + 5], 0);

    /* memory-mapped registers: ST0_55 bits 8-0 are DP[15:7]; the protected
     * alias at 06h hides TC1 */
    CHECK_EQ("ST0_55 read", c55x_read(c, C55X_ST0, &v), 1);
    CHECK_EQ("ST0_55 DP bits", v & 0x1FF, 0x1280 >> 7);
    CHECK_EQ("ST0_55 TC1", (v >> 13) & 1, 1);
    CHECK_EQ("ST0 alias read", c55x_read(c, 0x06, &v), 1);
    CHECK_EQ("ST0 alias hides TC1", (v >> 13) & 1, 0);
    CHECK_EQ("reserved MMR", c55x_read(c, 0x05, &v), 0);

    /* long words: the most significant word at the address, the other one
     * before it when the address is odd */
    CHECK_EQ("Lmem MSW", d.ram[0x2001], 0x0000);
    CHECK_EQ("Lmem LSW", d.ram[0x2000], 0x1239);
    ng_adsp_free(&d);

    CHECK_EQ("program 2 runs", boot_and_run(&d, prog2, sizeof prog2, PROG2_END),
             C55X_STOP_BUDGET);
    CHECK_EQ("program 2 ends", c->pc, PROG2_END);

    /* INTR: the ISR ran with INTM set; RETI restored ST1 and the stacks */
    CHECK_EQ("ISR ran", c->mmr[C55X_AR0 + 6], 9);
    CHECK_EQ("INTM set in the ISR", (c->mmr[C55X_AR0 + 7] >> 11) & 1, 1);
    CHECK_EQ("INTM back after RETI", (c->mmr[C55X_ST1] >> 11) & 1, 0);
    CHECK_EQ("SP after RETI", c->mmr[C55X_SP], 0xF000);
    CHECK_EQ("SSP after RETI", c->mmr[C55X_SSP], 0xE000);

    /* memory multiply, bit instructions, POP to memory */
    CHECK_EQ("MPYM Smem, T0, AC1", (u32)c55x_ac(c, 1), 15);
    CHECK_EQ("BTSTSET tests the old bit", (c->mmr[C55X_ST0] >> 13) & 1, 0);
    CHECK_EQ("BTSTSET sets the bit", d.ram[0x2100], 0x13);
    CHECK_EQ("BTST @3, AC1", (c->mmr[C55X_ST0] >> 12) & 1, 1);
    CHECK_EQ("PSH then POP Smem", d.ram[0x2102], 0x13);

    /* a hardware interrupt: flagged, enabled, INTM = 0: taken before the
     * next instruction, its flag cleared; RETI returns to the loop */
    c->mmr[C55X_AR0 + 6] = 0;
    c->mmr[C55X_IER0] = 1u << 2;
    c55x_raise(c, 2);
    CHECK_EQ("IFR0 flagged", c->mmr[C55X_IFR0], 1u << 2);
    c55x_run(c, 1);
    CHECK_EQ("ISR entered, its first instruction run", c->pc, 0x1183);
    CHECK_EQ("flag cleared on entry", c->mmr[C55X_IFR0], 0);
    c55x_run(c, 10);
    CHECK_EQ("hardware ISR ran", c->mmr[C55X_AR0 + 6], 9);
    CHECK_EQ("back in the loop", c->pc, PROG2_END);
    c->mmr[C55X_ST1] |= C55X_ST1_INTM;
    c->mmr[C55X_AR0 + 6] = 0;
    c55x_raise(c, 2);
    c55x_run(c, 5);
    CHECK_EQ("INTM = 1 holds it off", c->mmr[C55X_AR0 + 6], 0);
    CHECK_EQ("still flagged", c->mmr[C55X_IFR0], 1u << 2);
    ng_adsp_free(&d);

    CHECK_EQ("program 3 runs", boot_and_run(&d, prog3, sizeof prog3, PROG3_END),
             C55X_STOP_BUDGET);
    CHECK_EQ("EXP of 1", c->mmr[C55X_T0 + 1], 30);
    CHECK_EQ("NEXP of 1", c->mmr[C55X_T0 + 2], (u16)-30);
    CHECK_EQ("MANT of 1 (high)", (u32)(c55x_ac(c, 2) >> 32), 0x40);
    CHECK_EQ("MANT of 1 (low)", (u32)c55x_ac(c, 2), 0);
    CHECK_EQ("pair store MSW", d.ram[0x2200], 30);
    CHECK_EQ("pair store LSW", d.ram[0x2201], 0xFFE2);
    CHECK_EQ("pair load AR0", c->mmr[C55X_AR0], 30);
    CHECK_EQ("pair load AR1", c->mmr[C55X_AR0 + 1], 0xFFE2);
    CHECK_EQ("BAND: 1Eh AND 10h sets TC1", (c->mmr[C55X_ST0] >> 13) & 1, 1);
    CHECK_EQ("BAND: 1Eh AND 1 clears TC2", (c->mmr[C55X_ST0] >> 12) & 1, 0);
    CHECK_EQ("B AC3", c->pc, 0x102A);
    ng_adsp_free(&d);

    CHECK_EQ("program 4 runs", boot_and_run(&d, prog4, sizeof prog4, PROG4_END),
             C55X_STOP_BUDGET);
    CHECK_EQ("SUBC: (AC0 - 200h << 15) << 1 + 1", (u32)c55x_ac(c, 1), 0x84000001u);
    CHECK_EQ("SUBC: AC1 bits 39-32", (u32)(c55x_ac(c, 1) >> 32), 0);
    CHECK_EQ("SUBC: CARRY", (c->mmr[C55X_ST0] >> 11) & 1, 1);
    ng_adsp_free(&d);

    CHECK_EQ("program 5 runs", boot_and_run(&d, prog5, sizeof prog5, PROG5_END),
             C55X_STOP_BUDGET);
    CHECK_EQ("ADD uns(Smem): not sign-extended", (u32)c55x_ac(c, 1), 0xFFFFu);
    CHECK_EQ("SUB uns(Smem)", (u32)c55x_ac(c, 2), 0);
    CHECK_EQ("pair: the second reads AR3 as it was", c->mmr[C55X_AR0 + 2], 14);
    CHECK_EQ("pair: the first writes AR3", c->mmr[C55X_AR0 + 3], 1);
    CHECK_EQ("RPTBLOCAL in a pair: both repeated (AC3)", (u32)c55x_ac(c, 3), 3);
    CHECK_EQ("RPTBLOCAL in a pair: both repeated (T2)", c->mmr[C55X_T0 + 2], 6);
    CHECK_EQ("a BRC1 write loads BRS1", c->mmr[C55X_BRS1], 7);
    CHECK_EQ("B in a pair: from after the pair", c->mmr[C55X_AR0 + 5], 0);
    CHECK_EQ("B in a pair: the partner runs", c->mmr[C55X_T0], 1);
    ng_adsp_free(&d);

    /* an interrupt during a single repeat: RETI returns into it and the
     * repeat runs to its end (the firmware's task switch relies on it) */
    {
        int i;
        boot_and_run(&d, prog6, sizeof prog6, 0x1006);
        for (i = 0; i < 3; i++) {
            c55x_run(c, 1);
        }
        CHECK_EQ("three runs of the repeat", (u32)c55x_ac(c, 0), 3);
        c->mmr[C55X_IVPD] = 1; /* the vectors at byte 100h */
        c->mmr[C55X_IER0] = 1u << 2;
        c55x_raise(c, 2);
        for (i = 0; i < 40 && c->pc != PROG6_END; i++) {
            c55x_run(c, 1);
        }
        CHECK_EQ("the ISR ran in the repeat", c->mmr[C55X_AR0 + 6], 9);
        CHECK_EQ("the repeat finished after RETI", (u32)c55x_ac(c, 0), 10);
        CHECK_EQ("past the repeat", c->pc, PROG6_END);
        ng_adsp_free(&d);
    }

    /* a load table block whose end wraps past 2^32 is not in RAM */
    {
        static const u8 word[2] = { 0x12, 0x34 };
        static u8 file[0x2000];
        char err[160];
        memset(file, 0xFF, sizeof file);
        put_block(file, put_block(file, NG_ADSP_TABLE, 0x80, word, 2), 0xFFFFFFFEu, prog6, 8);
        memset(&d, 0, sizeof d);
        CHECK_EQ("load table block that wraps", ng_adsp_load(&d, file, sizeof file) && ng_adsp_boot(&d, err, (int)sizeof err), 0);
        ng_adsp_free(&d);
    }

    /* strict mode */
    CHECK_EQ("read outside the memory stops", boot_and_run(&d, bad_read, sizeof bad_read, 0x1005),
             C55X_STOP_BUS);
    CHECK_EQ("stopped at the instruction", c->pc, 0x1000);
    ng_adsp_free(&d);
    CHECK_EQ("unmodelled instruction stops", boot_and_run(&d, idle, sizeof idle, 0x1004),
             C55X_STOP_UNMODELLED);
    ng_adsp_free(&d);

    test_fast();
}

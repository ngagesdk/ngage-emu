/* The audio DSP's C55x core and its boot: a small flash image in the
 * layout of the real one (a load table at 1000h whose first block holds the
 * vector table), hand-assembled from TI SPRU374G Table 6-1. */
#include "adsp.h"
#include "test.h"

#include <stdio.h>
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

/* ---- single instructions ---- */

/* One instruction (or pair, or an XCC and what it controls) at byte 1000h, and the state before and after
 * it as "NAME=hex" words: ACn, Tn, ARn, CDP, SP, TRNn, BKxx, BSAxx, the
 * status bits by name, ARnLC, and [address] for a word of memory. What
 * before does not name is 0, but for SXMD = 1. */
typedef struct
{
    const char *what;
    u8 n, code[7];
    const char *before, *after;
} Example;

static const Example examples[] = {
    /* the worked examples of SPRU374G */
    { "MANT AC0, AC1 :: NEXP AC0, T1", 3, { 0x10, 0x49, 0x10 }, "AC0=210A0A0A0A AC1=FFFFFFF001", "AC0=210A0A0A0A AC1=42141414 T1=7" },
    { "MANT AC0, AC1 :: NEXP AC0, T1 (2)", 3, { 0x10, 0x49, 0x10 }, "AC0=E8040000 AC1=FFFFFFF001", "AC0=E8040000 AC1=74020000 T1=1" },
    { "EXP AC0, T1", 3, { 0x10, 0x08, 0x10 }, "AC0=FFFFFFFFCB", "AC0=FFFFFFFFCB T1=19" },
    { "SFTSC AC2, T1", 2, { 0x5C, 0xA6 }, "AC2=80AA001234 T1=5 SATD=1", "AC2=FF80000000 CARRY=1 ACOV2=1" },
    { "SFTSC AC0, #-5, AC1", 3, { 0x10, 0x46, 0x3B }, "AC0=FF87650055", "AC1=FFFC3B2802 CARRY=1 ACOV1=0" },
    { "BCNT AC1, AC2, TC1, T1", 3, { 0x10, 0x1A, 0x90 }, "AC1=7E23554FC0 AC2=0FE3405678", "T1=B TC1=1" },
    { "ADDSUB T1, *AR1, AC1", 3, { 0xDE, 0x21, 0x58 }, "AC1=23000000 T1=4000 AR1=201 [201]=E300", "AC1=2300A300 CARRY=1 ACOV1=0" },
    { "ADDSUBCC *AR1, AC0, TC2, AC1", 3, { 0xDE, 0x21, 0x11 }, "AC0=EC000000 AR1=200 [200]=3300 TC2=1", "AC1=11F000000 ACOV1=1 CARRY=1" },
    { "ADDSUB2CC *AR2, AC0, T1, TC1, TC2, AC2", 3, { 0xDD, 0x41, 0x26 }, "AC0=EC000000 AR2=201 [201]=3300 T1=2 TC1=1", "AC2=EC00CC00 ACOV2=1 CARRY=0" },
    { "FIRSADD *AR0, *AR1, *CDP, AC0, AC1", 4, { 0x85, 0x00, 0x8C, 0x04 }, "AC0=69000000 AC1=230000 AR0=200 AR1=201 CDP=202 [200]=3400 [201]=EF00 [202]=A067", "AC0=23000000 AC1=FFD8ED3F00 CARRY=1 ACOV0=0 ACOV1=0" },
    { "FIRSSUB *AR0, *AR1, *CDP, AC0, AC1", 4, { 0x85, 0x00, 0x8C, 0x14 }, "AC0=69000000 AC1=230000 AR0=200 AR1=201 CDP=202 [200]=3400 [201]=EF00 [202]=A067", "AC0=45000000 AC1=FFD8ED3F00 CARRY=0 ACOV0=0 ACOV1=0" },
    { "LMS *AR0, *AR1, AC0, AC1", 4, { 0x86, 0x00, 0x81, 0xC0 }, "AC0=11112222 AC1=10000000 AR0=200 AR1=201 [200]=1000 [201]=2000", "AC0=21110000 AC1=12000000 CARRY=0" },
    { "SQDST *AR0, *AR1, AC0, AC1", 4, { 0x86, 0x00, 0x81, 0xE0 }, "AC0=FFABCD0000 AR0=200 AR1=201 [200]=55 [201]=AA", "AC0=FFFFAB0000 AC1=1BB18229 CARRY=0" },
    { "ABDST *AR0+, *AR1, AC0, AC1", 4, { 0x86, 0x04, 0x81, 0xF0 }, "AC1=E8000000 AR0=202 AR1=302 [202]=3400 [302]=EF00", "AC0=45000000 AR0=203 AR1=302 CARRY=0" },
    { "MPYMR *AR0+, T0, AC1 :: MOV HI(AC0 << T2), *AR1+", 4, { 0x87, 0x04, 0x91, 0x01 }, "AC0=FF84211234 AR0=200 AR1=300 T0=4000 T2=4 [200]=4000 [300]=1111 FRCT=1", "AC1=20000000 AR0=201 AR1=301 [300]=4211" },
    { "ROL CARRY, AC1, TC2, AC1", 3, { 0x12, 0x13, 0x12 }, "AC1=FE3405678 TC2=1", "AC1=C680ACF1 TC2=1 CARRY=1" },
    { "ROR TC2, AC0, TC2, AC1", 3, { 0x12, 0x03, 0x1B }, "AC0=5FB0001234 TC2=1", "AC1=D800091A TC2=0" },
    { "SAT AC0, AC1", 2, { 0x54, 0x4C }, "AC0=EF0FF08023", "AC1=FF80000000 ACOV1=1" },
    { "SATR AC0, AC1", 2, { 0x54, 0x4D }, "AC0=7FFF8000", "AC1=7FFF0000 ACOV1=1" },
    { "SFTCC AC0, TC1: one sign bit", 2, { 0x5A, 0x02 }, "AC0=FF87650055", "AC0=FF87650055 TC1=1" },
    { "SFTCC AC0, TC2: two", 2, { 0x5A, 0x03 }, "AC0=12340000 TC2=1", "AC0=24680000 TC2=0" },
    /* rules it states without an example */
    { "ROUND to the nearest, a tie to even", 2, { 0x54, 0x0A }, "AC0=28000 RDM=1", "AC0=20000" },
    { "ROUND to the nearest, a tie from odd", 2, { 0x54, 0x0A }, "AC0=38000 RDM=1", "AC0=40000" },
    { "ROUND to infinity", 2, { 0x54, 0x0A }, "AC0=28000", "AC0=30000" },
    { "MACR saturates after rounding, CARRY stays", 2, { 0x56, 0x11 }, "AC0=7FFF7FFF AC1=10000 T0=1 SATD=1 CARRY=1", "AC0=7FFF0000 ACOV0=1 CARRY=1" },
    { "MPY of 8000h by 8000h under SMUL", 2, { 0x58, 0x00 }, "AC0=FF80000000 T0=8000 FRCT=1 SMUL=1 SATD=1", "AC0=7FFFFFFF ACOV0=0" },
    { "ADDV", 2, { 0x54, 0x10 }, "AC0=5 AC1=FFFFFE0000", "AC0=7" },
    { "CMPAND AR0 == AR1, !TC2, TC1", 3, { 0x12, 0x81, 0x9A }, "AR0=5 AR1=5", "TC1=1" },
    { "CMPOR AR0 == AR1, TC2, TC1", 3, { 0x12, 0x82, 0x92 }, "AR0=5 AR1=6 TC1=1", "TC1=0" },
    { "SWAP AR0, AR2", 2, { 0x5E, 0x08 }, "AR0=1 AR2=2", "AR0=2 AR2=1" },
    { "NOP_16 || NOP", 3, { 0x5E, 0x80, 0x21 }, "AR4=1", "AR4=1" },
    { "SWAP4 AR4, T0", 2, { 0x5E, 0x2C }, "AR4=1 AR7=2 T0=3 T3=4", "AR4=3 AR7=4 T0=1 T3=2" },
    { "XOR k16 << #16, AC0, AC1", 4, { 0x7A, 0x12, 0x34, 0x18 }, "AC0=FF00005678", "AC1=FF12345678" },
    { "MOV AC0, *AR1, *AR2", 3, { 0x80, 0x21, 0x08 }, "AC0=45000030 AR1=200 AR2=201", "[200]=30 [201]=4500" },
    { "MOV *AR1, *AR2, AC0", 3, { 0x81, 0x21, 0x08 }, "AR1=200 AR2=201 [200]=1234 [201]=8765", "AC0=FF87651234" },
    { "MOV *AR1+, *AR1, AC0: both from the old AR1", 3, { 0x81, 0x24, 0x88 }, "AR1=200 [200]=1 [201]=2", "AC0=10001 AR1=201" },
    { "MACM *AR2+, uns(*AR3), AC0 >> #16, AC1", 4, { 0x86, 0x45, 0x81, 0x44 }, "AC0=50000 AR2=200 AR3=201 [200]=FFFF [201]=8000", "AC1=FFFFFF8005 AR2=201" },
    { "MASM T3 = *AR1, T3, AC0 :: MOV *AR2 << #16, AC1", 4, { 0x86, 0x21, 0x01, 0x8E }, "AC0=100 T3=2 AR1=200 AR2=201 [200]=3 [201]=7", "AC0=FA AC1=70000 T3=3" },
    { "ADD *AR1 << #16, AC0, AC1 :: MOV HI(AC1 << T2), *AR2", 4, { 0x87, 0x21, 0x01, 0x80 }, "AC0=1 AC1=120000 T2=4 AR1=200 AR2=201 [200]=3", "AC1=30001 [201]=120" },
    { "MACMZ *AR1, *CDP+, AC0", 3, { 0xD0, 0x21, 0x01 }, "AC0=1 AR1=200 CDP=300 [200]=FFFE [300]=3", "AC0=FFFFFFFFFB [201]=FFFE CDP=301" },
    { "DELAY *AR1", 2, { 0xB6, 0x21 }, "AR1=200 [200]=5", "[201]=5" },
    { "MOV *AR1, BRC1", 3, { 0xDC, 0x21, 0x23 }, "AR1=200 [200]=5", "BRC1=5 BRS1=5" },
    { "MOV BK47, *AR1", 3, { 0xE5, 0x21, 0xA8 }, "AR1=200 BK47=5", "[200]=5" },
    { "MOV rnd(*AR1 << T0), AC1", 3, { 0xDD, 0x21, 0x53 }, "AR1=200 [200]=FFFF T0=F", "AC1=0" },
    { "ADD *AR1 << #16: no carry leaves CARRY", 3, { 0xDE, 0x21, 0x04 }, "AR1=200 [200]=1 CARRY=1", "AC0=10000 CARRY=1" },
    { "SUB *AR1 << #16: no borrow leaves CARRY", 3, { 0xDE, 0x21, 0x05 }, "AC0=20000 AR1=200 [200]=1", "AC0=10000 CARRY=0" },
    { "SUB AC0, *AR1 << #16, AC1", 3, { 0xDE, 0x21, 0x16 }, "AC0=1 AR1=200 [200]=1", "AC1=FFFF CARRY=1" },
    { "ADD *AR1, CARRY, AC0", 3, { 0xDF, 0x21, 0x08 }, "AC0=1 AR1=200 [200]=FFFF CARRY=1", "AC0=1 CARRY=1" },
    { "SUB uns(*AR1), BORROW, AC0", 3, { 0xDF, 0x21, 0x0B }, "AC0=10000 AR1=200 [200]=FFFF", "AC0=0 CARRY=1" },
    { "MOV high_byte(*AR1), T0", 3, { 0xDF, 0x21, 0x40 }, "AR1=200 [200]=8012", "T0=FF80" },
    { "MOV uns(low_byte(*AR1)), AC0", 3, { 0xDF, 0x21, 0x03 }, "AR1=200 [200]=1280", "AC0=80" },
    { "MOV high_byte(*AR1) << #8, AC1", 3, { 0xE2, 0x21, 0x48 }, "AR1=200 [200]=8012", "AC1=FFFFFF8000" },
    { "MOV AC0, high_byte(*AR1)", 3, { 0xE5, 0x21, 0x04 }, "AC0=6788 AR1=200 [200]=6903", "[200]=8803" },
    { "ADD #1, *AR1 saturates, for ACOV0", 4, { 0xF7, 0x21, 0x00, 0x01 }, "AR1=200 [200]=7FFF SATD=1", "[200]=7FFF ACOV0=1 CARRY=0" },
    { "MPYMU *AR1, T0, AC0: both unsigned", 3, { 0xD3, 0x21, 0x0C }, "AR1=200 [200]=FFFF T0=FFFF", "AC0=FFFE0001" },
    { "PSH T0, *AR1", 3, { 0xE4, 0x21, 0x40 }, "T0=1 AR1=200 [200]=2 SP=302", "SP=300 [300]=1 [301]=2" },
    { "POP T0, *AR1", 3, { 0xE4, 0x21, 0x44 }, "AR1=200 SP=300 [300]=1 [301]=2", "T0=1 [200]=2 SP=302" },
    { "MOV HI(AC0 << T0), *AR1", 3, { 0xE7, 0x21, 0x08 }, "AC0=1234 T0=8 AR1=200", "[200]=12" },
    { "MOV HI(saturate(AC0)), *AR1", 3, { 0xE8, 0x21, 0x04 }, "AC0=123450000 AR1=200", "[200]=7FFF ACOV0=0" },
    { "MOV uns(HI(saturate(AC0))), *AR1", 3, { 0xE8, 0x21, 0x06 }, "AC0=123450000 AR1=200", "[200]=FFFF" },
    { "MOV AC0 << #-4, *AR1", 3, { 0xE9, 0x21, 0x3C }, "AC0=12345 AR1=200", "[200]=1234" },
    { "MOV rnd(HI(AC0 << #8)), *AR1", 4, { 0xFA, 0x21, 0x08, 0x01 }, "AC0=1294 AR1=200", "[200]=13" },
    { "MOV uns(saturate(AC0)), dbl(*AR1)", 3, { 0xEB, 0x21, 0x0B }, "AC0=123450000 AR1=200", "[200]=FFFF [201]=FFFF" },
    { "MOV AC0 >> #1, dual(*AR1)", 3, { 0xEB, 0x21, 0x0D }, "AC0=80010003 AR1=200", "[200]=C000 [201]=1" },
    { "ADD dual(*AR1), AC0: each half by itself", 3, { 0xEE, 0x21, 0x00 }, "AC0=7FFF7FFF AR1=200 [200]=1 [201]=1 SATD=1", "AC0=7FFF7FFF ACOV0=1 CARRY=0" },
    { "SUB dual(*AR1), T0, AC0", 3, { 0xEE, 0x21, 0x06 }, "T0=5 AR1=200 [200]=2 [201]=6", "AC0=3FFFF" },
    { "ADDSUB T2, *AR1, AC0, both negative", 3, { 0xDE, 0x21, 0x88 }, "T2=FFF3 AR1=200 [200]=FE00 SATD=1", "AC0=FFFDF3FE0D ACOV0=0" },
    { "SUBADD T2, *AR1, AC0, both negative", 3, { 0xDE, 0x21, 0x89 }, "T2=FFF3 AR1=200 [200]=FE00 SATD=1", "AC0=FFFE0DFDF3 ACOV0=0" },
    { "SUBADD T0, dual(*AR1), AC0", 3, { 0xEE, 0x21, 0x0E }, "T0=5 AR1=200 [200]=7 [201]=6", "AC0=2000B" },
    { "MOV *(CDP + T0), dbl(*AR1)", 3, { 0xEF, 0x21, 0x0B }, "T0=5 CDP=200 AR1=300 [200]=3400 [201]=FD3", "CDP=205 [300]=3400 [301]=FD3" },
    { "MOV dbl(*AR3+), *CDP", 3, { 0xEF, 0x63, 0x0C }, "AR3=200 CDP=300 [200]=1 [201]=2", "AR3=202 [300]=1 [301]=2" },
    /* the low half of a 32-bit multiply in the firmware (021081) */
    { "MAC *AR4-, uns(*CDP+), AC3 :: MPY *AR7, uns(*CDP+), AC1", 4, { 0x82, 0x8B, 0x85, 0x74 }, "AC3=1 AR4=200 AR7=201 CDP=300 [200]=FFFF [201]=2 [300]=8000", "AC3=FFFFFF8001 AC1=10000 AR4=1FF CDP=301" },
    /* circular buffers: SPRU371F examples 6-1 and 6-2, and beyond */
    { "circular, from BSA01 on", 2, { 0xA0, 0x23 }, "AR1LC=1 BK03=3 BSA01=A02 AR1=2 [A04]=7", "AC0=7 AR1=0" },
    { "circular, the start in the pointer", 2, { 0xA0, 0x23 }, "AR1LC=1 BK03=3 AR1=A02 [A02]=7", "AC0=7 AR1=A00" },
    { "circular, backwards", 2, { 0xA0, 0x25 }, "AR1LC=1 BK03=3 AR1=A00 [A00]=7", "AC0=7 AR1=A02" },
    { "circular, AR4 has BK47", 2, { 0xA0, 0x83 }, "AR4LC=1 BK03=9 BK47=2 BSA45=300 AR4=1 [301]=7", "AC0=7 AR4=0" },
    { "circular by .CR", 3, { 0xA0, 0x23, 0x9D }, "BK03=3 AR1=A02 [A02]=7", "AC0=7 AR1=A00" },
    { "linear by .LR", 3, { 0xA0, 0x23, 0x9C }, "AR1LC=1 BK03=3 BSA01=5 AR1=A02 [A02]=7", "AC0=7 AR1=A03" },
    { "AADD T0, AR1, circular", 3, { 0x14, 0x40, 0x90 }, "AR1LC=1 BK03=8 AR1=17 T0=3", "AR1=12" },
    { "*(AR1 + T0B)", 2, { 0xA0, 0x3D }, "AR1=204 T0=4 [204]=7", "AC0=7 AR1=202" },
    { "*(AR1 - T0B)", 2, { 0xA0, 0x3F }, "AR1=202 T0=4 [202]=7", "AC0=7 AR1=204" },
    /* soft-dual pairs, as in the firmware (at 45301C, 01F91F, 0210A8) */
    { "MOV *AR2-, AC1 || MOV *AR3, AC0, both uns()", 6, { 0x8D, 0x49, 0x8F, 0xDF, 0x15, 0x05 }, "AR2=200 AR3=201 [200]=8001 [201]=2", "AC1=8001 AC0=2 AR2=1FF" },
    { "MOV *AR0, AR4 || MOV *AR2, T1", 4, { 0x8A, 0x01, 0x0C, 0xA5 }, "AR0=200 AR2=201 [200]=1 [201]=2", "AR4=1 T1=2" },
    { "MPYMU *AR1+, T1, AC1 || MOV HI(AC1), *AR4", 5, { 0x8D, 0x26, 0x03, 0xBD, 0x1D }, "AC1=50000 AR1=200 AR4=201 [200]=8000 T1=8000", "[201]=5 AR1=201 AC1=40000000" },
    { "MOV T0, *AR1 || MOV *AR1, T1: the load sees the old word", 4, { 0x8C, 0x20, 0x84, 0xA5 }, "T0=1 AR1=200 [200]=2", "T1=2 [200]=1" },
    /* the MP3 decoder's */
    { "SUB dbl(*AR2(T0)), AC2 || MOV AC3, dbl(*AR3(T0))", 6, { 0x8E, 0x5D, 0xFD, 0xEB, 0xA2, 0x38 }, "AC2=7 AC3=10002 AR2=200 AR3=300 T0=2 [203]=3", "AC2=4 [302]=1 [303]=2" },
    { "MOV dbl(*AR1(T0)), AC2 || AADD #3Eh, AR4", 6, { 0x8E, 0x2B, 0xCD, 0x1C, 0x28, 0x3E }, "AR1=200 T0=2 AR4=100 [202]=1 [203]=2", "AC2=10002 AR4=13E" },
    { "MOV dbl(*CDP+), AC0 || ASUB #8, AR1", 6, { 0x8E, 0x91, 0x9D, 0x1E, 0x08, 0x08 }, "CDP=200 AR1=100 [200]=1 [201]=2", "AC0=10002 CDP=202 AR1=F8" },
    { "MOV AC0, *AR2+ || AADD #1, T3", 5, { 0x8C, 0x43, 0x70, 0x14, 0x01 }, "AC0=5 AR2=200", "[200]=5 AR2=201 T3=1" },
    { "ASUB #40h, AR4 || PSH AR3, AR4: pushes the new AR4", 5, { 0x14, 0x40, 0xC6, 0x39, 0xBC }, "AR3=1 AR4=50 SP=300", "AR4=10 SP=2FE [2FE]=1 [2FF]=10" },
    { "MOV *AR4, AC0 || AADD #1, AR4: reads at the old AR4", 5, { 0xA0, 0x81, 0x15, 0x01, 0xC4 }, "AR4=200 [200]=7 [201]=8", "AC0=7 AR4=201" },
    /* the cellular DSP's: dual moves, and its Viterbi decoder's */
    { "MOV *AR2+, *AR3 || MOV AR2, T3: takes the new AR2", 5, { 0x80, 0x45, 0x84, 0x23, 0xA7 }, "AR2=200 AR3=300 [200]=7", "[300]=7 AR2=201 T3=201" },
    { "MAXDIFF AC0, AC1, AC2, AC3", 3, { 0x10, 0x8C, 0x70 }, "AC0=50001 AC1=30004 TRN0=8000 TRN1=2", "AC2=50004 AC3=FFFFFE0003 TRN0=4000 TRN1=8001" },
    { "MINDIFF AC0, AC1, AC2, AC3", 3, { 0x10, 0x8E, 0x70 }, "AC0=50001 AC1=30004", "AC2=30001 AC3=FFFFFE0003 TRN0=8000 TRN1=0" },
    { "DMAXDIFF AC0, AC1, AC2, AC3, TRN1", 3, { 0x10, 0x8D, 0x71 }, "AC0=5 AC1=7 TRN0=2", "AC2=7 AC3=2 TRN0=2 TRN1=8000" },
    { "DMINDIFF AC0, AC1, AC2, AC3, TRN0", 3, { 0x10, 0x8F, 0x70 }, "AC0=5 AC1=7 TRN0=2", "AC2=5 AC3=2 TRN0=1" },
    { "XCC TC1 & !TC2, true, controls a pair", 6, { 0x96, 0x69, 0x24, 0x56, 0x5D, 0x05 }, "TC1=1 T1=8 T2=2 AC0=1", "T2=A AC0=100" },
    { "XCC TC1 & !TC2, false, controls a pair", 6, { 0x96, 0x69, 0x24, 0x56, 0x5D, 0x05 }, "T1=8 T2=2 AC0=1", "T2=2 AC0=1" },
};

/* The register or bit of a name; its width in *bits, a bit's place in *at. */
static u16 *named(C55x *c, const char *name, int *at, int *bits)
{
    static const struct
    {
        const char *name;
        u8 r, at, bits;
    } regs[] = {
        { "CDP", C55X_CDP, 0, 16 },
        { "SP", C55X_SP, 0, 16 },
        { "BK03", C55X_BK03, 0, 16 },
        { "BK47", C55X_BK47, 0, 16 },
        { "BSA01", C55X_BSA01, 0, 16 },
        { "BSA45", C55X_BSA01 + 2, 0, 16 },
        { "BRC1", C55X_BRC1, 0, 16 },
        { "BRS1", C55X_BRS1, 0, 16 },
        { "TRN0", C55X_TRN0, 0, 16 },
        { "TRN1", C55X_TRN1, 0, 16 },
        { "ACOV0", C55X_ST0, 10, 1 },
        { "ACOV1", C55X_ST0, 9, 1 },
        { "ACOV2", C55X_ST0, 15, 1 },
        { "CARRY", C55X_ST0, 11, 1 },
        { "TC1", C55X_ST0, 13, 1 },
        { "TC2", C55X_ST0, 12, 1 },
        { "SATD", C55X_ST1, 9, 1 },
        { "FRCT", C55X_ST1, 6, 1 },
        { "RDM", C55X_ST2, 10, 1 },
        { "AR1LC", C55X_ST2, 1, 1 },
        { "AR4LC", C55X_ST2, 4, 1 },
        { "SMUL", C55X_ST3, 1, 1 },
    };
    size_t i;
    for (i = 0; i < sizeof regs / sizeof regs[0]; i++) {
        if (!strcmp(regs[i].name, name)) {
            *at = regs[i].at;
            *bits = regs[i].bits;
            return &c->mmr[regs[i].r];
        }
    }
    *at = 0;
    *bits = 16;
    if (name[0] == '[') {
        return &c->ram[strtoul(name + 1, NULL, 16)];
    }
    if (name[0] == 'T' && !name[2]) {
        return &c->mmr[C55X_T0 + name[1] - '0'];
    }
    if (name[0] == 'A' && name[1] == 'R' && !name[3]) {
        return &c->mmr[C55X_AR0 + name[2] - '0'];
    }
    return NULL;
}

/* Sets the state a list names (check = 0), or compares with it. */
static void state(C55x *c, const Example *e, const char *list, int check)
{
    static const u8 ac[4] = { C55X_AC0L, C55X_AC1L, C55X_AC2L, C55X_AC3L };
    char name[16], what[120];
    unsigned long long v;
    const char *eq;
    char *end;
    for (; (eq = strchr(list, '=')) != NULL && eq - list < (int)sizeof name;
         list = end + strspn(end, " ")) {
        int at, bits;
        memcpy(name, list, (size_t)(eq - list));
        name[eq - list] = 0;
        v = strtoull(eq + 1, &end, 16);
        snprintf(what, sizeof what, "%s: %s", e->what, name);
        if (name[0] == 'A' && name[1] == 'C' && !name[3]) {
            u16 *r = &c->mmr[ac[name[2] - '0']];
            if (check) {
                CHECK_EQ(what, (u32)c55x_ac(c, name[2] - '0'), v);
                CHECK_EQ(what, (u32)(c55x_ac(c, name[2] - '0') >> 32), v >> 32);
            } else {
                r[0] = (u16)v;
                r[1] = (u16)(v >> 16);
                r[2] = (u16)(v >> 32);
            }
        } else {
            u16 *r = named(c, name, &at, &bits);
            if (!r) {
                CHECK_EQ(what, 0, 1);
            } else if (check) {
                CHECK_EQ(what, (*r >> at) & ((1u << bits) - 1), v);
            } else {
                *r = (u16)(*r | v << at);
            }
        }
    }
}

static void test_examples(void)
{
    u16 *ram = (u16 *)malloc(C55X_RAM_WORDS * sizeof *ram);
    size_t i;
    int k;
    for (i = 0; ram && i < sizeof examples / sizeof examples[0]; i++) {
        const Example *e = &examples[i];
        C55x c;
        memset(ram, 0, C55X_RAM_WORDS * sizeof *ram);
        c55x_init(&c, ram, NULL, 0);
        for (k = 0; k < e->n; k++) {
            ram[0x800 + k / 2] |= (u16)(e->code[k] << (k & 1 ? 0 : 8));
        }
        for (; k < 24; k++) { /* NOPs */
            ram[0x800 + k / 2] |= (u16)(0x20 << (k & 1 ? 0 : 8));
        }
        c.mmr[C55X_ST0] = 0;
        c.mmr[C55X_ST1] = C55X_ST1_INTM | C55X_ST1_SXMD;
        c.pc = 0x1000;
        state(&c, e, e->before, 0);
        for (k = 0; k < 2 && c.pc < 0x1000u + e->n; k++) { /* an XCC is a step of its own */
            CHECK_EQ(e->what, c55x_run(&c, 1), C55X_STOP_BUDGET);
        }
        CHECK_EQ(e->what, c.pc, 0x1000u + e->n);
        state(&c, e, e->after, 1);
    }
    free(ram);
}

/* Block repeats that end with a single repeat, and two that end at the same
 * instruction, as the cellular DSP's program has them. */
static void test_loops(void)
{
    static const u8 single[] = {
        0x16, 0x00, 0x29, /* 1000 MOV #2, BRC0 */
        0x4A, 0x84,       /* 1003 RPTBLOCAL 1009h */
        0x40, 0x13,       /* 1005 ADD #1, AC3 */
        0x4C, 0x03,       /* 1007 RPT #3 */
        0x40, 0x12,       /* 1009 ADD #1, AC2 */
        0x4A, 0x7E,       /* 100B B 100Bh */
    };
    static const u8 both[] = {
        0x16, 0x00, 0x29, /* 1000 MOV #2, BRC0 */
        0x16, 0x00, 0x1A, /* 1003 MOV #1, BRC1 */
        0x4A, 0x86,       /* 1006 RPTBLOCAL 100Eh */
        0x40, 0x13,       /* 1008 ADD #1, AC3 */
        0x4A, 0x82,       /* 100A RPTBLOCAL 100Eh */
        0x40, 0x12,       /* 100C ADD #1, AC2 */
        0x40, 0x26,       /* 100E ADD #2, T2 */
        0x4A, 0x7E,       /* 1010 B 1010h */
    };
    static const struct
    {
        const u8 *code;
        u32 n, end, t2;
        u32 ac2;
    } runs[] = { { single, sizeof single, 0x100B, 0, 12 }, { both, sizeof both, 0x1010, 12, 6 } };
    u16 *ram = (u16 *)malloc(C55X_RAM_WORDS * sizeof *ram);
    u32 i, k;
    for (i = 0; ram && i < 2; i++) {
        C55x c;
        memset(ram, 0, C55X_RAM_WORDS * sizeof *ram);
        c55x_init(&c, ram, NULL, 0);
        for (k = 0; k < runs[i].n; k++) {
            ram[0x800 + k / 2] |= (u16)(runs[i].code[k] << (k & 1 ? 0 : 8));
        }
        c.pc = 0x1000;
        CHECK_EQ("loops run", c55x_run(&c, 200), C55X_STOP_BUDGET);
        CHECK_EQ("loops end", c.pc, runs[i].end);
        CHECK_EQ("passes of the outer loop", (u32)c55x_ac(&c, 3), 3);
        CHECK_EQ("passes of the inner one", (u32)c55x_ac(&c, 2), runs[i].ac2);
        CHECK_EQ("its last instruction", c.mmr[C55X_T0 + 2], runs[i].t2);
    }
    free(ram);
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
    CHECK_EQ("MANT of 1 (high)", (u32)(c55x_ac(c, 2) >> 32), 0);
    CHECK_EQ("MANT of 1 (low)", (u32)c55x_ac(c, 2), 0x40000000);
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

    test_examples();
    test_loops();
    test_fast();
}

#include "test.h"
#include "test_programs.h"

#include <stdio.h>
#include <string.h>

static TestRig rig;

#define RUN(p) rig_run(&rig, p, sizeof p)
#define REG(n) rig.cpu.r[n]

static void alu(void)
{
    RUN(prog_alu);
    CHECK_EQ("adds result", REG(1), 0x80000000u);
    CHECK_EQ("adds flags NV", REG(2), 0x900000D3u);
    CHECK_EQ("subs borrow", REG(3), 0xFFFFFFFFu);
    CHECK_EQ("subs flags N, C clear", REG(4), 0x800000D3u);
    CHECK_EQ("adc with carry", REG(6), 11);
    CHECK_EQ("rrx", REG(10), 0xC0000000u);
    CHECK_EQ("rrx flags", REG(12), 0xA00000D3u);
    CHECK_EQ("lsl by 33", REG(13), 0);
}

static void shifts(void)
{
    RUN(prog_shift);
    CHECK_EQ("asr #31", REG(1), 0xFFFFFFFFu);
    CHECK_EQ("lsr #32", REG(2), 0);
    CHECK_EQ("lsr #32 flags", REG(3), 0x600000D3u);
    CHECK_EQ("ror by 32", REG(5), 0x80000000u);
    CHECK_EQ("shift by 0 keeps C", REG(8), 0x200000D3u);
    CHECK_EQ("register shift", REG(11), 0xFF);
    CHECK_EQ("pc+12 with register shift", REG(12), 0x800000A8u);
}

static void memory(void)
{
    RUN(prog_mem);
    CHECK_EQ("unaligned ldr rotates", rig_word(&rig, 0x3000), 0x11443322u);
    CHECK_EQ("ldrb", rig_word(&rig, 0x3004), 0x44);
    CHECK_EQ("ldrsb", rig_word(&rig, 0x3008), 0x44);
    CHECK_EQ("ldrsh", rig_word(&rig, 0x3010), 0xFFFF8081u);
    CHECK_EQ("ldrh", rig_word(&rig, 0x3014), 0x8081);
    CHECK_EQ("post-index base", REG(8), 0x1004);
    CHECK_EQ("post-index value", REG(9), 0x44332211u);
    CHECK_EQ("stmdb writeback", REG(10), 0x1FF4);
    CHECK_EQ("ldmia r4", REG(4), 1);
    CHECK_EQ("ldmia r6", REG(6), 3);
    CHECK_EQ("stm base not first stores the old base", REG(12), 0x1FF4);
}

static void modes(void)
{
    RUN(prog_modes);
    CHECK_EQ("svc r8 not banked with fiq", REG(0), 0x11);
    CHECK_EQ("svc r13 banked", REG(1), 0x1300);
    CHECK_EQ("swi vector", REG(2), 0x08);
    CHECK_EQ("clz is undefined on ARMv4T", REG(4), 0x04);
    CHECK_EQ("exception count", REG(5), 2);
    CHECK_EQ("cpsr after returns", REG(6), 0xD3);
    CHECK_EQ("user mode cannot change mode", REG(7), 0x10);
}

static void thumb(void)
{
    RUN(prog_thumb);
    CHECK_EQ("thumb lsl", REG(4), 800);
    CHECK_EQ("thumb mul", REG(5), 2400);
    CHECK_EQ("thumb neg", REG(3), 0xFFFFFFFDu);
    CHECK_EQ("thumb ldr pc-relative", REG(6), 0xCAFEBABEu);
    CHECK_EQ("thumb bl", REG(7), 77);
    CHECK_EQ("back in ARM", REG(12), 1);
    CHECK_EQ("ARM state", rig.cpu.cpsr & PSR_T, 0);
    CHECK_EQ("sp balanced", REG(13), 0x3000);
}

static void mul(void)
{
    RUN(prog_mul);
    CHECK_EQ("mul", REG(2), 0xFFFFFFFAu);
    CHECK_EQ("umull lo", REG(3), 0xFFFFFFFAu);
    CHECK_EQ("umull hi", REG(4), 2);
    CHECK_EQ("smull lo", REG(5), 0xFFFFFFFAu);
    CHECK_EQ("smull hi", REG(6), 0xFFFFFFFFu);
    CHECK_EQ("umlal lo", REG(7), 0xFFFFFFFBu);
    CHECK_EQ("umlal hi", REG(8), 2);
}

/* --- idle skip ---------------------------------------------------------- */

/* A loop polling a device register at 0x10000 until it reads non-zero,
 * then storing the value + 1 at 0x2000 (a byte load: its result comes
 * late enough to hold up the add):
 *   00 mov r0, #0x10000    08 loop: ldrb r1, [r0]   10 cmp r1, #0
 *   04 mov r2, #0x2000     0C add r3, r1, #1        14 beq loop
 *   18 str r3, [r2]        1C b . */
static const u32 idle_prog[] = { 0xE3A00801u, 0xE3A02A02u, 0xE5D01000u, 0xE2813001u,
                                 0xE3510000u, 0x0AFFFFFBu, 0xE5823000u, 0xEAFFFFFEu };

typedef struct IdleRig
{
    NgBus bus;
    ArmCpu cpu;
    u8 ram[0x4000];
    u32 value;
    int reads, pure;
} IdleRig;

static u32 idle_io_read(void *ctx, u32 off, int size)
{
    IdleRig *r = (IdleRig *)ctx;
    (void)off;
    (void)size;
    r->reads++;
    if (r->pure) {
        ng_bus_no_effect(&r->bus);
    }
    return r->value;
}

static void idle_rig(IdleRig *r, u32 idle_pc, int pure)
{
    u32 i;
    memset(r, 0, sizeof *r);
    for (i = 0; i < sizeof idle_prog / 4; i++) {
        r->ram[4 * i] = (u8)idle_prog[i];
        r->ram[4 * i + 1] = (u8)(idle_prog[i] >> 8);
        r->ram[4 * i + 2] = (u8)(idle_prog[i] >> 16);
        r->ram[4 * i + 3] = (u8)(idle_prog[i] >> 24);
    }
    ng_bus_init(&r->bus);
    ng_bus_map(&r->bus, "ram", 0, sizeof r->ram, r->ram, 1, 1, 1);
    ng_bus_map_io(&r->bus, "io", 0x10000, 0x100, idle_io_read, NULL, r, 5, 5);
    arm_init(&r->cpu, &r->bus);
    r->cpu.idle_pc = idle_pc;
    r->pure = pure;
}

/* Runs both rigs through the same budgets, the register turning non-zero
 * between two runs, and checks that they stay the same cycle for cycle.
 * misses: with the I-cache on, and without the loop's first line in it at
 * the start of each run, so that one pass is slower than the next; the runs
 * then start all over the loop. */
static void idle_case(const char *name, u32 idle_pc, int pure, int misses, int skips)
{
    static IdleRig a, b;
    static const u64 budget[] = { 3, 1000, 4567, 100000, 77, 250000 };
    char what[80];
    int i, runs = misses ? 64 : 6, same = 1;
    idle_rig(&a, idle_pc, pure);
    idle_rig(&b, 0, pure);
    if (misses) {
        a.cpu.cp15.control |= CR_I;
        b.cpu.cp15.control |= CR_I;
    }
    for (i = 0; i < runs + 2; i++) {
        u64 n = i < 6 ? budget[i] : 1000u + (u32)i;
        int k;
        if (i == runs) {
            a.value = b.value = 5;
        }
        if (misses) {
            memset(a.cpu.mem.itag[0], 0, sizeof a.cpu.mem.itag[0]);
            memset(b.cpu.mem.itag[0], 0, sizeof b.cpu.mem.itag[0]);
        }
        arm_run(&a.cpu, n);
        arm_run(&b.cpu, n);
        same &= a.cpu.cycles == b.cpu.cycles && a.cpu.next_pc == b.cpu.next_pc &&
                !memcmp(a.cpu.r, b.cpu.r, sizeof a.cpu.r) && a.cpu.cpsr == b.cpu.cpsr;
        for (k = 0; k < 16; k++) {
            u64 ra = a.cpu.reg_ready[k] > a.cpu.cycles ? a.cpu.reg_ready[k] - a.cpu.cycles : 0;
            u64 rb = b.cpu.reg_ready[k] > b.cpu.cycles ? b.cpu.reg_ready[k] - b.cpu.cycles : 0;
            same &= ra == rb;
        }
    }
    snprintf(what, sizeof what, "%s: same run", name);
    CHECK_EQ(what, same, 1);
    snprintf(what, sizeof what, "%s: loop left", name);
    CHECK_EQ(what, a.ram[0x2000], 6);
    snprintf(what, sizeof what, "%s: passes skipped", name);
    CHECK_EQ(what, a.reads * 100 < b.reads, skips);
}

static void idle_skip(void)
{
    idle_case("idle skip", 0x08, 1, 0, 1);
    idle_case("idle skip, load pending", 0x0C, 1, 0, 1);
    idle_case("idle skip, read with an effect", 0x08, 0, 0, 0);
    idle_case("idle skip, pc outside the loop", 0x18, 1, 0, 0);
    idle_case("idle skip, a cache miss in one pass", 0x14, 1, 1, 1);
}

/* --- decoding by table -------------------------------------------------- */

typedef struct DecRig
{
    NgBus bus;
    ArmCpu cpu;
    u8 ram[0x1000];
} DecRig;

static u32 dec_rand(u32 *x)
{
    *x ^= *x << 13;
    *x ^= *x >> 17;
    *x ^= *x << 5;
    return *x;
}

/* Random instructions, each from the same random state through the table
 * and through the full decoder (ARM), or through the decoder's copies and
 * the decoder reading every bit at run time (Thumb): the CPU and memory
 * must end the same. */
static void decode_table(void)
{
    static DecRig a, b;
    u32 x = 0x2545F491u, n, k;
    int same = 1;
    for (n = 0; n < 200000 && same; n++) {
        u32 insn = dec_rand(&x);
        if (n & 1u) {
            insn = (insn & 0x0FFFFFFFu) | 0xE0000000u; /* always */
        }
        if (((insn >> 24) & 0xFu) == 0xEu) {
            insn ^= 0x02000000u; /* not the coprocessors: always the full decoder */
        }
        memset(&a, 0, sizeof a);
        ng_bus_init(&a.bus);
        ng_bus_map(&a.bus, "ram", 0, sizeof a.ram, a.ram, 1, 1, 1);
        arm_init(&a.cpu, &a.bus);
        a.cpu.strict = 0;
        for (k = 0; k < 16; k++) {
            a.cpu.r[k] = dec_rand(&x) & 0xFFCu;
        }
        a.cpu.cpsr = (dec_rand(&x) & 0xF0000000u) | 0xD3u;
        a.cpu.pc = 0x100;
        a.cpu.next_pc = 0x104;
        a.cpu.r[15] = 0x108;
        for (k = 0; k < sizeof a.ram; k++) {
            a.ram[k] = (u8)dec_rand(&x);
        }
        memcpy(&b, &a, sizeof a);
        b.cpu.bus = &b.bus;
        b.bus.region[0].mem = b.ram;
        b.bus.pc_for_log = &b.cpu.pc;
        a.bus.pc_for_log = &a.cpu.pc;
        if (n >= 100000) { /* the second half: Thumb */
            insn &= 0xFFFFu;
            a.cpu.cpsr |= PSR_T;
            b.cpu.cpsr |= PSR_T;
            a.cpu.next_pc = b.cpu.next_pc = 0x102;
            a.cpu.r[15] = b.cpu.r[15] = 0x104;
            arm_exec_thumb(&a.cpu, insn);
            arm_exec_thumb_full(&b.cpu, insn);
        } else {
            arm_exec_arm(&a.cpu, insn);
            arm_exec_arm_full(&b.cpu, insn);
        }
        same = !memcmp(a.cpu.r, b.cpu.r, sizeof a.cpu.r) && a.cpu.cpsr == b.cpu.cpsr &&
               a.cpu.spsr == b.cpu.spsr && a.cpu.next_pc == b.cpu.next_pc &&
               a.cpu.insn_cycles == b.cpu.insn_cycles && a.cpu.stop == b.cpu.stop &&
               !memcmp(a.ram, b.ram, sizeof a.ram);
        if (!same) {
            printf("decode table differs on %08X\n", (unsigned)insn);
        }
    }
    CHECK_EQ("decode tables same as full decoders", same, 1);
}

/* STMDB sp!, {r4-r12, sp, lr} stores sp as it was; LDMIA sp!, {r4-r12,
 * sp, lr} then returns it, overriding the writeback: a function that
 * saves and restores sp so (Glimmerati's span renderer) leaves sp where
 * it found it. */
static void stm_saves_base(void)
{
    ArmCpu *c = &rig.cpu;
    int k;
    memset(&rig, 0, sizeof rig);
    ng_bus_init(&rig.bus);
    ng_bus_map(&rig.bus, "ram", 0, TEST_RAM_SIZE, rig.ram, 1, 1, 1);
    arm_init(c, &rig.bus);
    for (k = 4; k <= 12; k++) {
        c->r[k] = 0x100u + (u32)k;
    }
    c->r[13] = 0x2000;
    c->r[14] = 0x1234;
    arm_exec_arm(c, 0xE92D7FF0u); /* stmdb sp!, {r4-r12, sp, lr} */
    CHECK_EQ("stm sp in list: writeback", c->r[13], 0x2000 - 44);
    CHECK_EQ("stm sp in list: sp stored as it was", rig_word(&rig, 0x2000 - 8), 0x2000);
    c->r[13] -= 40; /* the function's locals */
    c->r[4] = c->r[14] = 0;
    c->r[13] += 40;
    arm_exec_arm(c, 0xE8BD7FF0u); /* ldmia sp!, {r4-r12, sp, lr} */
    CHECK_EQ("ldm sp in list: sp back", c->r[13], 0x2000);
    CHECK_EQ("ldm sp in list: lr back", c->r[14], 0x1234);
    CHECK_EQ("ldm sp in list: r4 back", c->r[4], 0x104);
}

static void bare_rig(void)
{
    memset(&rig, 0, sizeof rig);
    ng_bus_init(&rig.bus);
    ng_bus_map(&rig.bus, "ram", 0, TEST_RAM_SIZE, rig.ram, 1, 0, 0); /* as cache hits */
    arm_init(&rig.cpu, &rig.bus);
}

/* LDM with the base in the list and writeback, as ngbench measured on a
 * real N-Gage: the base gets the written-back address unless it is the
 * last of two or more registers; a Thumb LDMIA leaves the loaded word. */
static u32 ldm_base(u32 insn, int base, int thumb)
{
    ArmCpu *c = &rig.cpu;
    int k;
    bare_rig();
    for (k = 0; k < 4; k++) {
        rig.ram[0x40 + 4 * k] = (u8)(0x11 * (k + 1));
        rig.ram[0x41 + 4 * k] = 0;
        rig.ram[0x42 + 4 * k] = 0;
        rig.ram[0x43 + 4 * k] = 0;
    }
    c->r[base] = 0x40;
    if (thumb) {
        c->cpsr |= PSR_T;
        arm_exec_thumb(c, insn);
    } else {
        arm_exec_arm(c, insn);
    }
    return c->r[base];
}

static void ldm_writeback(void)
{
    CHECK_EQ("ldmia r1!, {r1}: written back", ldm_base(0xE8B10002u, 1, 0), 0x44);
    CHECK_EQ("ldmia r1!, {r1-r3}: written back", ldm_base(0xE8B1000Eu, 1, 0), 0x4C);
    CHECK_EQ("ldmia r2!, {r1-r3}: written back", ldm_base(0xE8B2000Eu, 2, 0), 0x4C);
    CHECK_EQ("ldmia r3!, {r1-r3}: loaded", ldm_base(0xE8B3000Eu, 3, 0), 0x33);
    CHECK_EQ("ldmia r2!, {r1, r2}: loaded", ldm_base(0xE8B20006u, 2, 0), 0x22);
    CHECK_EQ("ldmdb r2!, {r1, r2}: loaded", ldm_base(0xE9320006u, 2, 0), 0);
    CHECK_EQ("thumb ldmia r1!, {r1}: loaded", ldm_base(0xC902u, 1, 1), 0x11);
    CHECK_EQ("thumb ldmia r1!, {r1, r2}: loaded", ldm_base(0xC906u, 1, 1), 0x11);
}

/* An STMIA/LDMIA at an address 2 past a word boundary: the ARM920T drops
 * address bits 1:0, the Bluetooth module's core (block_a1) keeps bit 1. */
static void block_a1(void)
{
    ArmCpu *c = &rig.cpu;
    int k;
    for (k = 0; k < 2; k++) {
        bare_rig();
        memset(rig.ram + 0x40, 0, 16);
        c->block_a1 = k;
        c->r[1] = 0x42;
        c->r[2] = 0x44332211u;
        c->r[3] = 0x88776655u;
        c->cpsr |= PSR_T;
        arm_exec_thumb(c, 0xC10Cu); /* stmia r1!, {r2, r3} */
        if (k) {
            CHECK_EQ("block_a1 stm: halfwords at 0x42", rig_word(&rig, 0x40), 0x22110000u);
            CHECK_EQ("block_a1 stm: second word at 0x46", rig_word(&rig, 0x44), 0x66554433u);
            CHECK_EQ("block_a1 stm: last halfword", rig_word(&rig, 0x48), 0x8877u);
        } else {
            CHECK_EQ("stm at 0x42 stores at 0x40", rig_word(&rig, 0x40), 0x44332211u);
            CHECK_EQ("stm at 0x42: second word at 0x44", rig_word(&rig, 0x44), 0x88776655u);
        }
        c->r[1] = 0x42;
        arm_exec_arm(c, 0xE891000Cu); /* ldmia r1, {r2, r3} */
        CHECK_EQ(k ? "block_a1 ldm: first word" : "ldm at 0x42: first word", c->r[2], 0x44332211u);
        CHECK_EQ(k ? "block_a1 ldm: second word" : "ldm at 0x42: second word", c->r[3], 0x88776655u);
    }
    c->block_a1 = 0;
}

static int cycles_of(u32 insn, u32 r1, u32 r2)
{
    ArmCpu *c = &rig.cpu;
    bare_rig();
    c->r[1] = r1;
    c->r[2] = r2;
    c->insn_cycles = 0;
    arm_exec_arm(c, insn);
    return c->insn_cycles;
}

/* Cycle counts ngbench measured on a real N-Gage (cache hits). */
static void timing(void)
{
    CHECK_EQ("mul, Rs 1", cycles_of(0xE0030291u, 7, 1), 3);
    CHECK_EQ("mul, Rs 0xFFFF", cycles_of(0xE0030291u, 7, 0xFFFF), 4);
    CHECK_EQ("mul, Rs 0x10000", cycles_of(0xE0030291u, 7, 0x10000), 5);
    CHECK_EQ("mul, Rs -1", cycles_of(0xE0030291u, 7, 0xFFFFFFFFu), 3);
    CHECK_EQ("mul, Rs 0x80000000", cycles_of(0xE0030291u, 7, 0x80000000u), 6);
    CHECK_EQ("mla, Rs 1", cycles_of(0xE0234291u, 7, 1), 3);
    CHECK_EQ("umull, Rs 1", cycles_of(0xE0843291u, 7, 1), 4);
    CHECK_EQ("umull, Rs -1", cycles_of(0xE0843291u, 7, 0xFFFFFFFFu), 7);
    CHECK_EQ("smull, Rs -1", cycles_of(0xE0C43291u, 7, 0xFFFFFFFFu), 4);
    CHECK_EQ("smull, Rs 0x10000", cycles_of(0xE0C43291u, 7, 0x10000), 6);
    CHECK_EQ("umlal, Rs 1", cycles_of(0xE0A43291u, 7, 1), 4);
    CHECK_EQ("mrs", cycles_of(0xE10F1000u, 0, 0), 1);
    CHECK_EQ("msr cpsr_f", cycles_of(0xE128F001u, 0, 0), 1);
    CHECK_EQ("ldmia r1, {r2}", cycles_of(0xE8910004u, 0x40, 0), 2);
    CHECK_EQ("ldmia r1, {r2-r5}", cycles_of(0xE891003Cu, 0x40, 0), 4);
}

void test_cpu(void)
{
    alu();
    shifts();
    memory();
    modes();
    thumb();
    mul();
    idle_skip();
    decode_table();
    stm_saves_base();
    ldm_writeback();
    block_a1();
    timing();
}

/* The CPU's memory timing (arm920t.c, "memory timing"): caches, write
 * buffer, SDRAM rows and the peripheral bus, against the costs measured
 * on a phone (docs/HARDWARE.md, "CPU and memory timing"), and the caches'
 * contents. */
#include "test.h"

#include <string.h>

#define RAM_PA  0x0A000000u /* SDRAM, bank 0 */
#define IO_PA   0x0C000000u
#define TTB_OFF 0x4000u

static TestRig rig;
static u8 io_mem[0x1000];

static u32 io_read(void *ctx, u32 off, int size)
{
    (void)ctx;
    (void)size;
    return io_mem[off & 0xFFFu];
}

static void io_write(void *ctx, u32 off, u32 v, int size)
{
    (void)ctx;
    (void)size;
    io_mem[off & 0xFFFu] = (u8)v;
}

static void put_word(u8 *p, u32 v)
{
    p[0] = (u8)v;
    p[1] = (u8)(v >> 8);
    p[2] = (u8)(v >> 16);
    p[3] = (u8)(v >> 24);
}

/* One access as an instruction does it: its issue cycle, then the
 * access; the clock moves on by the whole instruction. Returns the
 * instruction's cycles. */
static int access(u32 va, int size, int write)
{
    ArmCpu *c = &rig.cpu;
    int n;
    c->insn_cycles = 1;
    if (write) {
        arm_write(c, va, 0x11223344u, size, 0);
    } else {
        (void)arm_read(c, va, size, 0);
    }
    n = c->insn_cycles;
    c->cycles += (u64)n;
    return n;
}

static int rd(u32 va) { return access(va, 4, 0); }
static int wr(u32 va) { return access(va, 4, 1); }

/* Sections: VA 0x000xxxxx write-back, 0x001xxxxx uncached and unbuffered,
 * 0x002xxxxx buffered, 0x003xxxxx write-through, all onto the SDRAM at
 * RAM_PA; 0x004xxxxx the peripheral bus, unbuffered. */
static void setup(void)
{
    ArmCpu *c = &rig.cpu;
    static const u32 cb[4] = { 0xC, 0x0, 0x4, 0x8 };
    NgRegion *r;
    int i;
    memset(&rig, 0, sizeof rig);
    ng_bus_init(&rig.bus);
    r = ng_bus_map(&rig.bus, "sdram", RAM_PA, TEST_RAM_SIZE, rig.ram, 1, 13, 13);
    r->kind = NG_MEM_SDRAM;
    r = ng_bus_map_io(&rig.bus, "io", IO_PA, 0x1000, io_read, io_write, NULL, 0, 0);
    r->kind = NG_MEM_TICKS;
    r->cost_n = 8; /* the on-chip RAM's [DEV] */
    r->cost_s = 6;
    arm_init(c, &rig.bus);
    for (i = 0; i < 4; i++) {
        put_word(rig.ram + TTB_OFF + 4u * (u32)i, RAM_PA | 0xC00u | cb[i] | 2u);
    }
    put_word(rig.ram + TTB_OFF + 16u, IO_PA | 0xC00u | 2u);
    c->cp15.ttb = RAM_PA + TTB_OFF;
    c->cp15.dacr = 3;
    c->cp15.control |= 0x1005u; /* MMU, D-cache, I-cache */
    arm_set_clock(c, 4);
    ng_bus_changed(&rig.bus);
    /* Walk every section once, so the TLB holds them, then start from
     * empty caches, an empty write buffer and closed rows. */
    for (i = 0; i < 5; i++) {
        (void)rd(0x00100000u * (u32)i);
    }
    (void)arm_cache_op(c, 7, 0, 0);
    c->cycles += 1000u;
    memset(c->mem.row, 0, sizeof c->mem.row);
}

static void dcache(void)
{
    ArmCpu *c = &rig.cpu;
    setup();
    CHECK_EQ("mem: line fill, new row", rd(0x1000), 1 + 20 + 8);
    CHECK_EQ("mem: rest of the line hits", rd(0x100C), 1);
    CHECK_EQ("mem: next line, same row", rd(0x1010), 1 + 20);
    CHECK_EQ("mem: uncached word, same row", rd(0x101020), 1 + 13);
    CHECK_EQ("mem: uncached byte", access(0x101021, 1, 0), 1 + 12);
    CHECK_EQ("mem: uncached word, other row", rd(0x100800), 1 + 13 + 8);
    CHECK_EQ("mem: same address again", rd(0x100800), 1 + 13);
    /* stores never allocate; a hit in a write-back page dirties it */
    CHECK_EQ("mem: store to a line in the cache", wr(0x1010), 1);
    CHECK_EQ("mem: one dirty line", c->mem.dirty, 1);
    CHECK_EQ("mem: store miss, buffered", wr(0x1800), 1);
    CHECK_EQ("mem: store miss did not allocate", rd(0x1800) > 20, 1);
    /* write-through: a hit is written through, never dirty */
    (void)rd(0x302000);
    CHECK_EQ("mem: write-through hit, buffered", wr(0x302000), 1);
    CHECK_EQ("mem: write-through leaves it clean", c->mem.dirty, 1);
    /* cleaning */
    CHECK_EQ("mem: clean the D-cache, one dirty line", arm_cache_op(c, 10, 0, 0), 8 + 8);
    CHECK_EQ("mem: none dirty after", c->mem.dirty, 0);
    (void)wr(0x1010);
    CHECK_EQ("mem: clean+invalidate a dirty line by index",
             arm_cache_op(c, 14, 2, (0x1010u & 0xFF0u)) + arm_cache_op(c, 14, 2, 0x80000000u | (0x1010u & 0xFF0u)),
             (8 + 7) + 8);
    CHECK_EQ("mem: the line is gone", rd(0x1010) > 20, 1);
    CHECK_EQ("mem: invalidate D line", arm_cache_op(c, 6, 1, 0x1010), 5);
    CHECK_EQ("mem: invalidate the I-cache", arm_cache_op(c, 5, 0, 0), 6);
}

/* What a load gives, and a store: 0x000xxxxx by way of the D-cache,
 * 0x001xxxxx past it, as a DMA channel sees memory. */
static u32 get(u32 va)
{
    u32 v = arm_read(&rig.cpu, va, 4, 0);
    rig.cpu.cycles += 100u;
    return v;
}

static void put(u32 va, u32 v)
{
    arm_write(&rig.cpu, va, v, 4, 0);
    rig.cpu.cycles += 100u;
}

/* The D-cache's lines have contents of their own, as on the phone
 * (device/ngbench tests/cpu13.txt, dd_*). */
static void dcache_contents(void)
{
    ArmCpu *c = &rig.cpu;
    u32 v = 0;
    int i;
    setup();
    put(0x101000, 0x11);
    CHECK_EQ("mem: a load fills the line", get(0x1000), 0x11u);
    put(0x1000, 0x22);
    CHECK_EQ("mem: a store to it does not reach memory", get(0x101000), 0x11u);
    CHECK_EQ("mem: but the next load", get(0x1000), 0x22u);
    CHECK_EQ("mem: and a debugger, that looks at both", arm_peek(c, 0x1000, 4, &v) && v == 0x22u, 1);
    (void)arm_cache_op(c, 10, 1, 0x1000);
    CHECK_EQ("mem: cleaning writes it", get(0x101000), 0x22u);
    put(0x101000, 0x33);
    CHECK_EQ("mem: memory written behind it: stale", get(0x1000), 0x22u);
    (void)arm_cache_op(c, 6, 1, 0x1000);
    CHECK_EQ("mem: until the line is invalidated", get(0x1000), 0x33u);
    put(0x1000, 0x44);
    (void)arm_cache_op(c, 6, 1, 0x1000);
    CHECK_EQ("mem: invalidating a dirty line loses the store", get(0x1000), 0x33u);
    /* the whole line is written back */
    put(0x1000, 0x55);
    put(0x101004, 0x66);
    for (i = 1; i <= 4; i++) {
        (void)get(0x1000u * (u32)i + 0x1000u);
    }
    CHECK_EQ("mem: a replaced dirty line is written back", get(0x101000), 0x55u);
    CHECK_EQ("mem: all of it", get(0x101004), 0u);
    CHECK_EQ("mem: none dirty after", c->mem.dirty, 0);
    /* stores that miss, and write-through ones, reach memory */
    put(0x9000, 0x77);
    CHECK_EQ("mem: a store that misses", get(0x109000), 0x77u);
    (void)get(0x305010);
    put(0x305010, 0x88);
    CHECK_EQ("mem: write-through, memory", get(0x105010), 0x88u);
    put(0x105010, 0x99);
    CHECK_EQ("mem: write-through, the line", get(0x305010), 0x88u);
    /* a debugger's write goes to both */
    CHECK_EQ("mem: poke", arm_poke(c, 0x305010, 0xAA, 4), 1);
    CHECK_EQ("mem: poke, the line", get(0x305010), 0xAAu);
    CHECK_EQ("mem: poke, memory", get(0x105010), 0xAAu);
    (void)get(0x6000);
    put(0x6000, 0xBB);
    (void)arm_cache_op(c, 10, 0, 0);
    CHECK_EQ("mem: cleaning the whole cache", get(0x106000), 0xBBu);
}

static void write_buffer(void)
{
    ArmCpu *c = &rig.cpu;
    int i, sum = 0, n;
    u64 last;
    setup();
    /* 16 stores fit; each drains in 6 cycles, the first opening its row */
    for (i = 0; i < 16; i++) {
        sum += wr(0x202000);
    }
    CHECK_EQ("mem: 16 buffered stores at 1 cycle", sum, 16);
    last = c->mem.wb_last;
    CHECK_EQ("mem: 17th waits for the oldest", wr(0x202000) > 1, 1);
    /* an uncached read waits for all of them */
    last = c->mem.wb_last;
    n = rd(0x102000);
    CHECK_EQ("mem: uncached read after the buffer", (u32)n, (u32)(last - (c->cycles - (u64)n)) + 13);
    CHECK_EQ("mem: buffer empty after", c->mem.wb_last <= c->cycles, 1);
    /* a byte store drains in 5 */
    c->cycles += 100u;
    (void)access(0x202000, 1, 1);
    CHECK_EQ("mem: byte drains in 5", (u32)(c->mem.wb_last - c->cycles), 5);
    /* a line fill waits for the buffer too */
    (void)wr(0x202000);
    last = c->mem.wb_last;
    n = rd(0x6000);
    CHECK_EQ("mem: fill after the buffer", (u32)n, (u32)(last - (c->cycles - (u64)n)) + 20 + 8);
    /* the drain operation: 5 when empty */
    c->cycles += 100u;
    CHECK_EQ("mem: drain, empty", arm_cache_op(c, 10, 4, 0), 5);
    /* unbuffered store */
    CHECK_EQ("mem: unbuffered store, open row", wr(0x106000), 1 + 6);
}

static void peripheral_bus(void)
{
    ArmCpu *c = &rig.cpu;
    int a, b;
    setup();
    c->cycles = (c->cycles + 3u) & ~(u64)3u; /* on a tick */
    (void)rd(0x400000);
    a = rd(0x400000);
    b = rd(0x400000);
    CHECK_EQ("mem: back-to-back reads, 8 ticks", a, 36);
    CHECK_EQ("mem: and again", b, 36);
    (void)wr(0x400000);
    a = wr(0x400000);
    CHECK_EQ("mem: back-to-back writes (a tick to recover)", a, 32);
    c->cycles += 16u;
    a = wr(0x400000);
    CHECK_EQ("mem: a write after 16 cycles", a, 28);
    a = rd(0x400000);
    c->cycles += 16u;
    (void)wr(0x400000);
    a = rd(0x400000);
    /* the core goes on 4 ticks and 8 cycles into the write (24 cycles), the
     * bus takes the read 8 ticks after the write began (32) and lets the core
     * go on 5 ticks and 8 cycles later (60) */
    CHECK_EQ("mem: read right after a write", a, 36);
    /* [DEV: device/ngbench tests/bus.txt] an access and n NOPs repeat every
     * so many ticks, with the bus at the CPU's clock / 3 to / 6 */
    {
        static const struct
        {
            u32 div, nops, rd, wr;
        } t[] = { { 3, 6, 10, 9 }, { 3, 7, 11, 10 }, { 4, 7, 9, 8 }, { 4, 8, 10, 9 }, { 5, 11, 9, 8 }, { 5, 12, 10, 9 }, { 6, 15, 9, 8 }, { 6, 16, 10, 9 }, { 6, 21, 10, 9 }, { 6, 22, 11, 10 } };
        u32 i, k, w;
        for (i = 0; i < sizeof t / sizeof *t; i++) {
            arm_set_clock(c, t[i].div);
            for (w = 0; w < 2; w++) {
                u64 from = 0;
                for (k = 0; k < 20; k++) {
                    if (k == 10) {
                        from = c->cycles;
                    }
                    (void)(w ? wr(0x400000) : rd(0x400000));
                    c->cycles += t[i].nops;
                }
                CHECK_EQ(w ? "mem: a store and NOPs" : "mem: a load and NOPs", (u32)(c->cycles - from),
                         10u * t[i].div * (w ? t[i].wr : t[i].rd));
            }
        }
        arm_set_clock(c, 4);
    }
}

/* Runs n instructions from va. */
static void run_at(u32 va, int n)
{
    ArmCpu *c = &rig.cpu;
    c->next_pc = va;
    while (n--) {
        (void)arm_run(c, 1);
    }
}

/* Code that changes in memory: the I-cache runs a line as it was filled
 * until it is invalidated [DEV: device/ngbench tests/cpu.txt, smc_*]. */
static void icache_contents(void)
{
    ArmCpu *c = &rig.cpu;
    setup();
    put_word(rig.ram + 0x1000, 0xE3A05001u); /* mov r5, #1 */
    put_word(rig.ram + 0x1004, 0xE1A00000u); /* mov r0, r0 */
    run_at(0x1000, 1);
    CHECK_EQ("icache: runs", c->r[5], 1);
    put_word(rig.ram + 0x1000, 0xE3A05002u); /* mov r5, #2 */
    c->r[5] = 0;
    run_at(0x1000, 1);
    CHECK_EQ("icache: the old instruction still runs", c->r[5], 1);
    (void)arm_cache_op(c, 5, 1, 0x2000);
    run_at(0x1000, 1);
    CHECK_EQ("icache: another line invalidated", c->r[5], 1);
    (void)arm_cache_op(c, 5, 1, 0x1000);
    run_at(0x1000, 1);
    CHECK_EQ("icache: the new one after invalidating the line", c->r[5], 2);
    CHECK_EQ("icache: a debugger's write", arm_poke(c, 0x1000, 0xE3A05003u, 4), 1);
    run_at(0x1000, 1);
    CHECK_EQ("icache: a debugger's write runs at once", c->r[5], 3);
    /* str r1, [r0] over the instruction 8 bytes ahead, in a line that is
     * not in the I-cache: it was fetched before the store */
    setup();
    put_word(rig.ram + 0x1018, 0xE5801000u); /* str r1, [r0] */
    put_word(rig.ram + 0x101C, 0xE1A02002u); /* mov r2, r2 */
    put_word(rig.ram + 0x1020, 0xE3A05001u); /* mov r5, #1 */
    c->r[0] = 0x1020;
    c->r[1] = 0xE3A05002u;
    run_at(0x1018, 3);
    CHECK_EQ("icache: a store 8 bytes ahead comes too late", c->r[5], 1);
    CHECK_EQ("icache: but is in memory", rig.ram[0x1020], 2);
    /* and further ahead, in a line not fetched yet: the new one */
    setup();
    put_word(rig.ram + 0x1400, 0xE3A05001u);
    c->r[0] = 0x1400;
    c->r[1] = 0xE3A05002u;
    put_word(rig.ram + 0x1018, 0xE5801000u);
    run_at(0x1018, 1);
    run_at(0x1400, 1);
    CHECK_EQ("icache: a store far ahead is seen", c->r[5], 2);
}

/* [DEV] MRC p15 of c0 and c1: 1 cycle, 2 right after another MRC. */
static void mrc_back_to_back(void)
{
    ArmCpu *c = &rig.cpu;
    u64 t;
    setup();
    put_word(rig.ram + 0x1000, 0xEE101F10u); /* mrc p15, 0, r1, c0, c0, 0 */
    put_word(rig.ram + 0x1004, 0xEE101F10u);
    put_word(rig.ram + 0x1008, 0xE1A00000u); /* mov r0, r0 */
    put_word(rig.ram + 0x100C, 0xEE101F10u);
    run_at(0x1000, 1);
    t = c->cycles;
    run_at(0x1004, 1);
    CHECK_EQ("mrc: right after an mrc", c->cycles - t, 2);
    run_at(0x1008, 1);
    t = c->cycles;
    run_at(0x100C, 1);
    CHECK_EQ("mrc: with an instruction between", c->cycles - t, 1);
}

void test_mem(void)
{
    icache_contents();
    mrc_back_to_back();
    dcache();
    dcache_contents();
    write_buffer();
    peripheral_bus();
}

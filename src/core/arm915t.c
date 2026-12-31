/* ngage-emu: ARM915T core: state, modes, exceptions, memory path, run loop. */
#include "arm915t.h"
#include "arm_jit.h"
#include "log.h"
#include "timing.h"

#include <string.h>

static int bank_of(u32 mode)
{
    switch (mode & 0x1Fu) {
    case ARM_MODE_USR:
    case ARM_MODE_SYS:
        return 0;
    case ARM_MODE_FIQ:
        return 1;
    case ARM_MODE_IRQ:
        return 2;
    case ARM_MODE_SVC:
        return 3;
    case ARM_MODE_ABT:
        return 4;
    case ARM_MODE_UND:
        return 5;
    default:
        return -1;
    }
}

int arm_mode_has_spsr(u32 cpsr)
{
    return bank_of(cpsr) > 0;
}

void arm_switch_mode(ArmCpu *c, u32 mode)
{
    int ob = bank_of(c->cpsr), nb = bank_of(mode);
    int i;
    if (nb < 0) {
        /* Reserved mode encodings are UNPREDICTABLE. Record and keep the
         * register bank of the old mode. */
        ng_log(NG_LOG_WARN, "cpu: switch to reserved mode %02X at %08X", mode & 0x1F, c->pc);
        nb = ob < 0 ? 0 : ob;
    }
    if (ob < 0) {
        ob = 0;
    }
    if (ob != nb) {
        if (ob == 1) {
            for (i = 0; i < 5; i++) {
                c->fiq_r8_12[i] = c->r[8 + i];
                c->r[8 + i] = c->usr_r8_12[i];
            }
        }
        c->bank_r13[ob] = c->r[13];
        c->bank_r14[ob] = c->r[14];
        c->bank_spsr[ob] = c->spsr;
        if (nb == 1) {
            for (i = 0; i < 5; i++) {
                c->usr_r8_12[i] = c->r[8 + i];
                c->r[8 + i] = c->fiq_r8_12[i];
            }
        }
        c->r[13] = c->bank_r13[nb];
        c->r[14] = c->bank_r14[nb];
        c->spsr = c->bank_spsr[nb];
    }
    c->cpsr = (c->cpsr & ~0x1Fu) | (mode & 0x1Fu);
}

void arm_set_cpsr(ArmCpu *c, u32 value)
{
    arm_switch_mode(c, value & 0x1Fu);
    c->cpsr = value;
}

u32 arm_get_user_reg(ArmCpu *c, int n)
{
    int b = bank_of(c->cpsr);
    if (n >= 8 && n <= 12 && b == 1) {
        return c->usr_r8_12[n - 8];
    }
    if ((n == 13 || n == 14) && b > 0) {
        return n == 13 ? c->bank_r13[0] : c->bank_r14[0];
    }
    return c->r[n];
}

void arm_set_user_reg(ArmCpu *c, int n, u32 v)
{
    int b = bank_of(c->cpsr);
    if (n >= 8 && n <= 12 && b == 1) {
        c->usr_r8_12[n - 8] = v;
        return;
    }
    if ((n == 13 || n == 14) && b > 0) {
        if (n == 13) {
            c->bank_r13[0] = v;
        } else {
            c->bank_r14[0] = v;
        }
        return;
    }
    c->r[n] = v;
}

void arm_write_pc(ArmCpu *c, u32 addr)
{
    c->next_pc = addr;
    c->branched = 1;
    c->st_pc = 1u; /* no longer "right after" the last store (arm_read), even if this goes there */
}

/* ---- exceptions ---- */

static void enter_exception(ArmCpu *c, u32 vector, u32 mode, u32 lr, int mask_fiq)
{
    u32 old = c->cpsr;
    arm_switch_mode(c, mode);
    c->spsr = old;
    c->r[14] = lr;
    c->bus->effects++;
    c->cpsr = (c->cpsr & ~(PSR_T | 0x1Fu)) | mode | PSR_I | (mask_fiq ? PSR_F : 0u);
    arm_write_pc(c, ((c->cp15.control & CR_V) ? 0xFFFF0000u : 0u) + vector);
    c->insn_cycles += T_EXCEPTION;
}

void arm_exc_undefined(ArmCpu *c)
{
    u32 lr = c->pc + ((c->cpsr & PSR_T) ? 2u : 4u);
    enter_exception(c, 0x04, ARM_MODE_UND, lr, 0);
}

void arm_exc_swi(ArmCpu *c)
{
    u32 lr = c->pc + ((c->cpsr & PSR_T) ? 2u : 4u);
    enter_exception(c, 0x08, ARM_MODE_SVC, lr, 0);
}

static void exc_prefetch_abort(ArmCpu *c)
{
    enter_exception(c, 0x0C, ARM_MODE_ABT, c->pc + 4u, 0);
}

void arm_exc_data_abort(ArmCpu *c)
{
    if (c->stop == ARM_STOP_BUS_FAULT) {
        /* Strict mode: the instruction is abandoned and will re-execute
         * when the machine resumes. No architectural state changed. */
        c->next_pc = c->pc;
        c->branched = 1;
        return;
    }
    enter_exception(c, 0x10, ARM_MODE_ABT, c->pc + 8u, 0);
}

/* ---- memory path ---- */

static void data_fault(ArmCpu *c, u32 va, u32 fsr)
{
    c->bus->effects++;
    if (c->abort) {
        return; /* only the first fault is recorded */
    }
    c->abort = 1;
    c->cp15.dfsr = fsr;
    c->cp15.far = cp15_mva(c, va);
}

/* ---- fast paths ----
 *
 * A TLB hit has no side effects, so remembering its result per 1 KB page
 * (with the region's costs and, for plain memory, a host pointer) and
 * reusing it while NgBus.gen is unchanged gives the same translation, the
 * same data and the same cycles as the full path. Only successful
 * translations are remembered; faults always take the full path. */

/* The ROM's libraries run in both modes, so the two get entries apart. */
static inline ArmFastPage *fast_entry(ArmFastPage *t, u32 va, int user)
{
    return &t[((va >> 10) ^ (user ? ARM_FAST_PAGES / 2u : 0u)) & (ARM_FAST_PAGES - 1u)];
}

static u32 fast_key(u32 va, int user)
{
    return (va & ~0x3FFu) | (user ? 1u : 0u);
}

/* Remembers that va (user) translated to pa, with the attributes the
 * access gets (ARM_MEM_*). */
static void fast_fill(ArmCpu *c, ArmFastPage *t, u32 va, int user, u32 pa, int write, int attr)
{
    ArmFastPage *e = fast_entry(t, va, user);
    u32 avail = 0, page = pa & ~0x3FFu;
    if (write) {
        u8 *host = ng_bus_direct_write(c->bus, page, &avail, &e->region);
        e->host.wr = avail < 0x400u ? NULL : host;
    } else {
        const u8 *host = ng_bus_direct_read(c->bus, page, &avail, &e->region);
        /* Not the on-chip ROM's page: arm_run emulates its routines before
         * a fetch, and only off the inline fetch path. */
        int routines = t == c->fast_fetch && (va & ~0xFFFu) == 0x58000000u;
        e->host.rd = avail < 0x400u || routines ? NULL : host;
    }
    e->attr = attr;
    e->gen = c->bus->gen;
    e->key = fast_key(va, user);
    e->pa = page;
}

static void fast_forget(ArmFastPage *t, u32 va)
{
    int user;
    for (user = 0; user < 2; user++) {
        ArmFastPage *e = fast_entry(t, va, user);
        if (e->key == fast_key(va, user)) {
            e->gen = 0;
        }
    }
}

/* Forgets every page of table t whose modified virtual address lies in
 * mva/mask. Live entries were all filled under the current process ID
 * (a change to it moves NgBus.gen), so cp15_mva maps them as it did. */
static void fast_scan(ArmCpu *c, ArmFastPage *t, u32 mva, u32 mask)
{
    u32 n;
    for (n = 0; n < ARM_FAST_PAGES; n++) {
        if ((cp15_mva(c, t[n].key & ~0x3FFu) & mask) == mva) {
            t[n].gen = 0;
        }
    }
}

/* NgBus.part_changed */
static void part_changed(void *ctx, const void *device, u32 off, u32 size)
{
    ArmCpu *c = (ArmCpu *)ctx;
    ArmFastPage *t[3];
    int i, k, n;
    t[0] = c->fast_fetch;
    t[1] = c->fast_read;
    t[2] = c->fast_write;
    for (i = 0; i < c->bus->count; i++) {
        u32 pa = c->bus->region[i].base + off;
        if (c->bus->region[i].io_ctx != device) {
            continue;
        }
        for (k = 0; k < 3; k++) {
            for (n = 0; n < ARM_FAST_PAGES; n++) {
                t[k][n].gen = t[k][n].pa - pa < size ? 0 : t[k][n].gen;
            }
        }
    }
}

void arm_fast_drop(ArmCpu *c, int fetch, u32 mva, u32 mask)
{
    u32 pages = (~mask >> 10) + 1u, n;
    if (c->jit) {
        arm_jit_page_gone(c, fetch, mva, mask);
    }
    if (pages > 64u) {
        /* A section, say: look through the tables instead. */
        if (fetch) {
            fast_scan(c, c->fast_fetch, mva, mask);
        } else {
            fast_scan(c, c->fast_read, mva, mask);
            fast_scan(c, c->fast_write, mva, mask);
        }
        return;
    }
    for (n = 0; n < pages; n++) {
        /* The virtual pages that reach this modified virtual page: itself,
         * and its offset in the bottom 32 MB if the process ID moves that
         * there (cp15_mva). */
        u32 m = mva + (n << 10), va[2];
        int k;
        va[0] = m;
        va[1] = m & 0x01FFFFFFu;
        for (k = 0; k < 2; k++) {
            if ((k == 1 && va[1] == m) || cp15_mva(c, va[k]) != m) {
                continue;
            }
            if (fetch) {
                fast_forget(c->fast_fetch, va[k]);
            } else {
                fast_forget(c->fast_read, va[k]);
                fast_forget(c->fast_write, va[k]);
            }
        }
    }
}

static inline u32 rd_host(const u8 *p, int size)
{
    switch (size) {
    case 1:
        return p[0];
    case 2:
        return (u32)p[0] | ((u32)p[1] << 8);
    default:
        return ng_rd32le(p);
    }
}

static inline void wr_host(u8 *p, u32 v, int size)
{
    switch (size) {
    case 1:
        p[0] = (u8)v;
        break;
    case 2:
        p[0] = (u8)v;
        p[1] = (u8)(v >> 8);
        break;
    default:
        ng_wr32le(p, v);
        break;
    }
}

/* ---- memory timing ----
 *
 * What a memory access costs beyond its instruction's own cycles, as
 * measured on a phone with device/ngbench (docs/HARDWARE.md, "CPU and
 * memory timing"; [HYP] where noted).
 *
 * Caches [DEV]: 16 KB I and 8 KB D, 2-way, 16-byte lines, tagged by
 * modified virtual address as on any ARM9. CP15 selects random
 * replacement (RR clear), but the phone's fetch sweeps through 24 and 32 KB
 * fit neither random nor round-robin victims; [HYP] round robin in each
 * set, which matches the 32 KB sweep and code run cold (random with
 * 19-cycle fills matched no better). What cpu13.txt and cpu14.txt show of
 * the real rule is in docs/HARDWARE.md, "Cache replacement again". Instruction fetch misses cost less than data ones from SDRAM and
 * more from flash (MEM_IFILL_*). The
 * I-cache keeps each line as it was filled: a store to code that is in it
 * does not reach it, and the old instruction runs until the line is
 * invalidated or replaced, as on the phone [DEV: device/ngbench
 * tests/cpu.txt, smc_*]. The D-cache keeps its lines' contents too: a
 * store to a line in it reaches memory only when the line is written back
 * (cleaned, or replaced), and what something else writes to memory
 * meanwhile, a DMA channel say, is not seen until the line is invalidated or
 * replaced. A D-cache read miss fills the line, waiting first for the write buffer and for the
 * write-back of a dirty victim; the rest of the line is then a hit (no
 * critical-word-first gain was measurable). Stores never allocate: a hit
 * in a write-back page dirties the line, a hit in a write-through page
 * and every buffered miss go to the write buffer.
 *
 * Write buffer [DEV]: 16 stores deep; each drains in turn (SDRAM: a word
 * 6 cycles, a byte or halfword 5, 11 more when it opens another row). A
 * store that finds it full waits for its oldest entry. Uncached reads,
 * unbuffered writes, line fills and the drain operation wait until it is
 * empty.
 *
 * SDRAM [DEV]: 1 KB rows; an access to another row of a bank costs the
 * row change (reads 8, writes 11). An uncached word read takes 13, a
 * halfword or byte 12 (no burst for LDM), a line fill 20. Banks [HYP]:
 * physical address bits 23:22, each with its own open row (stores and the
 * page directory's uncached reads did not disturb each other's rows).
 *
 * Flash [DEV]: a line fill takes 46 on the NEM-4 and 43 on the RH-29
 * (model.c), an uncached word read 27, a halfword or byte 24, sequential or
 * not (cpu12.txt), on both.
 *
 * Fetches without the I-cache [DEV: cpu12.txt]: one uncached read an
 * instruction, and two more for each jump, which drops the two instructions
 * already fetched.
 *
 * The CPU's clock changes none of these cycle counts [DEV: every cpu*.txt
 * test at 78 to 156 MHz].
 *
 * The peripheral bus [DEV]: accesses start on a tick of its clock, the
 * CPU's divided by 4 at stock speed (asic.c, bus_div),
 * and take a number of ticks by block (the region's or io_ticks). The core
 * goes on before that, and the bus rests after it; see io_access. */
#define MEM_LINE_FILL_SDRAM 20  /* [DEV] 21.2 with the LDR's own cycle */
#define MEM_IFILL_SDRAM     17  /* [DEV] instruction fetch: 16.3-17.7 a line */
#define MEM_WRITE_BACK      33  /* [DEV] a dirty victim before a fill */
#define MEM_SDRAM_READ      13  /* [DEV] uncached word; 14 with the LDR */
#define MEM_SDRAM_READ_SUB  12  /* [DEV] uncached byte or halfword */
#define MEM_SDRAM_ROW_READ  8   /* [DEV] row change on a read */
#define MEM_SDRAM_WRITE     610 /* [DEV] word store drain, 1/100 cycles */
#define MEM_SDRAM_WRITE_SUB 508 /* [DEV] byte or halfword, 1/100 cycles */
#define MEM_SDRAM_ROW_WRITE 11  /* [DEV] row change on a write */
#define MEM_FLASH_READ      27  /* [DEV] uncached word; 28.4 with the LDR */
#define MEM_FLASH_READ_SUB  24  /* [DEV] uncached byte or halfword */
#define MEM_CLEAN_DIRTY     7   /* [DEV] a clean operation writing a line back */

static inline u64 mem_now(const ArmCpu *c) { return c->cycles + (u64)c->insn_cycles; }

static inline void mem_stall_until(ArmCpu *c, u64 t)
{
    u64 n = mem_now(c);
    if (t > n) {
        c->insn_cycles += (int)(t - n);
    }
}

static inline u32 mem_mva(const ArmCpu *c, u32 va)
{
    return (va < 0x02000000u) ? (va | c->cp15.fcse_pid) : va;
}

/* Opens pa's SDRAM row; returns 1 if that changed the bank's row. */
static int sdram_row(ArmCpu *c, u32 pa)
{
    ArmMem *m = &c->mem;
    u32 bank = (pa >> 22) & (ARM_SDRAM_BANKS - 1u), row = (pa & ~0x3FFu) | 1u;
    if (c->bus->sdram_asleep) {
        ng_bus_asleep_use(c->bus, "cpu", pa);
    }
    if (m->row[bank] == row) {
        return 0;
    }
    m->row[bank] = row;
    return 1;
}

static int region_ticks(const NgRegion *r, u32 pa, int write)
{
    if (r->io_ticks) {
        return r->io_ticks(r->io_ctx, pa - r->base, write);
    }
    return write ? r->cost_s : r->cost_n;
}

/* When the core goes on [DEV: bus.txt, an access and 0 to 20 NOPs with the bus
 * at a third to a sixth of the CPU's clock]: IO_SYNC cycles of its own clock
 * after an edge that comes this many ticks before the access's last. */
#define IO_READ_EARLY  3
#define IO_WRITE_EARLY 2
#define IO_SYNC        8u

/* A peripheral-bus access that may start at `from`: when the core goes on. */
static u64 io_access(ArmCpu *c, const NgRegion *r, u32 pa, int write, u64 from)
{
    ArmMem *m = &c->mem;
    u64 start = from > m->io_free ? from : m->io_free;
    u64 k = (start * 256u + m->tick_fp - 1u) / m->tick_fp;
    int n = region_ticks(r, pa, write), early = write ? IO_WRITE_EARLY : IO_READ_EARLY;
    int rest = (write ? 2 : 1) + (m->tick_fp <= 3u * 256u);
    u64 go = (k + (u64)(n > early ? n - early : 0)) * m->tick_fp / 256u + IO_SYNC;
    c->io_used = 1;
    /* [DEV] when the bus takes its next access: a tick after a read, two
     * after a write, and one more with the bus at a third of the CPU's clock */
    m->io_free = ((k + (u64)(n + rest)) * m->tick_fp + 255u) / 256u;
    return go > from ? go : from + 1u;
}

/* Cycles a write to r takes once it reaches the bus at `from`. */
static u64 write_cost(ArmCpu *c, const NgRegion *r, u32 pa, int size, u64 from)
{
    switch (r->kind) {
    case NG_MEM_SDRAM:
    {
        ArmMem *m = &c->mem;
        int t = m->wb_frac + (size == 4 ? MEM_SDRAM_WRITE : MEM_SDRAM_WRITE_SUB);
        m->wb_frac = t % 100;
        return (u64)(t / 100 + (sdram_row(c, pa) ? MEM_SDRAM_ROW_WRITE : 0));
    }
    case NG_MEM_TICKS:
        return io_access(c, r, pa, 1, from) - from;
    default:
    {
        int cyc = 0;
        ng_bus_charge(c->bus, pa, r->cost_n, r->cost_s, &cyc);
        return (u64)cyc;
    }
    }
}

static void wb_wait(ArmCpu *c)
{
    mem_stall_until(c, c->mem.wb_last);
    c->mem.wb_count = 0;
}

/* A store into the write buffer. */
static void wb_push(ArmCpu *c, const NgRegion *r, u32 pa, int size)
{
    ArmMem *m = &c->mem;
    u64 t = mem_now(c), start;
    while (m->wb_count && m->wb_done[m->wb_head] <= t) {
        m->wb_head = (m->wb_head + 1) % ARM_WB_DEPTH;
        m->wb_count--;
    }
    if (m->wb_count == ARM_WB_DEPTH) {
        mem_stall_until(c, m->wb_done[m->wb_head]);
        m->wb_head = (m->wb_head + 1) % ARM_WB_DEPTH;
        m->wb_count--;
        t = mem_now(c);
    }
    start = t > m->wb_last ? t : m->wb_last;
    m->wb_issue = start;
    m->wb_last = start + write_cost(c, r, pa, size, start);
    m->wb_done[(m->wb_head + m->wb_count) % ARM_WB_DEPTH] = m->wb_last;
    m->wb_count++;
}

/* An uncached read of r: waits for the write buffer, then the access. */
static void uncached_read(ArmCpu *c, const NgRegion *r, u32 pa, int size)
{
    /* [DEV] the peripheral bus takes a read a cycle after the write buffer
     * is empty (cpu3.txt, onchip_after_str and timer_after_8str) */
    u64 drained = c->mem.wb_last > mem_now(c) ? c->mem.wb_last + 1u : 0;
    wb_wait(c);
    switch (r->kind) {
    case NG_MEM_SDRAM:
        c->insn_cycles += (size == 4 ? MEM_SDRAM_READ : MEM_SDRAM_READ_SUB) +
                          (sdram_row(c, pa) ? MEM_SDRAM_ROW_READ : 0);
        break;
    case NG_MEM_TICKS:
        mem_stall_until(c, io_access(c, r, pa, 0, drained ? drained : mem_now(c)));
        break;
    case NG_MEM_FLASH:
        c->insn_cycles += size == 4 ? MEM_FLASH_READ : MEM_FLASH_READ_SUB;
        if (r->uses) {
            ++*r->uses;
        }
        break;
    default:
        ng_bus_charge(c->bus, pa, r->cost_n, r->cost_s, &c->insn_cycles);
        if (r->uses) {
            ++*r->uses;
        }
        break;
    }
}

/* An instruction fetch without the I-cache. */
static void uncached_fetch(ArmCpu *c, const NgRegion *r, u32 va, u32 pa, int size)
{
    if (va != c->fetch_next) {
        uncached_read(c, r, pa, size);
        uncached_read(c, r, pa, size);
    }
    c->fetch_next = va + (u32)size;
    uncached_read(c, r, pa, size);
}

/* An unbuffered write to r: waits for the write buffer, then the access. */
static void uncached_write(ArmCpu *c, const NgRegion *r, u32 pa, int size)
{
    u64 t;
    wb_wait(c);
    t = mem_now(c);
    mem_stall_until(c, t + write_cost(c, r, pa, size, t));
}

int arm_walk_cost(ArmCpu *c, u32 pa)
{
    const NgRegion *r = ng_bus_region(c->bus, pa);
    int before = c->insn_cycles;
    if (r) {
        uncached_read(c, r, pa, 4);
        /* [DEV] as after the write buffer, the peripheral bus takes the
         * access later: two cycles fit the times with the bus at a quarter
         * to a sixth of the CPU's clock (cpu11.txt, dtlb_inv_section) */
        if (c->mem.io_free < mem_now(c) + 2u) {
            c->mem.io_free = mem_now(c) + 2u;
        }
    }
    return c->insn_cycles - before;
}

/* A line fill from r (a cache miss): the write buffer first, then
 * `victim_dirty` lines written back, then the line. */
static void line_fill(ArmCpu *c, const NgRegion *r, u32 pa, int victim_dirty, int insn)
{
    wb_wait(c);
    c->bus->effects++; /* the next pass of the idle loop is quicker */
    if (victim_dirty) {
        c->insn_cycles += MEM_WRITE_BACK;
    }
    switch (r->kind) {
    case NG_MEM_SDRAM:
        c->insn_cycles += (insn ? MEM_IFILL_SDRAM : MEM_LINE_FILL_SDRAM) +
                          (sdram_row(c, pa) ? MEM_SDRAM_ROW_READ : 0);
        break;
    case NG_MEM_FLASH:
        c->insn_cycles += insn ? r->ifill : r->fill;
        if (r->uses) {
            ++*r->uses;
        }
        break;
    default:
    {
        /* [HYP] four uncached words. */
        int i;
        for (i = 0; i < 4; i++) {
            uncached_read(c, r, (pa & ~15u) + 4u * (u32)i, 4);
        }
        (void)insn;
        break;
    }
    }
}

/* The D-cache way holding mva's line, or -1. */
static inline int dcache_way(const ArmMem *m, u32 mva)
{
    u32 set = (mva >> 4) & (ARM_DC_SETS - 1u), tag = (mva & ~15u) | 1u;
    if ((m->dtag[set][0] & ~2u) == tag) {
        return 0;
    }
    if ((m->dtag[set][1] & ~2u) == tag) {
        return 1;
    }
    return -1;
}

/* Writes a dirty line's contents to memory; it is clean then. What that
 * costs is the caller's. */
static void dline_to_memory(ArmCpu *c, u32 set, u32 way)
{
    ArmMem *m = &c->mem;
    const u8 *line = m->ddata[way][set];
    u32 pa = m->dpa[set][way], avail = 0, i;
    const NgRegion *r;
    u8 *host = ng_bus_direct_write(c->bus, pa, &avail, &r);
    m->dtag[set][way] &= ~2u;
    m->dirty--;
    c->bus->effects++;
    if (host && avail >= 16u) {
        memcpy(host, line, 16);
        return;
    }
    for (i = 0; i < 16u; i += 4u) {
        ng_bus_write(c->bus, pa + i, ng_rd32le(line + i), 4, NULL);
    }
    /* [TRM] no abort: the store that made the line dirty is long done. */
    if (c->bus->fault && c->strict) {
        c->stop = ARM_STOP_BUS_FAULT;
    }
    c->bus->fault = 0;
}

/* A cacheable read: the byte at mva in its line, which a miss fills first,
 * from `host` (the byte at pa) if it is not NULL, else over the bus. NULL if
 * the bus faults. */
static inline u8 *dcache_read(ArmCpu *c, const NgRegion *r, u32 va, u32 pa, const u8 *host)
{
    ArmMem *m = &c->mem;
    u32 mva = mem_mva(c, va), set = (mva >> 4) & (ARM_DC_SETS - 1u), i;
    int way = dcache_way(m, mva);
    if (way < 0) {
        u32 *t;
        u8 *line;
        int dirty;
        way = m->dvictim[set];
        t = &m->dtag[set][way];
        line = m->ddata[way][set];
        dirty = (*t & 3u) == 3u;
        m->dvictim[set] ^= 1u;
        if (dirty) {
            dline_to_memory(c, set, (u32)way);
        }
        if (c->jit) {
            arm_jit_dline_gone(c, *t & ~15u);
        }
        *t = 0;
        line_fill(c, r, pa, dirty, 0);
        if (host) {
            memcpy(line, host - (pa & 15u), 16);
        } else {
            for (i = 0; i < 16u; i += 4u) {
                ng_wr32le(line + i, ng_bus_read(c->bus, (pa & ~15u) + i, 4, NULL));
                if (c->bus->fault) {
                    return NULL;
                }
            }
        }
        m->dpa[set][way] = pa & ~15u;
        *t = (mva & ~15u) | 1u;
    }
    return m->ddata[way][set] + (mva & 15u);
}

u8 *arm_dcache_peek(ArmCpu *c, u32 mva)
{
    int way = (c->cp15.control & CR_C) ? dcache_way(&c->mem, mva) : -1;
    return way < 0 ? NULL : c->mem.ddata[way][(mva >> 4) & (ARM_DC_SETS - 1u)] + (mva & 15u);
}

/* A store: a hit in a write-back page dirties the line, and memory does not
 * get it: the line's byte at mva is returned. Anything else goes to the
 * write buffer, or straight to memory if unbuffered (NULL). */
static inline u8 *dcache_write(ArmCpu *c, const NgRegion *r, u32 va, u32 pa, u32 value, int size, int attr)
{
    if (attr & ARM_MEM_CACHED) {
        ArmMem *m = &c->mem;
        u32 mva = mem_mva(c, va);
        int way = dcache_way(m, mva);
        if (way >= 0) {
            u32 set = (mva >> 4) & (ARM_DC_SETS - 1u), *t = &m->dtag[set][way];
            u8 *line = m->ddata[way][set];
            wr_host(line + (pa & 15u), value, size);
            if (attr & ARM_MEM_BUFFERED) {
                if (!(*t & 2u)) {
                    *t |= 2u;
                    m->dirty++;
                }
                return line + (mva & 15u);
            }
        }
        /* write-through: hit or miss, buffered [TRM] */
        wb_push(c, r, pa, size);
        return NULL;
    }
    if (attr & ARM_MEM_BUFFERED) {
        wb_push(c, r, pa, size);
    } else {
        uncached_write(c, r, pa, size);
    }
    return NULL;
}

/* ---- an underfed core (fault.h) ----
 *
 * [PAPER] A. Barenghi and others measured it on ARM926EJ-S chips
 * (docs/HARDWARE.md, "Injected faults"): only words loaded into the core go
 * wrong, data and instructions alike, by one bit read as 0 instead of 1,
 * always the same one on a given chip, at random moments. [HYP] The
 * ARM915T does the same, and a load that hits the D-cache too (they
 * measured with the cache off). */
static u32 lose_bits(ArmCpu *c, u32 v)
{
    ArmFault *f = &c->fault;
    u32 got = v & ~f->once;
    f->once = 0;
    if (f->load_rate) {
        c->bus->effects++; /* no pass of the idle loop is like the last */
        f->rng ^= f->rng << 13;
        f->rng ^= f->rng >> 17;
        f->rng ^= f->rng << 5;
        if (f->rng % 1000000u < f->load_rate) {
            got &= ~f->load_mask;
        }
    }
    f->hits += got != v;
    return got;
}

static inline u32 loaded(ArmCpu *c, u32 v)
{
    return c->fault.once | c->fault.load_rate ? lose_bits(c, v) : v;
}

/* An instruction fetched from memory, not from the I-cache. */
static inline u32 fetched(ArmCpu *c, u32 v)
{
    return c->fault.load_rate ? lose_bits(c, v) : v;
}

/* An instruction fetch from a cacheable page: the line in the I-cache,
 * filled first on a miss, from `host` (the byte at pa) if it is not NULL,
 * else over the bus. NULL if the bus faults. The line the last fetch hit
 * stays in the cache until an I-cache miss or operation, so fetches within
 * it skip the lookup. */
static inline const u8 *icache_fetch(ArmCpu *c, const NgRegion *r, u32 va, u32 pa, const u8 *host)
{
    ArmMem *m = &c->mem;
    u32 mva = mem_mva(c, va), tag = (mva & ~15u) | 1u, set, way, i;
    u32 *t;
    u8 *line;
    if (tag == m->iline) {
        return m->idata[m->iset][m->iway];
    }
    set = (mva >> 4) & (ARM_IC_SETS - 1u);
    t = m->itag[set];
    if (t[0] == tag || t[1] == tag) {
        way = t[0] == tag ? 0u : 1u;
    } else {
        way = m->ivictim[set];
        line = m->idata[set][way];
        t[way] = 0;
        m->iline = 0; /* it may be the line replaced */
        if (c->jit) {
            arm_jit_line_filled(c, set, way);
        }
        if (r) {
            line_fill(c, r, pa, 0, 1);
        }
        if (host) {
            memcpy(line, host - (pa & 15u), 16);
        } else {
            for (i = 0; i < 16u; i += 4u) {
                ng_wr32le(line + i, ng_bus_read(c->bus, (pa & ~15u) + i, 4, NULL));
                if (c->bus->fault) {
                    return NULL;
                }
            }
        }
        for (i = 0; i < 16u && c->fault.load_rate; i += 4u) {
            ng_wr32le(line + i, lose_bits(c, ng_rd32le(line + i)));
        }
        t[way] = tag;
        m->ivictim[set] ^= 1u;
    }
    m->iline = tag;
    m->iset = set;
    m->iway = way;
    return m->idata[set][way];
}

void arm_icache_drop(ArmCpu *c, u32 mva)
{
    ArmMem *m = &c->mem;
    u32 set = (mva >> 4) & (ARM_IC_SETS - 1u), tag = (mva & ~15u) | 1u, i;
    for (i = 0; i < 2; i++) {
        if (m->itag[set][i] == tag) {
            m->itag[set][i] = 0;
            if (c->jit) {
                arm_jit_line_filled(c, set, i);
            }
        }
    }
    m->iline = 0;
}

/* With the MMU off every fetch is cacheable when the I-cache is on. */
static int fetch_attr(const ArmCpu *c, u8 cb)
{
    return ((c->cp15.control & CR_I) && (!(c->cp15.control & CR_M) || (cb & 2))) ? ARM_MEM_CACHED : 0;
}

const ArmFastPage *arm_fetch_page(ArmCpu *c, u32 va, int user)
{
    const ArmFastPage *e = fast_entry(c->fast_fetch, va, user);
    u32 mask;
    if ((e->gen != c->bus->gen || e->key != fast_key(va, user)) && (mask = cp15_itlb_mask(c, va)) != 0) {
        u32 pa;
        u8 cb;
        if (!cp15_translate(c, va, 2, user, &pa, &cb)) { /* a hit: no cost */
            c->miss_fetch++;
            fast_fill(c, c->fast_fetch, va, user, pa, 0, fetch_attr(c, cb));
            if (c->jit && e->host.rd && (e->attr & ARM_MEM_CACHED)) {
                arm_jit_page_back(c, va, user, mask);
            }
        }
    }
    return e->host.rd && e->gen == c->bus->gen && e->key == fast_key(va, user) && (e->attr & ARM_MEM_CACHED) ? e : NULL;
}

void arm_fetch_line(ArmCpu *c, const ArmFastPage *e, u32 va)
{
    (void)icache_fetch(c, e->region, va, e->pa | (va & 0x3FFu), e->host.rd + (va & 0x3FFu));
}

/* A clean of a D-cache line: its cycles. */
static int dcache_clean(ArmCpu *c, u32 set, u32 way, int invalidate)
{
    u32 *t = &c->mem.dtag[set][way];
    int cyc = 8; /* [DEV] */
    if ((*t & 3u) == 3u) {
        dline_to_memory(c, set, way);
        cyc += MEM_CLEAN_DIRTY;
    }
    if (c->jit) {
        if (invalidate) {
            arm_jit_dline_gone(c, *t & ~15u);
        } else {
            arm_jit_dline_clean(c, *t & ~15u);
        }
    }
    *t = invalidate ? 0u : (*t & ~2u);
    return cyc;
}

int arm_cache_op(ArmCpu *c, int crm, int opc2, u32 v)
{
    ArmMem *m = &c->mem;
    u32 mva = v & ~15u, set;
    int way;
    switch ((crm << 4) | opc2) {
    case 0x50: /* invalidate I-cache [DEV] 24.5 with the refill the next
                * instruction needs */
        memset(m->itag, 0, sizeof m->itag);
        if (c->jit) {
            arm_jit_lines_gone(c);
        }
        m->iline = 0;
        return 6;
    case 0x51: /* invalidate I-cache line (MVA) [HYP] 5 */
        arm_icache_drop(c, mva);
        return 5;
    case 0x60: /* invalidate D-cache [HYP] as the I-cache's */
        memset(m->dtag, 0, sizeof m->dtag);
        if (c->jit) {
            arm_jit_dlines_gone(c);
        }
        m->dirty = 0;
        return 5;
    case 0x70: /* invalidate both [HYP] */
        memset(m->itag, 0, sizeof m->itag);
        if (c->jit) {
            arm_jit_lines_gone(c);
        }
        memset(m->dtag, 0, sizeof m->dtag);
        if (c->jit) {
            arm_jit_dlines_gone(c);
        }
        m->iline = 0;
        m->dirty = 0;
        return 5;
    case 0x61: /* invalidate D-cache line (MVA) [DEV] 5 */
        way = dcache_way(m, mva);
        if (way >= 0) {
            u32 *t = &m->dtag[(mva >> 4) & (ARM_DC_SETS - 1u)][way];
            if (*t & 2u) {
                m->dirty--;
            }
            *t = 0;
            if (c->jit) {
                arm_jit_dline_gone(c, mva);
            }
        }
        return 5;
    case 0xA0: /* clean the whole D-cache (TI) [DEV] 8, and 8 a dirty line */
    {
        int cyc = 8 + 8 * m->dirty;
        for (set = 0; set < ARM_DC_SETS && m->dirty; set++) {
            for (way = 0; way < 2; way++) {
                if (m->dtag[set][way] & 2u) {
                    dline_to_memory(c, set, (u32)way);
                }
            }
        }
        if (c->jit) {
            arm_jit_dlines_clean(c);
        }
        return cyc;
    }
    case 0xA1: /* clean D-cache line (MVA) [DEV] */
    case 0xE1: /* clean and invalidate D-cache line (MVA) [HYP] as by index */
        way = dcache_way(m, mva);
        if (way < 0) {
            return 8;
        }
        return dcache_clean(c, (mva >> 4) & (ARM_DC_SETS - 1u), (u32)way, opc2 == 1 && crm == 14);
    case 0xA2: /* clean D-cache line (index: set 11:4, way 31) [HYP] */
    case 0xE2: /* clean and invalidate D-cache line (index) [DEV] */
        return dcache_clean(c, (v >> 4) & (ARM_DC_SETS - 1u), v >> 31, crm == 14);
    case 0xA4: /* drain the write buffer [DEV] at least 5 */
    {
        /* [DEV] waits until the buffer has started its last write, not
         * for that write to end: a loop of 4 stores and a drain runs in
         * 24.4 cycles, 5 fewer than waiting for the last write's end would
         * take. [HYP] a cycle after the start. */
        int before = c->insn_cycles, cyc;
        u64 until = m->wb_issue + 1u < m->wb_last ? m->wb_issue + 1u : m->wb_last;
        mem_stall_until(c, until);
        cyc = c->insn_cycles - before;
        c->insn_cycles = before;
        return cyc > 5 ? cyc : 5;
    }
    case 0xD1: /* prefetch I-cache line [HYP] no effect */
        return 5;
    default:
        return -1;
    }
}

void arm_set_clock(ArmCpu *c, u32 bus_div) { c->mem.tick_fp = bus_div * 256u; }

/* ---- memory access ---- */

static int bus_check(ArmCpu *c)
{
    if (!c->bus->fault) {
        return 1;
    }
    c->bus->fault = 0;
    if (c->strict) {
        c->stop = ARM_STOP_BUS_FAULT;
        c->abort = 1;
        return 0;
    }
    return 0;
}

u32 arm_read(ArmCpu *c, u32 va, int size, int user)
{
    u32 pa, fsr, v;
    u8 cb = 0;
    int attr;
    ArmFastPage *e;
    const NgRegion *r;
    /* User mode's own accesses are checked as user accesses too, not only
     * LDRT's: without this, user code could read ENOS's window at
     * 0x51400000 (AP 01, supervisor only), which a phone refuses. */
    user |= (c->cpsr & 0x1Fu) == ARM_MODE_USR;
    /* [DEV] a load right after a store loses a cycle (LDR, LDM; hit or
     * miss, any address); one with an instruction between does not. */
    if (c->pc - c->st_pc == ((c->cpsr & PSR_T) ? 2u : 4u) && c->cycles - c->st_end <= 8u) {
        c->insn_cycles++;
        c->st_pc = 1u;
    }
    if ((c->cp15.control & CR_A) && (va & (u32)(size - 1))) {
        data_fault(c, va, 0x1);
        return 0;
    }
    e = fast_entry(c->fast_read, va, user);
    if (e->gen == c->bus->gen && e->key == fast_key(va, user)) {
        pa = (e->pa | (va & 0x3FFu)) & ~(u32)(size - 1);
        if (e->host.rd) {
            const u8 *p = e->host.rd + (pa & 0x3FFu);
            if (e->attr & ARM_MEM_CACHED) {
                p = dcache_read(c, e->region, va, pa, p);
                if (c->jit) {
                    arm_jit_dline_read(c, va, user, p);
                }
                p -= va - (va & ~(u32)(size - 1));
            } else {
                uncached_read(c, e->region, pa, size);
            }
            return loaded(c, rd_host(p, size));
        }
        attr = e->attr;
    } else {
        c->miss_read++;
        fsr = cp15_translate(c, va, 0, user, &pa, &cb);
        if (fsr) {
            data_fault(c, va, fsr);
            return 0;
        }
        attr = (c->cp15.control & CR_M) ? (((c->cp15.control & CR_C) ? (cb & 2) : 0) | (cb & 1)) : 0;
        fast_fill(c, c->fast_read, va, user, pa, 0, attr);
        pa &= ~(u32)(size - 1);
    }
    r = ng_bus_region(c->bus, pa);
    if (r && (attr & ARM_MEM_CACHED)) {
        const u8 *p = dcache_read(c, r, va, pa, NULL);
        v = p ? rd_host(p - (va & (u32)(size - 1)), size) : 0;
    } else {
        if (r) {
            uncached_read(c, r, pa, size);
        }
        v = ng_bus_read(c->bus, pa, size, NULL);
    }
    if (!bus_check(c)) {
        if (c->stop != ARM_STOP_BUS_FAULT) {
            data_fault(c, va, 0x8);
        }
        return 0;
    }
    return loaded(c, v);
}

static int fetch(ArmCpu *c, u32 va, int size, u32 *out);

/* A store near its own instruction: the next two were fetched before it
 * reached memory, so they run as they were [DEV: smc_same_line]. Their
 * lines go into the I-cache first, at the cost their own fetch would have
 * had. Uncached code would need the two instructions themselves kept; the
 * phone runs none that changes itself so close [HYP]. */
static void prefetch_ahead(ArmCpu *c)
{
    u32 step = (c->cpsr & PSR_T) ? 2u : 4u, i, insn;
    ArmStop stop = c->stop;
    for (i = 1; i <= 2; i++) {
        u32 va = c->pc + i * step, ifsr = c->cp15.ifsr;
        if (arm_fetch_page(c, va, (c->cpsr & 0x1Fu) == ARM_MODE_USR)) {
            (void)fetch(c, va, (int)step, &insn);
        }
        c->cp15.ifsr = ifsr;
    }
    c->stop = stop;
}

void arm_write(ArmCpu *c, u32 va, u32 value, int size, int user)
{
    u32 pa, fsr;
    u8 cb = 0;
    int attr;
    ArmFastPage *e;
    const NgRegion *r;
    user |= (c->cpsr & 0x1Fu) == ARM_MODE_USR;
    c->bus->effects++;
    c->st_pc = c->pc;
    if (va - c->pc < 12u) {
        prefetch_ahead(c);
    }
    if ((c->cp15.control & CR_A) && (va & (u32)(size - 1))) {
        data_fault(c, va, 0x1);
        return;
    }
    e = fast_entry(c->fast_write, va, user);
    if (e->gen == c->bus->gen && e->key == fast_key(va, user)) {
        pa = (e->pa | (va & 0x3FFu)) & ~(u32)(size - 1);
        if (e->host.wr) {
            const u8 *p = dcache_write(c, e->region, va, pa, value, size, e->attr);
            c->st_end = mem_now(c);
            if (!p) {
                wr_host(e->host.wr + (pa & 0x3FFu), value, size);
            } else if (c->jit) {
                arm_jit_dline_dirty(c, va, user, p);
            }
            return;
        }
        attr = e->attr;
    } else {
        c->miss_write++;
        fsr = cp15_translate(c, va, 1, user, &pa, &cb);
        if (fsr) {
            data_fault(c, va, fsr);
            return;
        }
        attr = (c->cp15.control & CR_M) ? (((c->cp15.control & CR_C) ? (cb & 2) : 0) | (cb & 1)) : 0;
        fast_fill(c, c->fast_write, va, user, pa, 1, attr);
        pa &= ~(u32)(size - 1);
    }
    r = ng_bus_region(c->bus, pa);
    if (r && dcache_write(c, r, va, pa, value, size, attr)) {
        c->st_end = mem_now(c);
        return;
    }
    c->st_end = mem_now(c);
    ng_bus_write(c->bus, pa, value, size, NULL);
    if (!bus_check(c)) {
        if (c->stop != ARM_STOP_BUS_FAULT) {
            data_fault(c, va, 0x8);
        }
        return;
    }
}

/* Returns 0 on a prefetch abort (IFSR set). */
static int fetch(ArmCpu *c, u32 va, int size, u32 *out)
{
    u32 pa, fsr;
    u8 cb = 0;
    int attr, user = (c->cpsr & 0x1Fu) == ARM_MODE_USR;
    ArmFastPage *e = fast_entry(c->fast_fetch, va, user);
    const NgRegion *r;
    if (e->gen == c->bus->gen && e->key == fast_key(va, user)) {
        pa = e->pa | (va & 0x3FFu);
        if (e->host.rd) {
            const u8 *p = e->host.rd + (pa & 0x3FFu);
            if (e->attr & ARM_MEM_CACHED) {
                p = icache_fetch(c, e->region, va, pa, p) + (pa & 15u);
            } else {
                uncached_fetch(c, e->region, va, pa, size);
            }
            *out = (e->attr & ARM_MEM_CACHED) ? rd_host(p, size) : fetched(c, rd_host(p, size));
            return 1;
        }
        attr = e->attr;
    } else {
        c->miss_fetch++;
        fsr = cp15_translate(c, va, 2, user, &pa, &cb);
        if (fsr) {
            c->cp15.ifsr = fsr;
            return 0;
        }
        attr = fetch_attr(c, cb);
        fast_fill(c, c->fast_fetch, va, user, pa, 0, attr);
        if (c->jit && e->host.rd && attr) {
            arm_jit_page_back(c, va, user, cp15_itlb_mask(c, va));
        }
    }
    r = ng_bus_region(c->bus, pa);
    if (attr & ARM_MEM_CACHED) {
        const u8 *line = icache_fetch(c, r, va, pa, NULL);
        *out = line ? rd_host(line + (pa & 15u), size) : 0;
    } else {
        if (r) {
            uncached_fetch(c, r, va, pa, size);
        }
        *out = fetched(c, ng_bus_read(c->bus, pa, size, NULL));
    }
    if (c->bus->fault) {
        c->bus->fault = 0;
        if (c->strict) {
            c->stop = ARM_STOP_BUS_FAULT;
            return -1;
        }
        c->cp15.ifsr = 0x8;
        return 0;
    }
    return 1;
}

/* ---- lifecycle ---- */

void arm_init(ArmCpu *c, NgBus *bus)
{
    arm_decode_init();
    memset(c, 0, sizeof *c);
    c->bus = bus;
    bus->part_changed = part_changed;
    bus->part_ctx = c;
    c->strict = 1;
    c->fault.pc = ARM_NO_PC;
    c->fault.rng = 0x2545F491u;
    bus->pc_for_log = &c->pc;
    arm_reset(c);
}

void arm_reset(ArmCpu *c)
{
    NgBus *bus = c->bus;
    int strict = c->strict, trace = c->trace, block_a1 = c->block_a1;
    u64 trace_from = c->trace_from;
    u64 cycles = c->cycles;
    int (*rom_hle)(struct ArmCpu *, void *, u32) = c->rom_hle;
    void *rom_hle_ctx = c->rom_hle_ctx;
    u32 fw_hook_pc = c->fw_hook_pc, idle_pc = c->idle_pc;
    int (*fw_hook)(struct ArmCpu *, void *) = c->fw_hook;
    void *fw_hook_ctx = c->fw_hook_ctx;
    u32 watch_pc = c->watch_pc;
    void (*watch)(struct ArmCpu *, void *) = c->watch;
    void *watch_ctx = c->watch_ctx;
    u32 bp[ARM_MAX_BP];
    int nbp = c->nbp, dbg = c->dbg, app_wait = c->dbg_app_wait;
    ArmFault fault = c->fault;
    struct JitState *jit = c->jit;
    memcpy(bp, c->bp, sizeof bp);
    memset(c, 0, sizeof *c);
    memcpy(c->bp, bp, sizeof bp);
    c->fault = fault;
    c->jit = jit;
    if (jit) {
        arm_jit_dlines_gone(c);
        arm_jit_lines_gone(c);
    }
    c->nbp = nbp;
    c->dbg = dbg;
    c->dbg_app_wait = app_wait;
    c->bus = bus;
    c->strict = strict;
    c->block_a1 = block_a1;
    c->trace = trace;
    c->trace_from = trace_from;
    c->cycles = cycles;
    c->rom_hle = rom_hle;
    c->rom_hle_ctx = rom_hle_ctx;
    c->fw_hook_pc = fw_hook_pc;
    c->fw_hook = fw_hook;
    c->fw_hook_ctx = fw_hook_ctx;
    c->watch_pc = watch_pc;
    c->watch = watch;
    c->watch_ctx = watch_ctx;
    c->idle_pc = idle_pc;
    c->lfsr = 0xACE1u;
    c->st_pc = 1u;
    c->mrc_pc = 1u;
    c->fetch_next = 1u;
    arm_set_clock(c, 1); /* the ASIC sets it */
    /* Registers other than CPSR are UNPREDICTABLE after reset; zero them
     * so runs are deterministic. CPSR: SVC, IRQ and FIQ masked, ARM. */
    c->cpsr = ARM_MODE_SVC | PSR_I | PSR_F;
    cp15_reset(c);
    c->next_pc = (c->cp15.control & CR_V) ? 0xFFFF0000u : 0u;
}

int arm_bp_add(ArmCpu *c, u32 addr)
{
    int i;
    for (i = 0; i < c->nbp; i++) {
        if (c->bp[i] == addr) {
            return 1;
        }
    }
    if (c->nbp >= ARM_MAX_BP) {
        return 0;
    }
    c->bp[c->nbp++] = addr;
    c->dbg = 1;
    return 1;
}

int arm_bp_remove(ArmCpu *c, u32 addr)
{
    int i;
    for (i = 0; i < c->nbp; i++) {
        if (c->bp[i] == addr) {
            c->bp[i] = c->bp[--c->nbp];
            c->dbg = c->nbp != 0;
            return 1;
        }
    }
    return 0;
}

/* Is this the address space the breakpoints are for? */
static int app_context(const ArmCpu *c)
{
    return !c->dbg_app_context || (c->cp15.ttb == c->dbg_app_ttb && c->cp15.fcse_pid == c->dbg_app_pid);
}

/* Notes where the application's thread goes on, if a step is under way and
 * the thread is about to lose the CPU: to an interrupt, or to the kernel call
 * it has just made (the CPU is at the SWI's vector then). Without this the
 * step would end in the kernel. Aborts are not among them: a thread seldom
 * comes back from one, and the vector is where to look at it. */
static void step_away(ArmCpu *c)
{
    u32 mode = c->cpsr & 0x1Fu;
    if (!c->dbg_step || !c->dbg_app_context || c->dbg_away) {
        return;
    }
    if (mode == ARM_MODE_USR) {
        if (c->dbg_step == 1 || c->dbg_step_user) {
            c->dbg_away_pc = c->next_pc;
            c->dbg_away_lr = c->next_pc;
            c->dbg_away_sp = c->r[13];
            c->dbg_away = 1;
        }
    } else if (mode == ARM_MODE_SVC && c->dbg_step == 2 && c->dbg_step_user && (c->next_pc & 0xFFFFu) == 8u) {
        c->dbg_away_pc = c->r[14];
        c->dbg_away_lr = c->dbg_step_lr & ~1u;
        c->dbg_away_sp = c->dbg_step_sp;
        c->dbg_away = 1;
    }
}

static int step_back(const ArmCpu *c)
{
    return (c->cpsr & 0x1Fu) == ARM_MODE_USR && (c->pc == c->dbg_away_pc || c->pc == c->dbg_away_lr) &&
           c->r[13] == c->dbg_away_sp && app_context(c);
}

void arm_set_irq(ArmCpu *c, int level) { c->irq_line = level; }
void arm_set_fiq(ArmCpu *c, int level) { c->fiq_line = level; }

/* ---- idle skip ----
 *
 * When the CPU comes to idle_pc twice in one arm_run in the same state
 * (registers, banked registers, PSRs, interrupt lines, pending load
 * latencies counted from the cycle count, the bus's last address for
 * sequential accesses, and the fast paths' generation, which moves with
 * any TLB or CP15 change) and nothing in between can have changed the
 * machine (NgBus.effects: no store, exception, fault, coprocessor write,
 * hook or device access other than a read that changes nothing), then the
 * pass between the two is a pure function of a state that it left as it
 * found it. Every later pass is the same pass with the same cycles, until
 * something outside the CPU changes, which only happens between arm_run
 * calls (machine.c advances the devices there). So the passes that end
 * before the budget does are counted instead of run: the cycle count and
 * the pending load latencies move on by whole passes. What the CPU and the
 * machine do afterwards is the same, cycle for cycle, as if they had run.
 * Off while tracing, so that the trace shows every instruction. */
static void idle_state(const ArmCpu *c, ArmIdleState *s)
{
    int i;
    memset(s, 0, sizeof *s);
    s->effects = c->bus->effects;
    s->gen = c->bus->gen;
    for (i = 0; i < 16; i++) {
        s->ready[i] = c->reg_ready[i] > c->cycles ? c->reg_ready[i] - c->cycles : 0;
    }
    memcpy(s->r, c->r, sizeof s->r);
    s->cpsr = c->cpsr;
    s->spsr = c->spsr;
    memcpy(s->bank_r13, c->bank_r13, sizeof s->bank_r13);
    memcpy(s->bank_r14, c->bank_r14, sizeof s->bank_r14);
    memcpy(s->bank_spsr, c->bank_spsr, sizeof s->bank_spsr);
    memcpy(s->usr_r8_12, c->usr_r8_12, sizeof s->usr_r8_12);
    memcpy(s->fiq_r8_12, c->fiq_r8_12, sizeof s->fiq_r8_12);
    s->last_addr = c->bus->last_addr;
    /* Memory timing: the write buffer's and the peripheral bus's work in
     * hand, the SDRAM's open rows, and the bus's phase when the pass used
     * that bus. The caches' tags need no comparing: a line filled in the
     * pass counts as an effect (line_fill), and hits change nothing. */
    s->wb_left = c->mem.wb_last > c->cycles ? c->mem.wb_last - c->cycles : 0;
    s->io_left = c->mem.io_free > c->cycles ? c->mem.io_free - c->cycles : 0;
    memcpy(s->row, c->mem.row, sizeof s->row);
    s->io_phase = c->io_used ? (u32)((c->cycles * 256u) % c->mem.tick_fp) : 0;
    s->irq_line = c->irq_line;
    s->fiq_line = c->fiq_line;
    s->wfi = c->wfi;
}

static void idle_check(ArmCpu *c, u64 end)
{
    ArmIdleState now;
    idle_state(c, &now);
    if (c->idle.valid && !memcmp(&now, &c->idle.st, sizeof now)) {
        u64 pass = c->cycles - c->idle.cycles;
        u64 n = (end - 1u - c->cycles) / pass, skip = n * pass;
        int i;
        for (i = 0; i < 16; i++) {
            if (c->reg_ready[i] > c->cycles) {
                c->reg_ready[i] += skip;
            }
        }
        if (c->ready_max > c->cycles) {
            c->ready_max += skip;
        }
        if (c->mem.wb_last > c->cycles) {
            c->mem.wb_last += skip;
            c->mem.wb_issue += skip;
            for (i = 0; i < ARM_WB_DEPTH; i++) {
                c->mem.wb_done[i] += skip;
            }
        }
        if (c->mem.io_free > c->cycles) {
            c->mem.io_free += skip;
        }
        c->io_used = 0;
        c->cycles += skip;
        c->idle_skipped += skip;
        c->idle.cycles = c->cycles;
        return;
    }
    memcpy(&c->idle.st, &now, sizeof now);
    c->idle.cycles = c->cycles;
    c->idle.valid = 1;
    c->io_used = 0;
}

ArmStop arm_run(ArmCpu *c, u64 budget)
{
    u64 end = c->cycles + budget;
    c->stop = ARM_STOP_NONE;
    c->idle.valid = 0;
    while (c->cycles < end) {
        u32 insn = 0, glitched = 0;
        int f, thumb;

        /* Interrupt lines and wait-for-interrupt, which are rarely set,
         * share one test. */
        if (c->wfi | c->irq_line | c->fiq_line) {
            if (c->wfi) {
                /* nIRQ/nFIQ wake the core regardless of the CPSR masks. */
                if (c->irq_line || c->fiq_line) {
                    c->wfi = 0;
                } else {
                    c->idle_skipped += end - c->cycles;
                    c->cycles = end;
                    break;
                }
            }
            c->pc = c->next_pc;
            c->insn_cycles = 0;
            c->branched = 0;
            c->abort = 0;
            if (c->fiq_line && !(c->cpsr & PSR_F)) {
                step_away(c);
                enter_exception(c, 0x1C, ARM_MODE_FIQ, c->next_pc + 4u, 1);
                c->cycles += (u64)c->insn_cycles;
                continue;
            }
            if (c->irq_line && !(c->cpsr & PSR_I)) {
                step_away(c);
                enter_exception(c, 0x18, ARM_MODE_IRQ, c->next_pc + 4u, 0);
                c->cycles += (u64)c->insn_cycles;
                continue;
            }
        } else {
            c->pc = c->next_pc;
            c->insn_cycles = 0;
            c->branched = 0;
            c->abort = 0;
        }

        if (c->jit && arm_jit_run(c, end)) {
            if (c->stop) {
                break;
            }
            continue;
        }

        if (c->dbg | c->dbg_step) {
            int hit = 0, i;
            if (c->dbg_step == 2) {
                step_away(c);
            }
            if (c->dbg_step && c->dbg_away && step_back(c)) {
                c->dbg_away = 0;
            }
            if (c->dbg_step && c->dbg_away) {
                /* Other threads may still come to a breakpoint. */
                if (app_context(c)) {
                    for (i = 0; i < c->nbp; i++) {
                        hit |= c->bp[i] == c->pc;
                    }
                }
            } else if (c->dbg_step == 2) {
                c->dbg_step = 0;
                hit = 1;
            } else if (c->dbg_step == 1) {
                c->dbg_step = 2;
                c->dbg_step_user = c->dbg_app_context && (c->cpsr & 0x1Fu) == ARM_MODE_USR;
                c->dbg_step_sp = c->r[13];
                c->dbg_step_lr = c->r[14];
            } else if (app_context(c)) {
                if (c->dbg_skip && c->dbg_skip_pc == c->pc) {
                    c->dbg_skip = 0;
                } else {
                    for (i = 0; i < c->nbp; i++) {
                        hit |= c->bp[i] == c->pc;
                    }
                }
            }
            if (hit) {
                c->next_pc = c->pc;
                c->stop = ARM_STOP_BREAK;
                break;
            }
        }

        /* The PCs with something to do before their instruction. */
        if ((c->pc == c->idle_pc) | (c->pc == c->fw_hook_pc) | (c->pc == c->fault.pc) | (c->pc == c->watch_pc)) {
            if (c->watch && c->pc == c->watch_pc) {
                c->watch(c, c->watch_ctx);
            }
            if (c->pc == c->fault.pc && c->fault.count && !--c->fault.count) {
                c->fault.pc = ARM_NO_PC;
                c->bus->effects++;
                ng_log(NG_LOG_INFO, "fault: the glitch hits %08X at cycle %llu", (unsigned)c->pc,
                       (unsigned long long)c->cycles);
                if (c->fault.what == ARM_GLITCH_SKIP) {
                    c->next_pc = c->pc + ((c->cpsr & PSR_T) ? 2u : 4u);
                    c->cycles += 1u;
                    continue;
                }
                if (c->fault.what == ARM_GLITCH_CODE) {
                    glitched = c->fault.mask;
                } else {
                    c->fault.once = c->fault.mask;
                }
            }
            if (c->pc == c->idle_pc && c->idle_pc && !c->trace && !c->fault.count) {
                idle_check(c, end);
            }
            if (c->fw_hook && c->pc == c->fw_hook_pc) {
                c->bus->effects++;
                if (c->fw_hook(c, c->fw_hook_ctx)) {
                    c->cycles += 1u;
                    continue;
                }
            }
        }

        thumb = (c->cpsr & PSR_T) != 0;
        {
            /* The fetch fast path's hit case, inline (see fetch). Never
             * the on-chip ROM's page (fast_fill), so its routines are
             * looked for only off this path. */
            u32 va = c->pc;
            int user = (c->cpsr & 0x1Fu) == ARM_MODE_USR;
            ArmFastPage *e = fast_entry(c->fast_fetch, va, user);
            if (e->host.rd && e->gen == c->bus->gen && e->key == fast_key(va, user)) {
                u32 pa = e->pa | (va & 0x3FFu);
                const u8 *p = e->host.rd + (pa & 0x3FFu);
                if (e->attr & ARM_MEM_CACHED) {
                    p = icache_fetch(c, e->region, va, pa, p) + (pa & 15u);
                } else {
                    uncached_fetch(c, e->region, va, pa, thumb ? 2 : 4);
                }
                insn = rd_host(p, thumb ? 2 : 4);
                if (!(e->attr & ARM_MEM_CACHED)) {
                    insn = fetched(c, insn);
                }
                f = 1;
            } else {
                /* On-chip ROM: emulate the routine instead of fetching
                 * (asic.c). */
                if (c->rom_hle && (c->pc & ~0xFFFu) == 0x58000000u) {
                    u32 off = c->pc & 0xFFFu;
                    c->bus->effects++;
                    if (((off >= 0xCF4u && off <= 0xF38u) || off == 0x908u) &&
                        c->rom_hle(c, c->rom_hle_ctx, off)) {
                        c->cycles += (u64)(c->insn_cycles > 0 ? c->insn_cycles : 1);
                        if (c->stop) {
                            break;
                        }
                        continue;
                    }
                }
                f = fetch(c, va, thumb ? 2 : 4, &insn);
            }
        }
        if (f > 0 && c->dbg_app_wait && !thumb && (c->cpsr & 0x1Fu) == ARM_MODE_USR &&
            insn == 0xE1A08008u) {
            static const u32 marker[] = { 0xE1A09009u, 0xE1A0A00Au, 0xE1A0B00Bu, 0xE12FFF1Eu };
            u32 v, info[5], addr = c->r[0];
            int i, valid = addr <= 0xFFFFFFECu && c->pc <= 0xFFFFFFECu;
            for (i = 0; valid && i < 4; i++) {
                valid = arm_peek(c, c->pc + 4u * (u32)(i + 1), 4, &v) && v == marker[i];
            }
            for (i = 0; valid && i < 5; i++) {
                valid = arm_peek(c, addr + 4u * (u32)i, 4, &info[i]);
            }
            if (valid && info[0] == 0x4E474442u) {
                c->dbg_app_text = info[1] - info[2];
                c->dbg_app_data = info[3] - info[4];
                c->dbg_app_ttb = c->cp15.ttb;
                c->dbg_app_pid = c->cp15.fcse_pid;
                c->dbg_app_context = 1;
                c->dbg_app_ready = 1;
                c->dbg_app_wait = 0;
                c->next_pc = c->pc;
                c->stop = ARM_STOP_BREAK;
                break;
            }
        }
        if (glitched) {
            c->fault.hits += (insn & glitched) != 0;
            insn &= ~glitched;
        }
        if (thumb) {
            c->next_pc = c->pc + 2u;
            c->r[15] = c->pc + 4u;
        } else {
            c->next_pc = c->pc + 4u;
            c->r[15] = c->pc + 8u;
        }
        if (f < 0) {
            c->next_pc = c->pc;
            break;
        }
        if (f == 0) {
            exc_prefetch_abort(c);
        } else {
            if (c->trace && c->cycles >= c->trace_from) {
                ng_log(NG_LOG_TRACE, "%08X: %0*X  cpsr=%08X", c->pc,
                       (c->cpsr & PSR_T) ? 4 : 8, insn, c->cpsr);
            }
            if (thumb) {
                arm_exec_thumb(c, insn);
            } else {
                arm_exec_arm(c, insn);
            }
        }
        c->cycles += (u64)(c->insn_cycles > 0 ? c->insn_cycles : 1);
        if (c->stop) {
            break;
        }
    }
    if (!c->stop && c->cycles >= end) {
        c->stop = ARM_STOP_BUDGET;
    }
    return c->stop;
}

void arm_dump(const ArmCpu *c)
{
    int i;
    for (i = 0; i < 16; i += 4) {
        ng_log(NG_LOG_INFO, "r%-2d=%08X r%-2d=%08X r%-2d=%08X r%-2d=%08X",
               i, c->r[i], i + 1, c->r[i + 1], i + 2, c->r[i + 2], i + 3, c->r[i + 3]);
    }
    /* pc: of the last instruction the interpreter ran, here or for the JIT. */
    ng_log(NG_LOG_INFO, "pc=%08X next=%08X cpsr=%08X spsr=%08X cycles=%llu",
           c->pc, c->next_pc, c->cpsr, c->spsr, (unsigned long long)c->cycles);
    ng_log(NG_LOG_INFO, "cp15: ctrl=%08X ttb=%08X dacr=%08X dfsr=%08X ifsr=%08X far=%08X pid=%08X",
           c->cp15.control, c->cp15.ttb, c->cp15.dacr, c->cp15.dfsr,
           c->cp15.ifsr, c->cp15.far, c->cp15.fcse_pid);
}

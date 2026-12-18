/* ngage-emu: ARM920T core: state, modes, exceptions, memory path, run loop. */
#include "arm920t.h"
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

static ArmFastPage *fast_entry(ArmFastPage *t, u32 va)
{
    return &t[(va >> 10) & (ARM_FAST_PAGES - 1u)];
}

static u32 fast_key(u32 va, int user)
{
    return (va & ~0x3FFu) | (user ? 1u : 0u);
}

/* Remembers that va (user) translated to pa; free_ is what the full path
 * passes as "no cycles". */
static void fast_fill(ArmCpu *c, ArmFastPage *t, u32 va, int user, u32 pa, int write, int free_)
{
    ArmFastPage *e = fast_entry(t, va);
    u32 avail = 0, page = pa & ~0x3FFu;
    u8 *host = ng_bus_direct(c->bus, page, write, &avail, &e->cost_n, &e->cost_s);
    if (!host || avail < 0x400u) {
        host = NULL;
        /* Costs still come from the bus on every access. */
    }
    if (t == c->fast_fetch && (va & ~0xFFFu) == 0x58000000u) {
        /* The on-chip ROM's page: arm_run emulates its routines before
         * a fetch, and only off the inline fetch path. */
        host = NULL;
    }
    e->gen = c->bus->gen;
    e->key = fast_key(va, user);
    e->pa = page;
    e->host = host;
    e->free_ = free_;
}

static void fast_forget(ArmFastPage *t, u32 va)
{
    ArmFastPage *e = fast_entry(t, va);
    if ((e->key & ~1u) == (va & ~0x3FFu)) {
        e->gen = 0;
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

void arm_fast_drop(ArmCpu *c, int fetch, u32 mva, u32 mask)
{
    u32 pages = (~mask >> 10) + 1u, n;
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
    int cyc = 0, cached;
    ArmFastPage *e;
    if ((c->cp15.control & CR_A) && (va & (u32)(size - 1))) {
        data_fault(c, va, 0x1);
        return 0;
    }
    e = fast_entry(c->fast_read, va);
    if (e->gen == c->bus->gen && e->key == fast_key(va, user)) {
        pa = (e->pa | (va & 0x3FFu)) & ~(u32)(size - 1);
        if (e->host) {
            ng_bus_charge(c->bus, pa, e->cost_n, e->cost_s, e->free_ ? NULL : &c->insn_cycles);
            return rd_host(e->host + (pa & 0x3FFu), size);
        }
        cached = e->free_;
    } else {
        c->miss_read++;
        fsr = cp15_translate(c, va, 0, user, &pa, &cb);
        if (fsr) {
            data_fault(c, va, fsr);
            return 0;
        }
        /* Until the cache model lands, a cacheable access in an enabled
         * D-cache is treated as a hit (no memory cycles). See ACCURACY.md. */
        cached = (c->cp15.control & CR_C) && (c->cp15.control & CR_M) && (cb & 2);
        fast_fill(c, c->fast_read, va, user, pa, 0, cached);
        pa &= ~(u32)(size - 1);
    }
    v = ng_bus_read(c->bus, pa, size, cached ? NULL : &cyc);
    if (!bus_check(c)) {
        if (c->stop != ARM_STOP_BUS_FAULT) {
            data_fault(c, va, 0x8);
        }
        return 0;
    }
    c->insn_cycles += cyc;
    return v;
}

void arm_write(ArmCpu *c, u32 va, u32 value, int size, int user)
{
    u32 pa, fsr;
    u8 cb = 0;
    int cyc = 0, buffered;
    ArmFastPage *e;
    c->bus->effects++;
    if ((c->cp15.control & CR_A) && (va & (u32)(size - 1))) {
        data_fault(c, va, 0x1);
        return;
    }
    e = fast_entry(c->fast_write, va);
    if (e->gen == c->bus->gen && e->key == fast_key(va, user)) {
        pa = (e->pa | (va & 0x3FFu)) & ~(u32)(size - 1);
        if (e->host) {
            ng_bus_charge(c->bus, pa, e->cost_n, e->cost_s, e->free_ ? NULL : &c->insn_cycles);
            wr_host(e->host + (pa & 0x3FFu), value, size);
            return;
        }
        buffered = e->free_;
    } else {
        c->miss_write++;
        fsr = cp15_translate(c, va, 1, user, &pa, &cb);
        if (fsr) {
            data_fault(c, va, fsr);
            return;
        }
        /* Bufferable writes go to the write buffer and cost nothing at
         * issue until the write-buffer model lands. */
        buffered = (c->cp15.control & CR_M) && (cb & 1);
        fast_fill(c, c->fast_write, va, user, pa, 1, buffered);
        pa &= ~(u32)(size - 1);
    }
    ng_bus_write(c->bus, pa, value, size, buffered ? NULL : &cyc);
    if (!bus_check(c)) {
        if (c->stop != ARM_STOP_BUS_FAULT) {
            data_fault(c, va, 0x8);
        }
        return;
    }
    c->insn_cycles += cyc;
}

/* Returns 0 on a prefetch abort (IFSR set). */
static int fetch(ArmCpu *c, u32 va, int size, u32 *out)
{
    u32 pa, fsr;
    u8 cb = 0;
    int cyc = 0, cached, user = (c->cpsr & 0x1Fu) == ARM_MODE_USR;
    ArmFastPage *e = fast_entry(c->fast_fetch, va);
    if (e->gen == c->bus->gen && e->key == fast_key(va, user)) {
        pa = e->pa | (va & 0x3FFu);
        if (e->host) {
            ng_bus_charge(c->bus, pa, e->cost_n, e->cost_s, e->free_ ? NULL : &c->insn_cycles);
            *out = rd_host(e->host + (pa & 0x3FFu), size);
            return 1;
        }
        cached = e->free_;
    } else {
        c->miss_fetch++;
        fsr = cp15_translate(c, va, 2, user, &pa, &cb);
        if (fsr) {
            c->cp15.ifsr = fsr;
            return 0;
        }
        /* With the MMU off every fetch is cacheable when the I-cache is on. */
        cached = (c->cp15.control & CR_I) && (!(c->cp15.control & CR_M) || (cb & 2));
        fast_fill(c, c->fast_fetch, va, user, pa, 0, cached);
    }
    *out = ng_bus_read(c->bus, pa, size, cached ? NULL : &cyc);
    if (c->bus->fault) {
        c->bus->fault = 0;
        if (c->strict) {
            c->stop = ARM_STOP_BUS_FAULT;
            return -1;
        }
        c->cp15.ifsr = 0x8;
        return 0;
    }
    c->insn_cycles += cyc;
    return 1;
}

/* ---- lifecycle ---- */

void arm_init(ArmCpu *c, NgBus *bus)
{
    arm_decode_init();
    memset(c, 0, sizeof *c);
    c->bus = bus;
    c->strict = 1;
    bus->pc_for_log = &c->pc;
    arm_reset(c);
}

void arm_reset(ArmCpu *c)
{
    NgBus *bus = c->bus;
    int strict = c->strict, trace = c->trace;
    u64 trace_from = c->trace_from;
    u64 cycles = c->cycles;
    int (*rom_hle)(struct ArmCpu *, void *, u32) = c->rom_hle;
    void *rom_hle_ctx = c->rom_hle_ctx;
    u32 fw_hook_pc = c->fw_hook_pc, idle_pc = c->idle_pc;
    int (*fw_hook)(struct ArmCpu *, void *) = c->fw_hook;
    void *fw_hook_ctx = c->fw_hook_ctx;
    u32 bp[ARM_MAX_BP];
    int nbp = c->nbp, dbg = c->dbg, app_wait = c->dbg_app_wait;
    memcpy(bp, c->bp, sizeof bp);
    memset(c, 0, sizeof *c);
    memcpy(c->bp, bp, sizeof bp);
    c->nbp = nbp;
    c->dbg = dbg;
    c->dbg_app_wait = app_wait;
    c->bus = bus;
    c->strict = strict;
    c->trace = trace;
    c->trace_from = trace_from;
    c->cycles = cycles;
    c->rom_hle = rom_hle;
    c->rom_hle_ctx = rom_hle_ctx;
    c->fw_hook_pc = fw_hook_pc;
    c->fw_hook = fw_hook;
    c->fw_hook_ctx = fw_hook_ctx;
    c->idle_pc = idle_pc;
    c->lfsr = 0xACE1u;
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
        c->cycles += skip;
        c->idle_skipped += skip;
        c->idle.cycles = c->cycles;
        return;
    }
    memcpy(&c->idle.st, &now, sizeof now);
    c->idle.cycles = c->cycles;
    c->idle.valid = 1;
}

ArmStop arm_run(ArmCpu *c, u64 budget)
{
    u64 end = c->cycles + budget;
    c->stop = ARM_STOP_NONE;
    c->idle.valid = 0;
    while (c->cycles < end) {
        u32 insn = 0;
        int f, thumb;

        /* Interrupt lines and wait-for-interrupt, which are rarely set,
         * share one test. */
        if (c->wfi | c->irq_line | c->fiq_line) {
            if (c->wfi) {
                /* nIRQ/nFIQ wake the core regardless of the CPSR masks. */
                if (c->irq_line || c->fiq_line) {
                    c->wfi = 0;
                } else {
                    c->cycles = end;
                    break;
                }
            }
            c->pc = c->next_pc;
            c->insn_cycles = 0;
            c->branched = 0;
            c->abort = 0;
            if (c->fiq_line && !(c->cpsr & PSR_F)) {
                enter_exception(c, 0x1C, ARM_MODE_FIQ, c->next_pc + 4u, 1);
                c->cycles += (u64)c->insn_cycles;
                continue;
            }
            if (c->irq_line && !(c->cpsr & PSR_I)) {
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

        if (c->dbg | c->dbg_step) {
            int hit = 0, i;
            if (c->dbg_step == 2) {
                c->dbg_step = 0;
                hit = 1;
            } else if (c->dbg_step == 1) {
                c->dbg_step = 2;
            } else if (!c->dbg_app_context ||
                       (c->cp15.ttb == c->dbg_app_ttb && c->cp15.fcse_pid == c->dbg_app_pid)) {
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

        /* The two PCs with something to do before their instruction. */
        if ((c->pc == c->idle_pc) | (c->pc == c->fw_hook_pc)) {
            if (c->pc == c->idle_pc && c->idle_pc && !c->trace) {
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
            ArmFastPage *e = fast_entry(c->fast_fetch, va);
            if (e->host && e->gen == c->bus->gen &&
                e->key == fast_key(va, (c->cpsr & 0x1Fu) == ARM_MODE_USR)) {
                u32 pa = e->pa | (va & 0x3FFu);
                ng_bus_charge(c->bus, pa, e->cost_n, e->cost_s, e->free_ ? NULL : &c->insn_cycles);
                insn = rd_host(e->host + (pa & 0x3FFu), thumb ? 2 : 4);
                f = 1;
            } else {
                /* On-chip ROM: emulate the routine instead of fetching
                 * (asic.c). */
                if (c->rom_hle && (c->pc & ~0xFFFu) == 0x58000000u) {
                    u32 off = c->pc & 0xFFFu;
                    c->bus->effects++;
                    if (off >= 0xCF4u && off <= 0xF38u &&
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
            static const u32 marker[] = {0xE1A09009u, 0xE1A0A00Au, 0xE1A0B00Bu, 0xE12FFF1Eu};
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
    ng_log(NG_LOG_INFO, "pc=%08X cpsr=%08X spsr=%08X cycles=%llu",
           c->pc, c->cpsr, c->spsr, (unsigned long long)c->cycles);
    ng_log(NG_LOG_INFO, "cp15: ctrl=%08X ttb=%08X dacr=%08X dfsr=%08X ifsr=%08X far=%08X pid=%08X",
           c->cp15.control, c->cp15.ttb, c->cp15.dacr, c->cp15.dfsr,
           c->cp15.ifsr, c->cp15.far, c->cp15.fcse_pid);
}

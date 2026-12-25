/* ngage-emu: ARM920T system control coprocessor (CP15) and MMU.
 *
 * Source: ARM920T Technical Reference Manual (ARM DDI 0151), chapters 2
 * (programmer's model) and 3 (MMU), and the ARMv4 MMU architecture.
 *
 * The TLBs are modelled as real caches of translations: 64-entry fully
 * associative I and D TLBs with lockdown and the victim counter measured on
 * a real N-Gage (tlb_victim_now).
 * A guest that edits page tables without invalidating the TLB therefore
 * sees stale translations, exactly as on hardware. */
#include "arm920t.h"
#include "log.h"
#include "timing.h"

#include <string.h>

/* Both read on a real N-Gage (NEM-4) with device/ngpeek [DEV]. The core is
 * not an ARM920T but TI's ARM915T (implementer 0x54 'T', part 0x915, r2):
 * a 16 KB instruction cache and an 8 KB data cache, both 2-way with
 * 16-byte lines (arm920t.c models them for timing). The rest of this file
 * follows the ARM920T manual. */
#define ARM920T_ID         0x54029152u
#define ARM920T_CACHE_TYPE 0x05109149u
#define CR_SBO             0x00000078u /* bits 6:3 read as one */

static void tlb_drop(ArmTlb *t, int i)
{
    t->e[i].valid = 0;
    t->mva[i] = 1;
    t->mask[i] = 0;
}

void cp15_reset(ArmCpu *c)
{
    int i;
    memset(&c->cp15, 0, sizeof c->cp15);
    if (c->bus) {
        ng_bus_changed(c->bus);
    }
    /* VINITHI is assumed low: the N-Gage ROM starts with its vectors at
     * physical address 0. */
    c->cp15.control = CR_SBO;
    for (i = 0; i < ARM_TLB_ENTRIES; i++) {
        tlb_drop(&c->cp15.itlb, i);
        tlb_drop(&c->cp15.dtlb, i);
    }
}

u32 cp15_mva(const ArmCpu *c, u32 va)
{
    /* Fast Context Switch Extension: addresses in the bottom 32 MB are
     * relocated by the process ID. */
    return (va < 0x02000000u) ? (va | c->cp15.fcse_pid) : va;
}

/* ---- TLB ---- */

static void tlb_set_victim(ArmTlb *t, u32 victim)
{
    t->lockdown = (t->lockdown & ~(63u << 20)) | (victim << 20);
    t->counting = 0;
    t->count_from = 0;
}

static void tlb_invalidate_all(ArmTlb *t)
{
    int i;
    for (i = 0; i < ARM_TLB_ENTRIES; i++) {
        if (!t->e[i].preserve) {
            tlb_drop(t, i);
        }
    }
    tlb_set_victim(t, t->lockdown >> 26);
}

static void tlb_invalidate_mva(ArmTlb *t, u32 mva)
{
    int i;
    for (i = 0; i < ARM_TLB_ENTRIES; i++) {
        ArmTlbEntry *e = &t->e[i];
        if (e->valid && ((mva & e->mask) == e->mva)) {
            tlb_drop(t, i);
        }
    }
}

static ArmTlbEntry *tlb_lookup(ArmTlb *t, u32 mva)
{
    u32 i, found = ARM_TLB_ENTRIES;
    for (i = ARM_TLB_ENTRIES; i-- > 0;) { /* no early way out: the compiler makes vectors of it */
        found = (mva & t->mask[i]) == t->mva[i] ? i : found;
    }
    return found < ARM_TLB_ENTRIES ? &t->e[found] : NULL;
}

/* Which entry the next miss replaces [DEV] (device/ngbench, cpu13.txt and
 * cpu14.txt; both TLBs alike). A flush of the whole TLB sets the victim to
 * the base, a write of the lockdown register sets it as written, and each
 * miss moves it on by one. Once a miss has taken the last entry, the victim
 * no longer waits for misses: it counts CPU cycles, from the base to the
 * last entry and round again, and a miss takes whatever entry it finds
 * there. The next flush or write of the register ends that. */
#define TLB_COUNT_LEAD 2u /* [DEV] cycles it is ahead of the end of the miss */

static inline u64 tlb_now(const ArmCpu *c) { return c->cycles + (u64)c->insn_cycles; }

static u32 tlb_victim_now(const ArmCpu *c, const ArmTlb *t)
{
    u32 base = (t->lockdown >> 26) & 63u;
    if (!t->counting) {
        return (t->lockdown >> 20) & 63u;
    }
    return base + (u32)((tlb_now(c) - t->count_from) % (ARM_TLB_ENTRIES - base));
}

static ArmTlbEntry *tlb_victim(ArmCpu *c, ArmTlb *t)
{
    u32 victim = tlb_victim_now(c, t);
    if (!t->counting) {
        if (victim < ARM_TLB_ENTRIES - 1u) {
            tlb_set_victim(t, victim + 1u);
        } else {
            t->counting = 1;
            t->count_from = tlb_now(c) - TLB_COUNT_LEAD;
        }
    }
    return &t->e[victim];
}

static u32 tlb_lockdown_read(ArmCpu *c, const ArmTlb *t)
{
    if (t->counting) {
        c->bus->effects++; /* the value depends on the time: no idle loop */
    }
    return (t->lockdown & ~(63u << 20)) | (tlb_victim_now(c, t) << 20);
}

/* ---- translation ---- */

static int ap_allows(u32 ctrl, int ap, int user, int write)
{
    switch (ap) {
    case 0:
    {
        int s = (ctrl & CR_S) != 0, r = (ctrl & CR_R) != 0;
        if (s && !r) {
            return !user && !write;
        }
        if (!s && r) {
            return !write;
        }
        return 0; /* S=R=1 is UNPREDICTABLE; treat as no access */
    }
    case 1:
        return !user;
    case 2:
        return !user || !write;
    default:
        return 1;
    }
}

static u32 walk_read(ArmCpu *c, u32 pa, int *ok)
{
    u32 v;
    arm_walk_cost(c, pa); /* uncached [TRM] */
    v = ng_bus_read(c->bus, pa, 4, NULL);
    if (c->bus->fault) {
        c->bus->fault = 0;
        if (c->strict) {
            c->stop = ARM_STOP_BUS_FAULT;
        }
        *ok = 0;
    } else {
        *ok = 1;
    }
    return v;
}

/* Fills e from the page tables. Returns 0 or a fault status. */
static u32 walk(ArmCpu *c, u32 mva, ArmTlbEntry *e)
{
    int ok;
    u32 l1, l2, dom, l2addr;
    u32 l1addr = (c->cp15.ttb & 0xFFFFC000u) | ((mva >> 18) & 0x3FFCu);
    l1 = walk_read(c, l1addr, &ok);
    if (!ok) {
        return 0xC; /* external abort on 1st-level walk */
    }
    dom = (l1 >> 5) & 15u;
    memset(e, 0, sizeof *e);
    e->domain = (u8)dom;
    switch (l1 & 3u) {
    case 0:
        return 0x5; /* section translation fault */
    case 2:         /* section, 1 MB */
        e->mva = mva & 0xFFF00000u;
        e->mask = 0xFFF00000u;
        e->pa = l1 & 0xFFF00000u;
        e->cb = (u8)((l1 >> 2) & 3u);
        e->ap[0] = e->ap[1] = e->ap[2] = e->ap[3] = (u8)((l1 >> 10) & 3u);
        e->sub_shift = 0;
        e->valid = 1;
        return 0;
    case 1: /* coarse page table */
        l2addr = (l1 & 0xFFFFFC00u) | ((mva >> 10) & 0x3FCu);
        break;
    default: /* fine page table */
        l2addr = (l1 & 0xFFFFF000u) | ((mva >> 8) & 0xFFCu);
        break;
    }
    l2 = walk_read(c, l2addr, &ok);
    c->insn_cycles += T_WALK_PAGE;
    if (!ok) {
        return 0xE | (dom << 4); /* external abort on 2nd-level walk */
    }
    switch (l2 & 3u) {
    case 0:
        return 0x7 | (dom << 4); /* page translation fault */
    case 1:                      /* large page, 64 KB */
        e->mva = mva & 0xFFFF0000u;
        e->mask = 0xFFFF0000u;
        e->pa = l2 & 0xFFFF0000u;
        e->sub_shift = 14;
        break;
    case 2: /* small page, 4 KB */
        e->mva = mva & 0xFFFFF000u;
        e->mask = 0xFFFFF000u;
        e->pa = l2 & 0xFFFFF000u;
        e->sub_shift = 10;
        break;
    default: /* tiny page, 1 KB */
        if ((l1 & 3u) == 1u) {
            /* Tiny page descriptor in a coarse table: not defined. */
            ng_log(NG_LOG_WARN, "mmu: tiny descriptor in coarse table, mva %08X", mva);
            return 0x7 | (dom << 4);
        }
        e->mva = mva & 0xFFFFFC00u;
        e->mask = 0xFFFFFC00u;
        e->pa = l2 & 0xFFFFFC00u;
        e->cb = (u8)((l2 >> 2) & 3u);
        e->ap[0] = e->ap[1] = e->ap[2] = e->ap[3] = (u8)((l2 >> 4) & 3u);
        e->sub_shift = 0;
        e->valid = 1;
        return 0;
    }
    e->cb = (u8)((l2 >> 2) & 3u);
    e->ap[0] = (u8)((l2 >> 4) & 3u);
    e->ap[1] = (u8)((l2 >> 6) & 3u);
    e->ap[2] = (u8)((l2 >> 8) & 3u);
    e->ap[3] = (u8)((l2 >> 10) & 3u);
    e->valid = 1;
    return 0;
}

u32 cp15_translate(ArmCpu *c, u32 va, int access, int user, u32 *pa, u8 *cb)
{
    ArmTlb *tlb = (access == 2) ? &c->cp15.itlb : &c->cp15.dtlb;
    ArmTlbEntry *e, tmp;
    u32 mva = cp15_mva(c, va), fsr, dmode;
    int section, ap;

    if (!(c->cp15.control & CR_M)) {
        *pa = mva;
        *cb = 0;
        return 0;
    }
    e = tlb_lookup(tlb, mva);
    if (!e) {
        fsr = walk(c, mva, &tmp);
        if (fsr) {
            return fsr;
        }
        /* An entry is replaced: the fast paths forget the pages that the
         * old one or the new one covers (arm920t.c), and the idle skip
         * sees that the TLB changed. */
        e = tlb_victim(c, tlb);
        if (e->valid) {
            arm_fast_drop(c, access == 2, e->mva, e->mask);
        }
        arm_fast_drop(c, access == 2, tmp.mva, tmp.mask);
        c->bus->effects++;
        *e = tmp;
        e->preserve = (u8)(tlb->lockdown & 1u);
        tlb->mva[e - tlb->e] = e->mva;
        tlb->mask[e - tlb->e] = e->mask;
    }
    section = (e->mask == 0xFFF00000u);
    dmode = (c->cp15.dacr >> (e->domain * 2u)) & 3u;
    if (dmode == 0 || dmode == 2) {
        /* 10 is reserved; the ARM920T treats it as no access. */
        return (section ? 0x9u : 0xBu) | ((u32)e->domain << 4);
    }
    if (dmode == 1) {
        ap = e->ap[e->sub_shift ? ((mva >> e->sub_shift) & 3u) : 0u];
        if (!ap_allows(c->cp15.control, ap, user, access == 1)) {
            return (section ? 0xDu : 0xFu) | ((u32)e->domain << 4);
        }
    }
    /* What the fast paths may now remember depends on this domain's
     * access bits (cp15_mcr, c3). */
    c->cp15.fast_domains |= 1u << e->domain;
    *pa = e->pa | (mva & ~e->mask);
    *cb = e->cb;
    return 0;
}

u32 cp15_itlb_mask(ArmCpu *c, u32 va)
{
    const ArmTlbEntry *e = (c->cp15.control & CR_M) ? tlb_lookup(&c->cp15.itlb, cp15_mva(c, va)) : NULL;
    if (!e) {
        return 0;
    }
    return !e->sub_shift || (e->ap[0] == e->ap[1] && e->ap[0] == e->ap[2] && e->ap[0] == e->ap[3]) ? e->mask : ~0x3FFu;
}

/* Makes the fast paths forget the pages of these domains (a bit each). What
 * they remember while the MMU is on is always in a TLB as well. */
static void drop_domains(ArmCpu *c, const ArmTlb *tlb, int fetch, u32 domains)
{
    int n;
    for (n = 0; n < ARM_TLB_ENTRIES; n++) {
        const ArmTlbEntry *e = &tlb->e[n];
        if (e->valid && ((domains >> e->domain) & 1u)) {
            arm_fast_drop(c, fetch, e->mva, e->mask);
        }
    }
}

/* va to physical address the way a debugger sees it: no permission check,
 * no TLB fill, no cost, no fault. Returns 0 if va is not mapped. */
static int peek_pa(ArmCpu *c, u32 va, u32 *out_pa)
{
    u32 mva = cp15_mva(c, va), pa, l1, l2;
    ArmTlbEntry *e;
    if (!(c->cp15.control & CR_M)) {
        pa = mva;
    } else if ((e = tlb_lookup(&c->cp15.dtlb, mva)) != NULL) {
        pa = e->pa | (mva & ~e->mask);
    } else {
        /* The tables walked by peeking: no TLB fill, no cost. */
        if (!ng_bus_peek(c->bus, (c->cp15.ttb & 0xFFFFC000u) | ((mva >> 18) & 0x3FFCu), 4, &l1)) {
            return 0;
        }
        switch (l1 & 3u) {
        case 2:
            pa = (l1 & 0xFFF00000u) | (mva & 0x000FFFFFu);
            break;
        case 1:
        case 3:
            if (!ng_bus_peek(c->bus,
                             (l1 & 3u) == 1u ? (l1 & 0xFFFFFC00u) | ((mva >> 10) & 0x3FCu)
                                             : (l1 & 0xFFFFF000u) | ((mva >> 8) & 0xFFCu),
                             4, &l2)) {
                return 0;
            }
            switch (l2 & 3u) {
            case 1:
                pa = (l2 & 0xFFFF0000u) | (mva & 0xFFFFu);
                break;
            case 2:
                pa = (l2 & 0xFFFFF000u) | (mva & 0xFFFu);
                break;
            case 3:
                pa = (l2 & 0xFFFFFC00u) | (mva & 0x3FFu);
                break;
            default:
                return 0;
            }
            break;
        default:
            return 0;
        }
    }
    *out_pa = pa;
    return 1;
}

int arm_peek(ArmCpu *c, u32 va, int size, u32 *out)
{
    u32 pa, mva = cp15_mva(c, va), v = 0;
    const u8 *line = arm_dcache_peek(c, mva);
    int i;
    if (!peek_pa(c, va, &pa)) {
        return 0;
    }
    if (!line || (mva & 15u) + (u32)size > 16u) {
        return ng_bus_peek(c->bus, pa, size, out);
    }
    for (i = 0; i < size; i++) {
        v |= (u32)line[i] << (8 * i);
    }
    *out = v;
    return 1;
}

int arm_poke(ArmCpu *c, u32 va, u32 value, int size)
{
    u32 pa, avail = 0;
    const NgRegion *r;
    int i;
    u8 *p, *line;
    if (!peek_pa(c, va, &pa)) {
        return 0;
    }
    p = ng_bus_direct_write(c->bus, pa, &avail, &r);
    if (!p || avail < (u32)size) {
        return 0;
    }
    for (i = 0; i < size; i++) {
        p[i] = (u8)(value >> (8 * i));
        line = arm_dcache_peek(c, cp15_mva(c, va) + (u32)i);
        if (line) {
            *line = p[i];
        }
    }
    arm_icache_drop(c, cp15_mva(c, va));
    return 1;
}

/* ---- register access ---- */

int cp15_mrc(ArmCpu *c, int opc1, int crn, int crm, int opc2, u32 *out)
{
    ArmCp15 *p = &c->cp15;
    if (opc1 != 0) {
        return 0;
    }
    switch (crn) {
    case 0:
        *out = (opc2 == 1) ? ARM920T_CACHE_TYPE : ARM920T_ID;
        return 1;
    case 1:
        *out = p->control;
        return 1;
    case 2:
        *out = p->ttb;
        return 1;
    case 3:
        *out = p->dacr;
        return 1;
    case 5:
        *out = (opc2 == 1) ? p->ifsr : p->dfsr;
        return 1;
    case 6:
        *out = p->far;
        return 1;
    case 9:
        *out = (opc2 == 1) ? p->icache_lock : p->dcache_lock;
        return 1;
    case 10:
        *out = tlb_lockdown_read(c, (opc2 == 1) ? &p->itlb : &p->dtlb);
        return 1;
    case 13:
        *out = p->fcse_pid;
        return 1;
    case 15:
        *out = p->c15_test;
        return 1;
    default:
        ng_log(NG_LOG_WARN, "cp15: MRC c%d,c%d,%d unmodelled (pc %08X)", crn, crm, opc2, c->pc);
        *out = 0;
        return 1;
    }
}

int cp15_mcr(ArmCpu *c, int opc1, int crn, int crm, int opc2, u32 v)
{
    ArmCp15 *p = &c->cp15;
    if (opc1 != 0) {
        return 0;
    }
    /* Control, TTB, domains, TLB operations and the process ID may
     * change a translation the fast paths remember: those move NgBus.gen
     * when they change something (domains: see c3). Fault status, cache and write-buffer
     * maintenance, lockdown (which only picks the next TLB victim) and the
     * test register do not. */
    switch (crn) {
    case 1:
        if ((v ^ p->control) & CR_B) {
            ng_log(NG_LOG_ERROR, "cp15: big-endian mode requested (pc %08X)", c->pc);
            c->stop = ARM_STOP_UNSUPPORTED;
        }
        if (((v & 0xC0007387u) | CR_SBO) != p->control) {
            ng_bus_changed(c->bus);
        }
        p->control = (v & 0xC0007387u) | CR_SBO;
        return 1;
    case 2:
        if ((v & 0xFFFFC000u) != p->ttb) {
            ng_bus_changed(c->bus);
        }
        p->ttb = v & 0xFFFFC000u;
        return 1;
    case 3:
    {
        /* Translations depend on the domains' access bits only through
         * the permission check, so only a change to a domain that a
         * remembered translation went through matters. Symbian changes
         * the register on every switch between kernel and user data. */
        u32 changed = v ^ p->dacr, n, doms = 0;
        for (n = 0; n < 16; n++) {
            if ((changed >> (n * 2u)) & 3u) {
                doms |= 1u << n;
            }
        }
        if (doms & p->fast_domains) {
            drop_domains(c, &p->dtlb, 0, doms);
            drop_domains(c, &p->itlb, 1, doms);
            c->bus->effects++;
            p->fast_domains &= ~doms;
        }
        p->dacr = v;
        return 1;
    }
    case 5:
        if (opc2 == 1) {
            p->ifsr = v;
        } else {
            p->dfsr = v;
        }
        return 1;
    case 6:
        p->far = v;
        return 1;
    case 7:
        if (crm == 0 && opc2 == 4) {
            c->wfi = 1;
            return 1;
        } /* wait for interrupt */
        /* Cache and write-buffer operations: these change timing, and
         * the I-cache's which instructions run, the D-cache's what memory
         * and loads hold (arm920t.c). */
        {
            int cyc = arm_cache_op(c, crm, opc2, v);
            if (cyc < 0) {
                ng_log(NG_LOG_WARN, "cp15: MCR c7,c%d,%d = %08X unmodelled (pc %08X)", crm, opc2, v, c->pc);
                return 1;
            }
            c->insn_cycles += cyc - T_MCR;
        }
        return 1;
    case 8:
        ng_bus_changed(c->bus);
        /* [DEV] TLB operations take 5 cycles; invalidating a whole TLB
         * measures 49 with the walk the next fetch then needs. */
        switch ((crm << 4) | opc2) {
        case 0x70:
            tlb_invalidate_all(&p->itlb);
            tlb_invalidate_all(&p->dtlb);
            return 1;
        case 0x50:
            tlb_invalidate_all(&p->itlb);
            return 1;
        case 0x51:
            tlb_invalidate_mva(&p->itlb, v);
            return 1;
        case 0x60:
            tlb_invalidate_all(&p->dtlb);
            return 1;
        case 0x61:
            tlb_invalidate_mva(&p->dtlb, v);
            return 1;
        default:
            break;
        }
        break;
    case 9:
        if (opc2 == 1) {
            p->icache_lock = v;
        } else {
            p->dcache_lock = v;
        }
        return 1;
    case 10:
    {
        ArmTlb *t = (opc2 == 1) ? &p->itlb : &p->dtlb;
        t->lockdown = v & 0xFFF00001u;
        tlb_set_victim(t, (v >> 20) & 63u);
        return 1;
    }
    case 13:
        if ((v & 0xFE000000u) != p->fcse_pid) {
            ng_bus_changed(c->bus);
        }
        p->fcse_pid = v & 0xFE000000u;
        return 1;
    case 15:
        p->c15_test = v;
        return 1;
    default:
        break;
    }
    ng_bus_changed(c->bus);
    ng_log(NG_LOG_WARN, "cp15: MCR c%d,c%d,%d = %08X unmodelled (pc %08X)", crn, crm, opc2, v, c->pc);
    return 1;
}

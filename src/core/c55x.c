#include "c55x.h"
#include "c55x_int.h"
#include "log.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- the opcode table [ISA Table 6-1] ---- */

/* Opcode, 3 bytes of extension, a qualifier and the byte after it. */
#define INSN_BYTES 12

typedef struct C55xOp
{
    int bytes;       /* opcode length, without operand extension */
    u64 val, mask;   /* bits in byte-stream order, left-aligned in 48 bits */
    int smem;        /* bit offset of an AAAAAAAI field, or -1 */
    int par;         /* bit offset of the parallel-enable bit E, or -1 */
    const char *syn; /* mnemonic syntax */
    const char *bits;
} C55xOp;

static const C55xOp ops[] = {
#include "c55x_ops.h"
};
#define NOPS ((int)(sizeof ops / sizeof ops[0]))

typedef struct Insn Insn;
typedef int (*Handler)(C55x *c, Insn *in);

/* One decoded instruction. */
struct Insn
{
    const C55xOp *op;
    Handler fn;
    u32 pc;           /* its byte address */
    u32 next;         /* the address after it, or after the pair it is in */
    u32 ext;          /* the Smem operand's extension (k16, K16 or k23) */
    s16 smem;         /* the AAAAAAAI byte, or -1 */
    u8 len;           /* opcode + extension + qualifier bytes */
    u8 mmap;          /* mmap() qualifier */
    u8 port;          /* readport()/writeport() qualifier */
    u8 b[INSN_BYTES]; /* bytes from pc on */
};

/* What runs in one step: an instruction or a parallel pair. */
typedef struct Slot
{
    u32 pc;  /* its byte address, C55X_NO_PC for none */
    u32 end; /* the address after it */
    u8 pair; /* PAIR_* */
    Insn a, b;
} Slot;

enum
{
    PAIR_NONE = 0,
    PAIR_BOTH, /* b runs in parallel with a */
    PAIR_XCC   /* b is an XCC (9Eh) that controls a */
};

/* The decode cache, by the address of the step. The firmware's code is
 * 1.4 MB, what it runs at a time far smaller. */
#define SLOTS 8192u
/* Bytes before a word a step that includes it can start at: two
 * instructions and the byte looked at after each. */
#define SLOT_SPAN (2 * INSN_BYTES)

struct C55xFast
{
    Slot slot[SLOTS];
    u8 mark[C55X_RAM_WORDS];
    C55xIdle *idle;
};

/* ---- stopping ---- */

static int stop(C55x *c, C55xStop code, const char *fmt, ...)
{
    va_list ap;
    if (!c->stopped) {
        int n;
        c->stopped = (int)code;
        n = snprintf(c->why, sizeof c->why, "%06X: ", (unsigned)c->insn_pc);
        va_start(ap, fmt);
        vsnprintf(c->why + n, sizeof c->why - (size_t)n, fmt, ap);
        va_end(ap);
    }
    return 0;
}

static int unmodelled(C55x *c, Insn *in, const char *what)
{
    return stop(c, C55X_STOP_UNMODELLED, "%s not modelled (%s)", what, in->op ? in->op->syn : "?");
}

/* ---- registers ---- */

static s64 sx40(u64 v)
{
    return (s64)(v << 24) >> 24;
}

static int ac_base(int n)
{
    return n < 2 ? C55X_AC0L + 3 * n : C55X_AC2L + 4 * (n - 2);
}

u64 c55x_ac(const C55x *c, int n)
{
    int b = ac_base(n & 3);
    return ((u64)(c->mmr[b + 2] & 0xFF) << 32) | ((u64)c->mmr[b + 1] << 16) | c->mmr[b];
}

static void set_ac(C55x *c, int n, u64 v)
{
    int b = ac_base(n & 3);
    c->mmr[b] = (u16)v;
    c->mmr[b + 1] = (u16)(v >> 16);
    c->mmr[b + 2] = (u16)((v >> 32) & 0xFF);
}

u32 c55x_xar(const C55x *c, int n)
{
    return ((u32)c->arh[n & 7] << 16) | c->mmr[C55X_AR0 + (n & 7)];
}

#define ST0 (c->mmr[C55X_ST0])
#define ST1 (c->mmr[C55X_ST1])
#define ST2 (c->mmr[C55X_ST2])
#define ST3 (c->mmr[C55X_ST3])

/* The ACOVx flag of accumulator n [TRM 2.10.1.1]. */
static u16 acov_bit(int n)
{
    static const u16 bit[4] = { C55X_ST0_ACOV0, C55X_ST0_ACOV1, C55X_ST0_ACOV2, C55X_ST0_ACOV3 };
    return bit[n & 3];
}

/* The 23-bit registers of an XSSS/XDDD field [ISA Table 6-2]. */
static u32 get_x(C55x *c, int r)
{
    switch (r) {
    case 0:
    case 1:
    case 2:
    case 3:
        return (u32)(c55x_ac(c, r) & 0x7FFFFF);
    case 4:
        return ((u32)c->mmr[C55X_SPH] << 16) | c->mmr[C55X_SP];
    case 5:
        return ((u32)c->mmr[C55X_SPH] << 16) | c->mmr[C55X_SSP];
    case 6:
        return ((u32)c->mmr[C55X_DPH] << 16) | c->mmr[C55X_DP];
    case 7:
        return ((u32)c->mmr[C55X_CDPH] << 16) | c->mmr[C55X_CDP];
    default:
        return c55x_xar(c, r - 8);
    }
}

static void set_x(C55x *c, int r, u32 v)
{
    u16 hi = (u16)((v >> 16) & 0x7F), lo = (u16)v;
    switch (r) {
    case 0:
    case 1:
    case 2:
    case 3:
        set_ac(c, r, v & 0x7FFFFF); /* [HYP] zero extended */
        break;
    case 4:
        c->mmr[C55X_SPH] = hi;
        c->mmr[C55X_SP] = lo;
        break;
    case 5:
        c->mmr[C55X_SPH] = hi;
        c->mmr[C55X_SSP] = lo;
        break;
    case 6:
        c->mmr[C55X_DPH] = hi;
        c->mmr[C55X_DP] = lo;
        break;
    case 7:
        c->mmr[C55X_CDPH] = hi;
        c->mmr[C55X_CDP] = lo;
        break;
    default:
        c->arh[r - 8] = (u8)hi;
        c->mmr[C55X_AR0 + r - 8] = lo;
        break;
    }
}

/* The 16-bit registers of an FSSS/FDDD field: ACx (bits 15-0), Tx, ARx. */
static u16 get_r16(C55x *c, int r)
{
    if (r < 4) {
        return c->mmr[ac_base(r)];
    }
    return r < 8 ? c->mmr[C55X_T0 + r - 4] : c->mmr[C55X_AR0 + r - 8];
}

static void set_r16(C55x *c, int r, u16 v)
{
    if (r < 8) {
        c->mmr[C55X_T0 + r - 4] = v;
    } else {
        c->mmr[C55X_AR0 + r - 8] = v;
    }
}

/* ---- memory-mapped registers [TRM 2.2, Table 2-2] ---- */

/* The canonical address of an MMR address; *prot set for the protected
 * (TMS320C54x) aliases of ST0_55, ST1_55 and ST3_55. -1 if reserved. */
static int mmr_canon(u32 a, int *prot)
{
    *prot = 0;
    switch (a) {
    case 0x05:
    case 0x1F:
    case 0x2C:
    case 0x2D:
        return -1;
    case 0x06:
        *prot = 1;
        return C55X_ST0;
    case 0x07:
        *prot = 1;
        return C55X_ST1;
    case 0x1D:
        *prot = 1;
        return C55X_ST3;
    case 0x0E:
        return C55X_T0 + 3; /* T3 */
    case 0x18:
        return C55X_SP;
    case 0x1B:
        return C55X_RSA0L;
    case 0x1C:
        return C55X_REA0L;
    default:
        return a >= 0x50 ? -1 : (int)a;
    }
}

/* Bits of ST0_55, ST1_55, ST3_55 a write to the protected address leaves
 * alone and a read there sees as 0 [TRM Figure 2-16]. */
static u16 prot_mask(int r)
{
    return r == C55X_ST0 ? 0xE000 : r == C55X_ST1 ? 0x0420
                                                  : 0xF0A0;
}

static int mmr_read(C55x *c, u32 a, u16 *v)
{
    int prot, r = mmr_canon(a, &prot);
    if (r < 0) {
        return 0;
    }
    if (r == C55X_ST0) {
        /* ST0_55 bits 8-0 are DP[15:7] */
        *v = (u16)((c->mmr[r] & 0xFE00) | (c->mmr[C55X_DP] >> 7));
    } else {
        *v = c->mmr[r];
    }
    if (prot) {
        *v = (u16)(*v & ~prot_mask(r));
    }
    return 1;
}

static int mmr_write(C55x *c, u32 a, u16 v)
{
    int prot, r = mmr_canon(a, &prot);
    u16 keep = 0;
    if (r < 0) {
        return 0;
    }
    if (prot) {
        keep = prot_mask(r);
    }
    switch (r) {
    case C55X_ST0:
        c->mmr[C55X_DP] = (u16)((c->mmr[C55X_DP] & 0x7F) | ((v & 0x1FF) << 7));
        c->mmr[r] = (u16)((c->mmr[r] & keep) | (v & 0xFE00 & ~keep));
        return 1;
    case C55X_ST1:
        c->mmr[r] = (u16)((c->mmr[r] & keep) | (v & ~keep));
        return 1;
    case C55X_ST2: /* bits 14-13 read 11b, bit 9 reads 0 */
        c->mmr[r] = (u16)((v & 0x9DFF) | 0x6000);
        return 1;
    case C55X_ST3: /* bit 3 reads 0 */
        c->mmr[r] = (u16)((c->mmr[r] & keep) | (v & 0xFFF7 & ~keep));
        return 1;
    case C55X_BRC1: /* loading BRC1 loads BRS1 too [TRM 2.9.2] */
        c->mmr[C55X_BRC1] = c->mmr[C55X_BRS1] = v;
        return 1;
    case C55X_IFR0:
    case C55X_IFR1: /* write 1 to clear [TRM 2.8.2] */
        c->mmr[r] = (u16)(c->mmr[r] & ~v);
        return 1;
    case C55X_IER1:
    case C55X_DBIER1:
        c->mmr[r] = (u16)(v & 0x7FF);
        return 1;
    case C55X_AC0L + 2:
    case C55X_AC1L + 2:
    case C55X_AC2L + 2:
    case C55X_AC3L + 2:
    case C55X_XPC:
    case C55X_RSA0H:
    case C55X_REA0H:
    case C55X_RSA1H:
    case C55X_REA1H:
        c->mmr[r] = (u16)(v & 0xFF);
        return 1;
    case C55X_DPH:
    case C55X_SPH:
    case C55X_CDPH:
        c->mmr[r] = (u16)(v & 0x7F);
        return 1;
    case C55X_PDP:
        c->mmr[r] = (u16)(v & 0x1FF);
        return 1;
    default:
        c->mmr[r] = v;
        return 1;
    }
}

/* ---- memory ---- */

static int slow_read(C55x *c, u32 a, u16 *v)
{
    if (a < C55X_MMRS) {
        if (c->logging && (a == C55X_IFR0 || a == C55X_IFR1)) {
            c55x_idle_spoil(c); /* they change from outside */
        }
        return mmr_read(c, a, v);
    }
    if (c->logging) {
        c55x_idle_spoil(c);
    }
    if (c->ext_read) {
        return c->ext_read(c->io_ctx, a, v);
    }
    if (a >= C55X_FLASH_BYTE / 2 && (a - C55X_FLASH_BYTE / 2) * 2 + 1 < c->flash_size) {
        const u8 *p = c->flash + (a - C55X_FLASH_BYTE / 2) * 2;
        *v = (u16)((p[0] << 8) | p[1]);
        return 1;
    }
    return 0;
}

static u32 slot_index(u32 pc)
{
    return (pc ^ (pc >> 13)) & (SLOTS - 1);
}

/* Takes the steps that include the word at byte address a out of the
 * decode cache. */
static void forget_code(C55x *c, u32 a)
{
    u32 pc = a + 2, n = pc < SLOT_SPAN + 2 ? pc : SLOT_SPAN + 2;
    while (n--) {
        Slot *s = &c->fast->slot[slot_index(--pc)];
        if (s->pc == pc) {
            s->pc = C55X_NO_PC;
        }
    }
}

/* RAM word a is written while it has marks or a recording runs. */
static void marked_write(C55x *c, u32 a, u16 v)
{
    if (c->logging) {
        c55x_idle_write(c, a, v);
    }
    if ((c->mark[a] & (MARK_CODE | MARK_GUARD)) && c->ram[a] != v) {
        if (c->mark[a] & MARK_CODE) {
            forget_code(c, a * 2);
            c->mark[a] = (u8)(c->mark[a] & ~MARK_CODE);
        }
        c55x_idle_drop(c);
    }
    c->ram[a] = v;
}

static int slow_write(C55x *c, u32 a, u16 v)
{
    if (a < C55X_MMRS) {
        if (c->logging && (a == C55X_IFR0 || a == C55X_IFR1)) {
            c55x_idle_spoil(c);
        }
        return mmr_write(c, a, v);
    }
    if (c->logging) {
        c55x_idle_spoil(c);
    }
    return c->ext_write && c->ext_write(c->io_ctx, a, v);
}

static int is_ram(u32 a)
{
    return a - C55X_MMRS < C55X_RAM_WORDS - C55X_MMRS;
}

/* The core's own accesses; a is a 23-bit word address. */
static int mem_read(C55x *c, u32 a, u16 *v)
{
    if (is_ram(a)) {
        if (c->logging) {
            c55x_idle_read(c, a);
        }
        *v = c->ram[a];
        return 1;
    }
    return slow_read(c, a, v);
}

static int mem_write(C55x *c, u32 a, u16 v)
{
    if (is_ram(a)) {
        if (c->mark && (c->mark[a] || c->logging)) {
            marked_write(c, a, v);
        } else {
            c->ram[a] = v;
        }
        return 1;
    }
    return slow_write(c, a, v);
}

/* From outside: the DMA controller's accesses, or a look at memory. */
int c55x_read(C55x *c, u32 a, u16 *v)
{
    a &= 0x7FFFFF;
    if (c->idling && (!is_ram(a) || (c->mark[a] & MARK_OWN))) {
        c55x_settle(c);
    }
    return mem_read(c, a, v);
}

int c55x_write(C55x *c, u32 a, u16 v)
{
    a &= 0x7FFFFF;
    if (c->mark && (!is_ram(a) || (c->mark[a] && c->ram[a] != v))) {
        c55x_settle(c);
        if (is_ram(a) && (c->mark[a] & MARK_OWN)) {
            c55x_idle_drop(c); /* the loop is not alone with its words */
        }
    }
    return mem_write(c, a, v);
}

/* A program-space byte. */
static int pbyte(C55x *c, u32 a, u8 *v)
{
    a &= 0xFFFFFF;
    if (a < C55X_RAM_WORDS * 2) {
        u16 w = c->ram[a >> 1];
        *v = (u8)(a & 1 ? w : w >> 8);
        return 1;
    }
    if (a >= C55X_FLASH_BYTE && a - C55X_FLASH_BYTE < c->flash_size) {
        *v = c->flash[a - C55X_FLASH_BYTE];
        return 1;
    }
    return 0;
}

static int rd(C55x *c, u32 a, int io, u16 *v)
{
    if (io) {
        if (c->logging) {
            c55x_idle_spoil(c);
        }
        c->io_why[0] = 0;
        if (!c->io_read || !c->io_read(c->io_ctx, (u16)a, v)) {
            if (c->io_why[0]) {
                return stop(c, C55X_STOP_UNMODELLED, "I/O %s", c->io_why);
            }
            return stop(c, C55X_STOP_UNMODELLED, "I/O read of port %04X not modelled", (unsigned)a);
        }
        return 1;
    }
    c->io_why[0] = 0;
    if (!mem_read(c, a & 0x7FFFFF, v)) {
        if (c->io_why[0]) {
            return stop(c, C55X_STOP_UNMODELLED, "read of data word %06X: %s", (unsigned)a,
                        c->io_why);
        }
        return stop(c, C55X_STOP_BUS, "read of data word %06X outside the modelled memory",
                    (unsigned)a);
    }
    return 1;
}

static int wr(C55x *c, u32 a, int io, u16 v)
{
    if (io) {
        if (c->logging) {
            c55x_idle_spoil(c);
        }
        c->io_why[0] = 0;
        if (!c->io_write || !c->io_write(c->io_ctx, (u16)a, v)) {
            if (c->io_why[0]) {
                return stop(c, C55X_STOP_UNMODELLED, "I/O write of %04X: %s", (unsigned)v,
                            c->io_why);
            }
            return stop(c, C55X_STOP_UNMODELLED, "I/O write of %04X to port %04X not modelled",
                        (unsigned)v, (unsigned)a);
        }
        return 1;
    }
    c->io_why[0] = 0;
    if (!mem_write(c, a & 0x7FFFFF, v)) {
        if (c->io_why[0]) {
            return stop(c, C55X_STOP_UNMODELLED, "write of %04X to data word %06X: %s",
                        (unsigned)v, (unsigned)a, c->io_why);
        }
        return stop(c, C55X_STOP_BUS, "write of %04X to data word %06X outside the modelled memory",
                    (unsigned)v, (unsigned)a);
    }
    return 1;
}

/* Long words (Lmem) [TRM 3.3]: the most significant word at the given
 * address; the least significant one after it when that is even, before
 * it when odd. */
static int rd32(C55x *c, u32 a, int io, u32 *v)
{
    u16 hi, lo;
    if (!rd(c, a, io, &hi) || !rd(c, a & 1 ? a - 1 : a + 1, io, &lo)) {
        return 0;
    }
    *v = ((u32)hi << 16) | lo;
    return 1;
}

static int wr32(C55x *c, u32 a, int io, u32 v)
{
    return wr(c, a, io, (u16)(v >> 16)) && wr(c, a & 1 ? a - 1 : a + 1, io, (u16)v);
}

/* ---- the stacks [TRM 4] ---- */

static int push(C55x *c, int sys, u16 v)
{
    int r = sys ? C55X_SSP : C55X_SP;
    c->mmr[r]--;
    return wr(c, ((u32)c->mmr[C55X_SPH] << 16) | c->mmr[r], 0, v);
}

static int pop(C55x *c, int sys, u16 *v)
{
    int r = sys ? C55X_SSP : C55X_SP;
    if (!rd(c, ((u32)c->mmr[C55X_SPH] << 16) | c->mmr[r], 0, v)) {
        return 0;
    }
    c->mmr[r]++;
    return 1;
}

/* Fast-return call [TRM 4.4.1]: RETA and CFCT to the stacks, then the
 * return address to RETA. */
static int call(C55x *c, u32 ret, u32 target)
{
    if (!push(c, 1, (u16)(((u16)c->cfct << 8) | ((c->reta >> 16) & 0xFF))) ||
        !push(c, 0, (u16)c->reta)) {
        return 0;
    }
    c->reta = ret & 0xFFFFFF;
    /* [HYP] the loop context, as this model keeps it: the active block-repeat
     * levels; the called routine starts with none */
    c->cfct = (u8)(c->loops | (c->rpt_state == 2 ? 4 : 0));
    c->loops = 0;
    c->rpt_state = 0;
    ST1 = (u16)(ST1 & ~C55X_ST1_BRAF);
    c->pc = target & 0xFFFFFF;
    return 1;
}

static int ret(C55x *c)
{
    u16 lo, hi;
    c->pc = c->reta;
    c->loops = c->cfct & 3;
    c->rpt_state = (c->cfct & 4) ? 2 : 0;
    if (c->loops) {
        ST1 |= C55X_ST1_BRAF;
    } else {
        ST1 = (u16)(ST1 & ~C55X_ST1_BRAF);
    }
    if (!pop(c, 0, &lo) || !pop(c, 1, &hi)) {
        return 0;
    }
    c->reta = ((u32)(hi & 0xFF) << 16) | lo;
    c->cfct = (u8)(hi >> 8);
    return 1;
}

/* ---- interrupts [TRM 5, 4.4; ISA INTR, RETI] ---- */

/* Enter ISR k (0-31), returning to ret: ST2, ST0(15-9), ST1 and DBSTAT to
 * the stacks, then RETA and CFCT as a call does; INTM = 1, DBGM = 1,
 * EALLOW = 0. Bytes 1-3 of the vector at IVPD:k*8 (IVPH for 16-23) are the
 * ISR's address. */
static int isr_enter(C55x *c, int k, u32 ret)
{
    u32 v = ((u32)c->mmr[k >= 16 && k < 24 ? C55X_IVPH : C55X_IVPD] << 8) + (u32)k * 8;
    u8 b[3];
    int i;
    for (i = 0; i < 3; i++) {
        if (!pbyte(c, v + 1 + (u32)i, &b[i])) {
            return stop(c, C55X_STOP_BUS, "interrupt vector %d at %06X outside the modelled memory",
                        k, (unsigned)v);
        }
    }
    if (!push(c, 0, ST2) || !push(c, 1, (u16)(ST0 & 0xFE00)) || !push(c, 0, ST1) ||
        !push(c, 1, c->dbstat)) {
        return 0;
    }
    if (!call(c, ret, ((u32)b[0] << 16) | ((u32)b[1] << 8) | b[2])) {
        return 0;
    }
    ST1 |= C55X_ST1_INTM;
    ST2 = (u16)((ST2 | C55X_ST2_DBGM) & ~C55X_ST2_EALLOW);
    return 1;
}

/* Hardware interrupts [TRM 5.3]: IFR0 bits 2-15 are vectors 2-15, IFR1
 * bits 0-10 vectors 16-26; the highest priority of the enabled, flagged
 * ones is taken while INTM = 0, between instructions (pairs). [HYP] not
 * between XCC and what it controls, nor during a conditional repeat
 * (RPTCC) or before a repeat's first run. */
static const u8 hw_priority[27] = { 1, 2, 4, 6, 7, 8, 10, 11, 12, 14, 15, 16, 18, 19,
                                    22, 23, 5, 9, 13, 17, 20, 21, 24, 25, 3, 26, 27 };

void c55x_raise(C55x *c, int k)
{
    if (k >= 2 && k < 16) {
        c->mmr[C55X_IFR0] |= (u16)(1u << k);
    } else if (k >= 16 && k < 27) {
        c->mmr[C55X_IFR1] |= (u16)(1u << (k - 16));
    }
}

static int take_interrupt(C55x *c)
{
    u32 pend = ((u32)(c->mmr[C55X_IFR1] & c->mmr[C55X_IER1] & 0x7FF) << 16) |
               (u32)(c->mmr[C55X_IFR0] & c->mmr[C55X_IER0] & 0xFFFC);
    int k, best = -1;
    if (!pend || (ST1 & C55X_ST1_INTM) || c->skip || c->rpt_state == 1 ||
        (c->rpt_state == 2 && c->rpt_cond >= 0)) {
        return 1;
    }
    for (k = 2; k < 27; k++) {
        if ((pend >> k) & 1 && (best < 0 || hw_priority[k] < hw_priority[best])) {
            best = k;
        }
    }
    if (best < 16) {
        c->mmr[C55X_IFR0] = (u16)(c->mmr[C55X_IFR0] & ~(1u << best));
    } else {
        c->mmr[C55X_IFR1] = (u16)(c->mmr[C55X_IFR1] & ~(1u << (best - 16)));
    }
    return isr_enter(c, best, c->pc);
}

/* RETI: the reverse of isr_enter. */
static int reti(C55x *c)
{
    u16 st0, st1, st2;
    if (!ret(c) || !pop(c, 1, &c->dbstat) || !pop(c, 0, &st1) || !pop(c, 1, &st0) ||
        !pop(c, 0, &st2)) {
        return 0;
    }
    mmr_write(c, C55X_ST1, st1);
    mmr_write(c, C55X_ST0, (u16)((st0 & 0xFE00) | (ST0 & 0x01FF)));
    mmr_write(c, C55X_ST2, st2);
    return 1;
}

/* INTR k5 / TRAP k5: TRAP leaves INTM as it was [ISA TRAP] */
static int i_intr(C55x *c, Insn *in)
{
    int k = in->b[1] & 0x1F, trap = in->b[1] >> 7;
    u16 intm = ST1 & C55X_ST1_INTM;
    if (!isr_enter(c, k, c->pc)) {
        return 0;
    }
    if (trap) {
        ST1 = (u16)((ST1 & ~C55X_ST1_INTM) | intm);
    }
    return 1;
}

static int i_reti(C55x *c, Insn *in)
{
    (void)in;
    return reti(c);
}

/* ---- the D-unit ALU [TRM 2.10.2.9, 2.10.1.1-2] ---- */

/* acc = a + b (or a - b), 40-bit operands sign extended into s64, with
 * M40, SATD, CARRY and ACOVx. */
static void d_addsub(C55x *c, int acc, s64 a, s64 b, int sub)
{
    int m40 = (ST1 & C55X_ST1_M40) != 0;
    s64 r = sub ? a - b : a + b;
    u64 ua = (u64)a, ub = (u64)b;
    int carry, ovf;
    if (m40) {
        u64 m = 0xFFFFFFFFFFull;
        carry = sub ? (ua & m) >= (ub & m) : (((ua & m) + (ub & m)) >> 40) & 1;
        ovf = r != sx40((u64)r);
    } else {
        u64 m = 0xFFFFFFFFull;
        carry = sub ? (ua & m) >= (ub & m) : (int)((((ua & m) + (ub & m)) >> 32) & 1);
        ovf = r != (s64)(s32)r;
    }
    if (carry) {
        ST0 |= C55X_ST0_CARRY;
    } else {
        ST0 = (u16)(ST0 & ~C55X_ST0_CARRY);
    }
    if (ovf) {
        ST0 |= acov_bit(acc);
        if (ST1 & C55X_ST1_SATD) {
            if (m40) {
                r = r < 0 ? -(s64)0x8000000000ll : 0x7FFFFFFFFFll;
            } else {
                r = r < 0 ? -(s64)0x80000000ll : 0x7FFFFFFFll;
            }
        }
    }
    set_ac(c, acc, (u64)r & 0xFFFFFFFFFFull);
}

/* A 16-bit register as a D-unit operand: sign extended under SXMD [HYP]. */
static s64 d_ext16(C55x *c, u16 v)
{
    return (ST1 & C55X_ST1_SXMD) ? (s64)(s16)v : (s64)v;
}

/* An FSSS register as a D-unit operand. */
static s64 d_src(C55x *c, int r)
{
    return r < 4 ? sx40(c55x_ac(c, r)) : d_ext16(c, get_r16(c, r));
}

/* An accumulator compared with 0: bits 31-0 when M40 = 0, bits 39-0 when
 * M40 = 1 or C54CM = 1 [TRM 2.10.2.9]. */
static s64 ac_signed(C55x *c, int n)
{
    u64 v = c55x_ac(c, n);
    if (!(ST1 & (C55X_ST1_M40 | C55X_ST1_C54CM))) {
        return (s64)(s32)(u32)v;
    }
    return sx40(v);
}

/* ---- conditions [ISA Table 6-2, CCCCCCC] ---- */

static int cond(C55x *c, Insn *in, int cc, int *ok)
{
    int grp = cc >> 4, r = cc & 0xF;
    int tc1 = (ST0 & C55X_ST0_TC1) != 0, tc2 = (ST0 & C55X_ST0_TC2) != 0;
    *ok = 1;
    if (grp < 6) {
        s64 v = r < 4 ? ac_signed(c, r) : (s64)(s16)get_r16(c, r);
        switch (grp) {
        case 0:
            return v == 0;
        case 1:
            return v != 0;
        case 2:
            return v < 0;
        case 3:
            return v <= 0;
        case 4:
            return v > 0;
        default:
            return v >= 0;
        }
    }
    if (r < 4) { /* overflow(ACx) / !overflow(ACx): tested, then cleared */
        int set = (ST0 & acov_bit(r)) != 0;
        ST0 = (u16)(ST0 & ~acov_bit(r));
        return grp == 6 ? set : !set;
    }
    switch (cc) {
    case 0x64:
        return tc1;
    case 0x65:
        return tc2;
    case 0x66:
        return (ST0 & C55X_ST0_CARRY) != 0;
    case 0x68:
        return tc1 && tc2;
    case 0x69:
        return tc1 && !tc2;
    case 0x6A:
        return !tc1 && tc2;
    case 0x6B:
        return !tc1 && !tc2;
    case 0x74:
        return !tc1;
    case 0x75:
        return !tc2;
    case 0x76:
        return !(ST0 & C55X_ST0_CARRY);
    case 0x78:
        return tc1 || tc2;
    case 0x79:
        return tc1 || !tc2;
    case 0x7A:
        return !tc1 || tc2;
    case 0x7B:
        return !tc1 || !tc2;
    case 0x7C:
        return tc1 ^ tc2;
    case 0x7D:
        return tc1 ^ !tc2;
    case 0x7E:
        return !tc1 ^ tc2;
    case 0x7F:
        return !tc1 ^ !tc2;
    default:
        *ok = unmodelled(c, in, "a reserved condition");
        return 0;
    }
}

/* ---- Smem addressing [TRM 6, ISA Table 6-2] ---- */

static int ext_bytes(int s)
{
    if (!(s & 1)) {
        return 0;
    }
    switch (s) {
    case 0x11:
    case 0x51:
    case 0xD1:
    case 0xF1:
        return 2;
    case 0x31:
        return 3;
    default:
        return (s & 0x1F) == 0x0D || (s & 0x1F) == 0x0F ? 2 : 0;
    }
}

static u16 ar_step(u16 v, s32 d)
{
    return (u16)(v + d);
}

/* The address of the instruction's Smem (words = 1) or Lmem (words = 2)
 * operand, with the pointer modification done. */
static int smem_ea(C55x *c, Insn *in, int words, u32 *addr, int *io)
{
    int s = in->smem;
    *io = in->port;
    if (!(s & 1)) { /* direct: @dma [TRM 6.3] */
        u32 off = (u32)(s >> 1);
        if (in->mmap) {
            *addr = off;
        } else if (in->port) {
            *addr = ((u32)c->mmr[C55X_PDP] << 7) | off;
        } else if (ST1 & C55X_ST1_CPL) {
            *addr = ((u32)c->mmr[C55X_SPH] << 16) | (u16)(c->mmr[C55X_SP] + off);
        } else {
            *addr = ((u32)c->mmr[C55X_DPH] << 16) | (u16)(c->mmr[C55X_DP] + off);
        }
        return 1;
    }
    if (in->mmap) {
        return unmodelled(c, in, "mmap() with indirect addressing");
    }
    if ((s & 0x1F) == 0x11) { /* absolute and CDP modes */
        u16 *cdp = &c->mmr[C55X_CDP];
        u32 hi = (u32)c->mmr[C55X_CDPH] << 16;
        switch (s >> 5) {
        case 0:
            *addr = ((u32)c->mmr[C55X_DPH] << 16) | (in->ext & 0xFFFF);
            return 1;
        case 1:
            *addr = in->ext & 0x7FFFFF;
            return 1;
        case 2:
            *addr = in->ext & 0xFFFF;
            *io = 1;
            return 1;
        default:
            break;
        }
        if (ST2 & C55X_ST2_CDPLC) {
            return unmodelled(c, in, "circular addressing with CDP");
        }
        switch (s >> 5) {
        case 3:
            *addr = hi | *cdp;
            return 1;
        case 4:
            *addr = hi | *cdp;
            *cdp = ar_step(*cdp, words);
            return 1;
        case 5:
            *addr = hi | *cdp;
            *cdp = ar_step(*cdp, -words);
            return 1;
        case 6:
            *addr = hi | (u16)(*cdp + in->ext);
            return 1;
        default:
            *cdp = (u16)(*cdp + in->ext);
            *addr = hi | *cdp;
            return 1;
        }
    }
    {
        int n = s >> 5, arms = (ST2 & C55X_ST2_ARMS) != 0;
        int c54 = (ST1 & C55X_ST1_C54CM) != 0;
        u16 *ar = &c->mmr[C55X_AR0 + n];
        u16 t0 = c54 ? c->mmr[C55X_AR0] : c->mmr[C55X_T0];
        u16 t1 = c->mmr[C55X_T0 + 1];
        u32 hi = (u32)c->arh[n] << 16;
        if (ST2 & (1u << n)) {
            return unmodelled(c, in, "circular addressing");
        }
        if (in->port) {
            hi = 0; /* I/O addresses are 16-bit [HYP] */
        }
        switch (s & 0x1F) {
        case 0x01:
            *addr = hi | *ar;
            return 1;
        case 0x03:
            *addr = hi | *ar;
            *ar = ar_step(*ar, words);
            return 1;
        case 0x05:
            *addr = hi | *ar;
            *ar = ar_step(*ar, -words);
            return 1;
        case 0x07:
            *addr = hi | *ar;
            *ar = (u16)(*ar + t0);
            return 1;
        case 0x09:
            *addr = hi | *ar;
            *ar = (u16)(*ar - t0);
            return 1;
        case 0x0B:
            *addr = hi | (u16)(*ar + t0);
            return 1;
        case 0x0D:
            *addr = hi | (u16)(*ar + in->ext);
            return 1;
        case 0x0F:
            *ar = (u16)(*ar + in->ext);
            *addr = hi | *ar;
            return 1;
        default:
            break;
        }
        if (arms) { /* *ARn(short(#1..7)) */
            *addr = hi | (u16)(*ar + (((s & 0x1F) - 0x11) >> 1));
            return 1;
        }
        switch (s & 0x1F) {
        case 0x13:
            *addr = hi | *ar;
            *ar = (u16)(*ar + t1);
            return 1;
        case 0x15:
            *addr = hi | *ar;
            *ar = (u16)(*ar - t1);
            return 1;
        case 0x17:
            *addr = hi | (u16)(*ar + t1);
            return 1;
        case 0x19:
            *ar = ar_step(*ar, words);
            *addr = hi | *ar;
            return 1;
        case 0x1B:
            *ar = ar_step(*ar, -words);
            *addr = hi | *ar;
            return 1;
        default:
            return unmodelled(c, in, "bit-reversed addressing");
        }
    }
}

static int smem_rd(C55x *c, Insn *in, u16 *v)
{
    u32 a;
    int io;
    return smem_ea(c, in, 1, &a, &io) && rd(c, a, io, v);
}

static int smem_wr(C55x *c, Insn *in, u16 v)
{
    u32 a;
    int io;
    return smem_ea(c, in, 1, &a, &io) && wr(c, a, io, v);
}

/* ---- decoding ---- */

static int first[257];
static short by_first[4096];
static Handler handler_of[sizeof ops / sizeof ops[0]];

static int popcount64(u64 v)
{
    int n = 0;
    for (; v; v &= v - 1) {
        n++;
    }
    return n;
}

static void build_index(void);

static u64 word48(const u8 *b)
{
    return ((u64)b[0] << 40) | ((u64)b[1] << 32) | ((u64)b[2] << 24) | ((u64)b[3] << 16) |
           ((u64)b[4] << 8) | b[5];
}

static int i_unmodelled(C55x *c, Insn *in)
{
    return unmodelled(c, in, "this instruction");
}

static int decode(C55x *c, u32 pc, Insn *in)
{
    int i, k, nb;
    u64 w;
    memset(in, 0, sizeof *in);
    in->pc = pc;
    in->smem = -1;
    for (k = 0; k < INSN_BYTES; k++) {
        if (!pbyte(c, pc + (u32)k, &in->b[k])) {
            if (k == 0) {
                return stop(c, C55X_STOP_BUS, "fetch from %06X outside the modelled memory",
                            (unsigned)pc);
            }
            break; /* the rest reads 0; an instruction that needs it stops below */
        }
    }
    w = word48(in->b);
    for (i = first[in->b[0]]; i < first[in->b[0] + 1]; i++) {
        const C55xOp *op = &ops[by_first[i]];
        if ((w & op->mask) == op->val) {
            in->op = op;
            in->fn = handler_of[by_first[i]] ? handler_of[by_first[i]] : i_unmodelled;
            break;
        }
    }
    if (!in->op) {
        return stop(c, C55X_STOP_UNMODELLED, "undefined opcode %02X %02X %02X at %06X",
                    in->b[0], in->b[1], in->b[2], (unsigned)pc);
    }
    nb = in->op->bytes;
    in->len = (u8)nb;
    if (in->op->smem >= 0) {
        int e;
        in->smem = in->b[in->op->smem / 8];
        e = ext_bytes(in->smem);
        for (k = 0; k < e; k++) {
            in->ext = (in->ext << 8) | in->b[nb + k];
        }
        in->len = (u8)(in->len + e);
    }
    if (in->len < INSN_BYTES) {
        u8 q = in->b[in->len];
        if (q == 0x98) {
            in->mmap = 1;
            in->len++;
        } else if (q == 0x99 || q == 0x9A) {
            in->port = 1;
            in->len++;
        }
    }
    in->next = (pc + (u32)in->len) & 0xFFFFFF;
    return 1;
}

static int par_bit(const Insn *in)
{
    int p = in->op->par;
    return p >= 0 && ((in->b[p / 8] >> (7 - p % 8)) & 1);
}

/* ---- instructions ---- */

static u16 imm16(const Insn *in, int at)
{
    return (u16)((in->b[at] << 8) | in->b[at + 1]);
}

/* Relative branches are from the next instruction [IMG: 652 of 738 relative
 * branches in the image's first 32 KB of code land on an instruction start
 * that way, 239 if taken from the branch itself]. */
/* PC-relative targets count from the next instruction: after the pair
 * when the instruction is paired [IMG: the DSP's CALL L16 at 0x03FD39 and
 * RPTBLOCAL at 0x03FC74, both first in a pair, only work this way]. */
static u32 rel(const Insn *in, s32 off)
{
    return (in->next + (u32)off) & 0xFFFFFF;
}

static int i_nop(C55x *c, Insn *in)
{
    (void)c;
    (void)in;
    return 1;
}

/* BCLR/BSET k4, STx_55 */
static int i_bitst(C55x *c, Insn *in)
{
    static const u8 reg[4] = { C55X_ST0, C55X_ST1, C55X_ST2, C55X_ST3 };
    int r = reg[(in->b[1] >> 1) & 3], k = in->b[1] >> 4;
    u16 v;
    mmr_read(c, (u32)r, &v);
    if (in->b[1] & 1) {
        v |= (u16)(1u << k);
    } else {
        v = (u16)(v & ~(1u << k));
    }
    mmr_write(c, (u32)r, v);
    return 1;
}

/* MOV K8, Smem */
static int i_mov_k8_smem(C55x *c, Insn *in)
{
    return smem_wr(c, in, (u16)(s16)(s8)in->b[2]);
}

/* MOV K16, Smem */
static int i_mov_k16_smem(C55x *c, Insn *in)
{
    return smem_wr(c, in, imm16(in, 2));
}

/* AMAR Smem, XAdst */
static int i_amar_x(C55x *c, Insn *in)
{
    u32 a;
    int io;
    if (!smem_ea(c, in, 1, &a, &io)) {
        return 0;
    }
    set_x(c, in->b[2] >> 4, a);
    return 1;
}

/* MOV k16, DP / SSP / CDP / BSAxx / SP */
static int i_mov_k16_78(C55x *c, Insn *in)
{
    u16 k = imm16(in, 1);
    switch ((in->b[3] >> 1) & 0xF) {
    case 0:
        c->mmr[C55X_DP] = k;
        return 1;
    case 1:
        c->mmr[C55X_SSP] = k;
        return 1;
    case 2:
        c->mmr[C55X_CDP] = k;
        return 1;
    case 3:
        c->mmr[C55X_BSA01] = k;
        return 1;
    case 4:
        c->mmr[C55X_BSA01 + 1] = k;
        return 1;
    case 5:
        c->mmr[C55X_BSA01 + 2] = k;
        return 1;
    case 6:
        c->mmr[C55X_BSA01 + 3] = k;
        return 1;
    case 7:
        c->mmr[C55X_BSAC] = k;
        return 1;
    case 8:
        c->mmr[C55X_SP] = k;
        return 1;
    default:
        return unmodelled(c, in, "this form");
    }
}

/* MOV K16, dst */
static int i_mov_k16_dst(C55x *c, Insn *in)
{
    int d = in->b[3] >> 4;
    u16 k = imm16(in, 1);
    if (d < 4) {
        set_ac(c, d, (u64)(s64)(s16)k & 0xFFFFFFFFFFull);
    } else {
        set_r16(c, d, k);
    }
    return 1;
}

/* ADD/SUB K16, [src,] dst */
static int i_addsub_k16(C55x *c, Insn *in)
{
    int d = in->b[3] >> 4, s = in->b[3] & 0xF, sub = in->b[0] == 0x7C;
    s16 k = (s16)imm16(in, 1);
    if (d < 4) {
        d_addsub(c, d, d_src(c, s), k, sub);
    } else {
        u16 v = get_r16(c, s);
        set_r16(c, d, (u16)(sub ? v - (u16)k : v + (u16)k));
    }
    return 1;
}

/* MOV src, dst */
static int i_mov_src_dst(C55x *c, Insn *in)
{
    int s = in->b[1] >> 4, d = in->b[1] & 0xF;
    if (d < 4) {
        set_ac(c, d, (u64)d_src(c, s) & 0xFFFFFFFFFFull);
    } else {
        set_r16(c, d, get_r16(c, s));
    }
    return 1;
}

/* MOV k4, dst */
static int i_mov_k4_dst(C55x *c, Insn *in)
{
    int d = in->b[1] & 0xF;
    u16 k = (u16)(in->b[1] >> 4);
    if (d < 4) {
        set_ac(c, d, k);
    } else {
        set_r16(c, d, k);
    }
    return 1;
}

/* MOV xsrc, xdst */
static int i_mov_x(C55x *c, Insn *in)
{
    set_x(c, in->b[1] & 0xF, get_x(c, in->b[1] >> 4));
    return 1;
}

/* AND/OR/XOR k16, Smem */
static int i_logic_k16_smem(C55x *c, Insn *in)
{
    u32 a;
    int io;
    u16 v, k = imm16(in, 2);
    if (!smem_ea(c, in, 1, &a, &io) || !rd(c, a, io, &v)) {
        return 0;
    }
    switch (in->b[0]) {
    case 0xF4:
        v &= k;
        break;
    case 0xF5:
        v |= k;
        break;
    default:
        v ^= k;
        break;
    }
    return wr(c, a, io, v);
}

/* MOV Smem, dst */
static int i_mov_smem_dst(C55x *c, Insn *in)
{
    int d = in->b[0] & 0xF;
    u16 v;
    if (!smem_rd(c, in, &v)) {
        return 0;
    }
    if (d < 4) {
        set_ac(c, d, (u64)d_ext16(c, v) & 0xFFFFFFFFFFull);
    } else {
        set_r16(c, d, v);
    }
    return 1;
}

/* MOV src, Smem */
static int i_mov_src_smem(C55x *c, Insn *in)
{
    return smem_wr(c, in, get_r16(c, in->b[0] & 0xF));
}

/* B L7 / B L16 / B P24 */
static int i_b(C55x *c, Insn *in)
{
    switch (in->b[0] & 0xFE) {
    case 0x06:
        c->pc = rel(in, (s16)imm16(in, 1));
        return 1;
    case 0x6A:
        c->pc = ((u32)in->b[1] << 16) | imm16(in, 2);
        return 1;
    default:
        return unmodelled(c, in, "this branch");
    }
}

/* CALL L16 / CALL P24: returns after the instruction paired with it */
static int i_call(C55x *c, Insn *in)
{
    u32 next = c->pc;
    if ((in->b[0] & 0xFE) == 0x08) {
        return call(c, next, rel(in, (s16)imm16(in, 1)));
    }
    return call(c, next, ((u32)in->b[1] << 16) | imm16(in, 2));
}

/* BCC l4 / L8 / L16 / P24, cond */
static int i_bcc(C55x *c, Insn *in)
{
    int ok, t;
    u32 to;
    switch (in->b[0] & 0xFE) {
    case 0x04: /* BCC L8, cond */
        t = cond(c, in, in->b[1] & 0x7F, &ok);
        to = rel(in, (s8)in->b[2]);
        break;
    case 0x6C: /* 0x6D: BCC L16, cond */
        t = cond(c, in, in->b[1] & 0x7F, &ok);
        to = rel(in, (s16)imm16(in, 2));
        break;
    case 0x68: /* BCC P24, cond */
        t = cond(c, in, in->b[1] & 0x7F, &ok);
        to = ((u32)in->b[2] << 16) | imm16(in, 3);
        break;
    default: /* 0x60-0x67: BCC l4, cond */
        t = cond(c, in, in->b[1] & 0x7F, &ok);
        to = rel(in, (s32)(((in->b[0] & 7) << 1) | (in->b[1] >> 7)));
        break;
    }
    if (ok && t) {
        c->pc = to;
    }
    return ok;
}

/* RET */
static int i_ret(C55x *c, Insn *in)
{
    (void)in;
    return ret(c);
}

/* RETCC cond */
static int i_retcc(C55x *c, Insn *in)
{
    int ok, t = cond(c, in, in->b[1] & 0x7F, &ok);
    return ok && (!t || ret(c));
}

/* ---- more D-unit and A-unit helpers ---- */

#define ST3_SATA (1u << 5)
#define M40MASK  0xFFFFFFFFFFull

/* A-unit 16-bit add/subtract: overflow at bit 15, saturated under SATA
 * [ISA ADD]. */
static u16 a_addsub(C55x *c, u16 a, u16 b, int sub)
{
    s32 r = sub ? (s32)(s16)a - (s16)b : (s32)(s16)a + (s16)b;
    if ((ST3 & ST3_SATA) && (r > 32767 || r < -32768)) {
        r = r < 0 ? -32768 : 32767;
    }
    return (u16)r;
}

/* dst = dst +/- v, dst an FDDD register; v a D-unit operand for an
 * accumulator, its 16 low bits for TAx. */
static void addsub_to(C55x *c, int d, s64 dv, s64 v, int sub)
{
    if (d < 4) {
        d_addsub(c, d, dv, v, sub);
    } else {
        set_r16(c, d, a_addsub(c, (u16)dv, (u16)v, sub));
    }
}

static s64 reg_val(C55x *c, int r)
{
    return r < 4 ? sx40(c55x_ac(c, r)) : (s64)(s16)get_r16(c, r);
}

/* Logical operations: accumulators on 40 bits, 16-bit operands zero
 * extended; TAx destinations on 16 bits. */
static void logic_to(C55x *c, int d, u64 a, u64 b, int op)
{
    u64 r = op == 0 ? a & b : op == 1 ? a | b
                                      : a ^ b;
    if (d < 4) {
        set_ac(c, d, r & M40MASK);
    } else {
        set_r16(c, d, (u16)r);
    }
}

static u64 logic_val(C55x *c, int r)
{
    return r < 4 ? c55x_ac(c, r) : get_r16(c, r);
}

/* Relational operators [ISA Table 6-2, cc]: a RELOP b. */
static int relop(int cc, s64 a, s64 b)
{
    switch (cc & 3) {
    case 0:
        return a == b;
    case 1:
        return a < b;
    case 2:
        return a >= b;
    default:
        return a != b;
    }
}

static void set_tc(C55x *c, int t, int v)
{
    u16 bit = t ? C55X_ST0_TC2 : C55X_ST0_TC1;
    if (v) {
        ST0 |= bit;
    } else {
        ST0 = (u16)(ST0 & ~bit);
    }
}

/* An accumulator for comparisons: 32 or 40 bits by M40 (40 under C54CM). */
static s64 ac_cmp(C55x *c, int n, int uns)
{
    u64 v = c55x_ac(c, n);
    if (!(ST1 & (C55X_ST1_M40 | C55X_ST1_C54CM))) {
        return uns ? (s64)(u32)v : (s64)(s32)(u32)v;
    }
    return uns ? (s64)v : sx40(v);
}

/* ---- Xmem/Ymem (dual AR indirect) [ISA Table 6-2, MMM] ---- */

static int xmem_ea(C55x *c, Insn *in, int n, int mod, int words, u32 *addr)
{
    int c54 = (ST1 & C55X_ST1_C54CM) != 0;
    u16 *ar = &c->mmr[C55X_AR0 + n];
    u16 t0 = c54 ? c->mmr[C55X_AR0] : c->mmr[C55X_T0];
    u16 t1 = c->mmr[C55X_T0 + 1];
    u32 hi = (u32)c->arh[n] << 16;
    if (ST2 & (1u << n)) {
        return unmodelled(c, in, "circular addressing");
    }
    *addr = hi | *ar;
    switch (mod) {
    case 0:
        break;
    case 1:
        *ar = ar_step(*ar, words);
        break;
    case 2:
        *ar = ar_step(*ar, -words);
        break;
    case 3:
        *ar = (u16)(*ar + t0);
        break;
    case 4:
        *ar = (u16)(*ar + t1);
        break;
    case 5:
        *ar = (u16)(*ar - t0);
        break;
    case 6:
        *ar = (u16)(*ar - t1);
        break;
    default:
        *addr = hi | (u16)(*ar + t0);
        break;
    }
    return 1;
}

/* The X and Y operands of an 8xh instruction: XXXMMMYY YMMMxxxx. */
static int xy_ea(C55x *c, Insn *in, int words, u32 *xa, u32 *ya)
{
    int x = in->b[1] >> 5, xm = (in->b[1] >> 2) & 7;
    int y = ((in->b[1] & 3) << 1) | (in->b[2] >> 7), ym = (in->b[2] >> 4) & 7;
    return xmem_ea(c, in, x, xm, words, xa) && xmem_ea(c, in, y, ym, words, ya);
}

/* ---- the batch from the image's reset path on ---- */

/* MOV Xmem, Ymem / MOV dbl(Xmem), dbl(Ymem) */
static int i_mov_xy(C55x *c, Insn *in)
{
    u32 xa, ya, v;
    u16 w;
    if ((in->b[2] & 0x0C) == 0) {
        return xy_ea(c, in, 2, &xa, &ya) && rd32(c, xa, 0, &v) && wr32(c, ya, 0, v);
    }
    return xy_ea(c, in, 1, &xa, &ya) && rd(c, xa, 0, &w) && wr(c, ya, 0, w);
}

/* ADD/SUB [src,] dst */
static int i_addsub_rr(C55x *c, Insn *in)
{
    int s = in->b[1] >> 4, d = in->b[1] & 0xF, sub = (in->b[0] & 0xFE) == 0x26;
    addsub_to(c, d, reg_val(c, d), d < 4 ? d_src(c, s) : (s16)get_r16(c, s), sub);
    return 1;
}

/* ADD/SUB k4, dst */
static int i_addsub_k4(C55x *c, Insn *in)
{
    int d = in->b[1] & 0xF, sub = (in->b[0] & 0xFE) == 0x42;
    addsub_to(c, d, reg_val(c, d), in->b[1] >> 4, sub);
    return 1;
}

/* ADD Smem, [src,] dst / SUB Smem, [src,] dst / SUB src, Smem, dst */
static int i_addsub_smem(C55x *c, Insn *in)
{
    int d = in->b[2] >> 4, s = in->b[2] & 0xF;
    u16 m;
    s64 mv, sv;
    if (!smem_rd(c, in, &m)) {
        return 0;
    }
    mv = d < 4 ? d_ext16(c, m) : (s16)m;
    sv = d < 4 ? d_src(c, s) : (s16)get_r16(c, s);
    switch (in->b[0]) {
    case 0xD6:
        addsub_to(c, d, sv, mv, 0);
        break;
    case 0xD7:
        addsub_to(c, d, sv, mv, 1);
        break;
    default:
        addsub_to(c, d, mv, sv, 1);
        break; /* D8: Smem - src */
    }
    return 1;
}

/* ADD K16, Smem: [HYP] in the D unit on the sign-extended word, the 16 low
 * bits stored */
static int i_add_k16_smem(C55x *c, Insn *in)
{
    u32 a;
    int io;
    u16 v;
    if (!smem_ea(c, in, 1, &a, &io) || !rd(c, a, io, &v)) {
        return 0;
    }
    return wr(c, a, io, (u16)(v + imm16(in, 2)));
}

/* ADD/SUB K16 << #SHFT, [ACx,] ACy and ADD/SUB K16 << #16 */
static int i_addsub_k16_shift(C55x *c, Insn *in)
{
    int s = in->b[3] >> 6, d = (in->b[3] >> 4) & 3, sh, sub;
    s64 k = (s16)imm16(in, 1);
    if (in->b[0] == 0x7A) {
        sh = 16;
        sub = (in->b[3] & 0x0E) == 0x02;
    } else {
        sh = in->b[3] & 0xF;
        sub = in->b[0] == 0x71;
    }
    d_addsub(c, d, sx40(c55x_ac(c, s)), k * ((s64)1 << sh), sub);
    return 1;
}

/* MOV K16 << #16, ACx / MOV K16 << #SHFT, ACx */
static int i_mov_k16_shift(C55x *c, Insn *in)
{
    int d = (in->b[3] >> 4) & 3, sh = in->b[0] == 0x7A ? 16 : in->b[3] & 0xF;
    set_ac(c, d, (u64)((s64)(s16)imm16(in, 1) * ((s64)1 << sh)) & M40MASK);
    return 1;
}

/* AND/OR/XOR src, dst */
static int i_logic_rr(C55x *c, Insn *in)
{
    int s = in->b[1] >> 4, d = in->b[1] & 0xF, op = ((in->b[0] & 0xFE) - 0x28) / 2;
    logic_to(c, d, logic_val(c, d), d < 4 ? logic_val(c, s) : get_r16(c, s), op);
    return 1;
}

/* AND/OR/XOR k8, src, dst */
static int i_logic_k8(C55x *c, Insn *in)
{
    int d = in->b[2] >> 4, s = in->b[2] & 0xF, op = ((in->b[0] & 0xFE) - 0x18) / 2;
    logic_to(c, d, d < 4 ? logic_val(c, s) : get_r16(c, s), in->b[1], op);
    return 1;
}

/* AND/OR/XOR k16, src, dst */
static int i_logic_k16(C55x *c, Insn *in)
{
    int d = in->b[3] >> 4, s = in->b[3] & 0xF, op = in->b[0] - 0x7D;
    logic_to(c, d, d < 4 ? logic_val(c, s) : get_r16(c, s), imm16(in, 1), op);
    return 1;
}

/* AND/OR/XOR k16 << #SHFT, [ACx,] ACy */
static int i_logic_k16_shift(C55x *c, Insn *in)
{
    int s = in->b[3] >> 6, d = (in->b[3] >> 4) & 3, op = in->b[0] - 0x72;
    logic_to(c, d, c55x_ac(c, s), (u64)imm16(in, 1) << (in->b[3] & 0xF), op);
    return 1;
}

/* AND/OR/XOR Smem, src, dst */
static int i_logic_smem(C55x *c, Insn *in)
{
    int d = in->b[2] >> 4, s = in->b[2] & 0xF, op = in->b[0] - 0xD9;
    u16 m;
    if (!smem_rd(c, in, &m)) {
        return 0;
    }
    logic_to(c, d, d < 4 ? logic_val(c, s) : get_r16(c, s), m, op);
    return 1;
}

/* NOT [src,] dst */
static int i_not(C55x *c, Insn *in)
{
    int s = in->b[1] >> 4, d = in->b[1] & 0xF;
    logic_to(c, d, d < 4 ? logic_val(c, s) : get_r16(c, s), ~0ull, 2);
    return 1;
}

/* NEG [src,] dst: [HYP] flags as 0 - src */
static int i_neg(C55x *c, Insn *in)
{
    int s = in->b[1] >> 4, d = in->b[1] & 0xF;
    addsub_to(c, d, 0, d < 4 ? d_src(c, s) : (s16)get_r16(c, s), 1);
    return 1;
}

/* CMP[U] src RELOP dst, TCx */
static int i_cmp_rr(C55x *c, Insn *in)
{
    int s = in->b[1] >> 4, cc = (in->b[1] >> 2) & 3, d = in->b[2] >> 4;
    int uns = (in->b[2] >> 2) & 1, t = in->b[2] & 1;
    s64 a, b;
    if (s < 4 && d < 4) {
        a = ac_cmp(c, s, uns);
        b = ac_cmp(c, d, uns);
    } else {
        u16 x = get_r16(c, s), y = get_r16(c, d);
        a = uns ? (s64)x : (s64)(s16)x;
        b = uns ? (s64)y : (s64)(s16)y;
    }
    set_tc(c, t, relop(cc, a, b));
    return 1;
}

/* CMP Smem == K16, TC1 / TC2 */
static int i_cmp_smem_k16(C55x *c, Insn *in)
{
    u16 v;
    if (!smem_rd(c, in, &v)) {
        return 0;
    }
    set_tc(c, in->b[0] & 1, v == imm16(in, 2));
    return 1;
}

/* BTST src, Smem, TCx: the bit of Smem the 4 low bits of src number */
static int i_btst(C55x *c, Insn *in)
{
    u16 v;
    if (!smem_rd(c, in, &v)) {
        return 0;
    }
    set_tc(c, in->b[2] & 1, (v >> (get_r16(c, in->b[2] >> 4) & 15)) & 1);
    return 1;
}

/* BTST k4, Smem, TCx */
static int i_btst_k4(C55x *c, Insn *in)
{
    u16 v;
    if (!smem_rd(c, in, &v)) {
        return 0;
    }
    set_tc(c, in->b[2] & 1, (v >> (in->b[2] >> 4)) & 1);
    return 1;
}

/* SUBC Smem, [ACx,] ACy [SPRU374G SUBC]: Smem (sign extended under SXMD)
 * << 15 is subtracted from ACx, overflow and CARRY (no borrow) at bit 31,
 * no saturation; a result >= 0 (bit 39 clear) gives ACy = result << 1 + 1,
 * else ACy = ACx << 1. */
static int i_subc(C55x *c, Insn *in)
{
    u16 v;
    int src = (in->b[2] >> 6) & 3, dst = (in->b[2] >> 4) & 3;
    s64 x, m, r;
    if (!smem_rd(c, in, &v)) {
        return 0;
    }
    x = sx40(c55x_ac(c, src));
    m = d_ext16(c, v) * 32768;
    r = sx40((u64)(x - m) & 0xFFFFFFFFFFull);
    if (((u64)x & 0xFFFFFFFFull) >= ((u64)m & 0xFFFFFFFFull)) {
        ST0 |= C55X_ST0_CARRY;
    } else {
        ST0 = (u16)(ST0 & ~C55X_ST0_CARRY);
    }
    if (r != (s64)(s32)r) {
        ST0 |= acov_bit(dst);
    }
    set_ac(c, dst, (r >= 0 ? (u64)r * 2u + 1u : (u64)x * 2u) & 0xFFFFFFFFFFull);
    return 1;
}

/* BAND Smem, k16, TCx: TCx = (Smem AND k16) != 0 [SPRU374G BAND] */
static int i_band(C55x *c, Insn *in)
{
    u16 v;
    if (!smem_rd(c, in, &v)) {
        return 0;
    }
    set_tc(c, in->b[0] & 1, (v & (u16)((in->b[2] << 8) | in->b[3])) != 0);
    return 1;
}

/* BTSTSET / BTSTCLR / BTSTNOT k4, Smem, TCx and BSET / BCLR / BNOT src,
 * Smem: test the bit (k4 forms), then change it in memory */
static int i_bit_mem(C55x *c, Insn *in)
{
    int op = (in->b[2] >> 1) & 7, n, act;
    u32 a;
    int io;
    u16 v;
    if (!smem_ea(c, in, 1, &a, &io) || !rd(c, a, io, &v)) {
        return 0;
    }
    if (op < 6) {
        n = in->b[2] >> 4;
        act = op >> 1;
        set_tc(c, op & 1, (v >> n) & 1);
    } else {
        n = get_r16(c, in->b[2] >> 4) & 15;
        act = op == 7 ? 2 : (in->b[2] & 1);
    }
    switch (act) {
    case 0:
        v = (u16)(v | (1u << n));
        break;
    case 1:
        v = (u16)(v & ~(1u << n));
        break;
    default:
        v = (u16)(v ^ (1u << n));
        break;
    }
    return wr(c, a, io, v);
}

/* BCC[U] L8, src RELOP K8 */
static int i_bcc_relop(C55x *c, Insn *in)
{
    int s = in->b[1] >> 4, cc = (in->b[1] >> 2) & 3, uns = in->b[1] & 1;
    s64 a, k = uns ? (s64)in->b[2] : (s64)(s8)in->b[2];
    if (s < 4) {
        a = ac_cmp(c, s, uns);
    } else {
        a = uns ? (s64)get_r16(c, s) : (s64)(s16)get_r16(c, s);
    }
    if (uns && s >= 4) {
        k &= 0xFFFF;
    }
    if (relop(cc, a, k)) {
        c->pc = rel(in, (s8)in->b[3]);
    }
    return 1;
}

/* BCC L16, ARn_mod != #0: [HYP] the 16 low bits of the address the mode
 * forms (ARn before a post-modification, after a pre-modification) */
static int i_bcc_ar(C55x *c, Insn *in)
{
    u32 a;
    int io;
    if (!smem_ea(c, in, 1, &a, &io)) {
        return 0;
    }
    if (a & 0xFFFF) {
        c->pc = rel(in, (s16)imm16(in, 2));
    }
    return 1;
}

/* CALLCC L16, cond / CALLCC P24, cond */
static int i_callcc(C55x *c, Insn *in)
{
    int ok, t = cond(c, in, in->b[1] & 0x7F, &ok);
    u32 to = in->b[0] == 0x6E ? rel(in, (s16)imm16(in, 2))
                              : ((u32)in->b[2] << 16) | imm16(in, 3);
    return ok && (!t || call(c, c->pc, to));
}

/* CALL ACx / B ACx */
static int i_call_ac(C55x *c, Insn *in)
{
    u32 to = (u32)(c55x_ac(c, in->b[1] & 3) & 0xFFFFFF);
    if (in->b[0] == 0x92) {
        return call(c, c->pc, to);
    }
    c->pc = to;
    return 1;
}

/* MOV dbl(Lmem), XAdst / MOV XAsrc, dbl(Lmem) */
static int i_mov_lmem_x(C55x *c, Insn *in)
{
    u32 a, v;
    int io;
    if (!smem_ea(c, in, 2, &a, &io)) {
        return 0;
    }
    if ((in->b[2] & 0xF) == 0xF) {
        if (!rd32(c, a, io, &v)) {
            return 0;
        }
        set_x(c, in->b[2] >> 4, v & 0x7FFFFF);
        return 1;
    }
    return wr32(c, a, io, get_x(c, in->b[2] >> 4));
}

/* MOV[40] dbl(Lmem), ACx */
static int i_mov_lmem_ac(C55x *c, Insn *in)
{
    u32 a, v;
    int io;
    if (!smem_ea(c, in, 2, &a, &io) || !rd32(c, a, io, &v)) {
        return 0;
    }
    set_ac(c, (in->b[2] >> 4) & 3,
           (ST1 & C55X_ST1_SXMD) ? (u64)(s64)(s32)v & M40MASK : (u64)v);
    return 1;
}

/* ADD dbl(Lmem), [ACx,] ACy / SUB dbl(Lmem), [ACx,] ACy / SUB ACx,
 * dbl(Lmem), ACy: the long word sign extended under SXMD [HYP] */
static int i_addsub_lmem(C55x *c, Insn *in)
{
    u32 a, v;
    int io, s = in->b[2] >> 6, d = (in->b[2] >> 4) & 3, op = (in->b[2] >> 1) & 7;
    s64 m;
    if (ST1 & C55X_ST1_C16) {
        return unmodelled(c, in, "dual 16-bit arithmetic (C16)");
    }
    if (!smem_ea(c, in, 2, &a, &io) || !rd32(c, a, io, &v)) {
        return 0;
    }
    m = (ST1 & C55X_ST1_SXMD) ? (s64)(s32)v : (s64)v;
    switch (op) {
    case 0:
        d_addsub(c, d, sx40(c55x_ac(c, s)), m, 0);
        break;
    case 1:
        d_addsub(c, d, sx40(c55x_ac(c, s)), m, 1);
        break;
    default:
        d_addsub(c, d, m, sx40(c55x_ac(c, s)), 1);
        break;
    }
    return 1;
}

/* MOV ACx, dbl(Lmem) */
static int i_mov_ac_lmem(C55x *c, Insn *in)
{
    u32 a;
    int io;
    return smem_ea(c, in, 2, &a, &io) &&
           wr32(c, a, io, (u32)c55x_ac(c, (in->b[2] >> 4) & 3));
}

/* MOV RETA, dbl(Lmem) / MOV dbl(Lmem), RETA: CFCT and RETA(23-16) in the
 * most significant word [ISA MOV] */
static int i_mov_reta(C55x *c, Insn *in)
{
    u32 a, v;
    int io;
    if (!smem_ea(c, in, 2, &a, &io)) {
        return 0;
    }
    if (in->b[0] == 0xEB) {
        return wr32(c, a, io, ((u32)c->cfct << 24) | (c->reta & 0xFFFFFF));
    }
    if (!rd32(c, a, io, &v)) {
        return 0;
    }
    c->reta = v & 0xFFFFFF;
    c->cfct = (u8)(v >> 24);
    return 1;
}

/* MOV Smem << #16, ACx */
static int i_mov_smem_hi(C55x *c, Insn *in)
{
    u16 v;
    if (!smem_rd(c, in, &v)) {
        return 0;
    }
    set_ac(c, in->b[0] & 3, (u64)(d_ext16(c, v) * 65536) & M40MASK);
    return 1;
}

/* MOV HI(ACx), Smem */
static int i_mov_hi_smem(C55x *c, Insn *in)
{
    return smem_wr(c, in, (u16)(c55x_ac(c, in->b[0] & 3) >> 16));
}

/* MOV [uns(]Smem[)], ACx */
static int i_mov_uns_smem(C55x *c, Insn *in)
{
    u16 v;
    if (!smem_rd(c, in, &v)) {
        return 0;
    }
    set_ac(c, (in->b[2] >> 4) & 3, (in->b[2] & 1) ? v : (u64)d_ext16(c, v) & M40MASK);
    return 1;
}

/* ADD/SUB [uns(]Smem[)], [ACx,] ACy: ACy = ACx +/- Smem, zero extended
 * with uns(), else sign extended under SXMD [SPRU374G ADD, SUB]. */
static int i_addsub_uns_smem(C55x *c, Insn *in)
{
    u16 v;
    s64 m;
    if (!smem_rd(c, in, &v)) {
        return 0;
    }
    m = (in->b[2] & 1) ? (s64)v : d_ext16(c, v);
    d_addsub(c, (in->b[2] >> 4) & 3, sx40(c55x_ac(c, (in->b[2] >> 6) & 3)), m, (in->b[2] >> 1) & 1);
    return 1;
}

/* MOV TAx, HI(ACx) */
static int i_mov_ta_hi(C55x *c, Insn *in)
{
    set_ac(c, in->b[1] & 3, (u64)(d_ext16(c, get_r16(c, in->b[1] >> 4)) * 65536) & M40MASK);
    return 1;
}

/* MOV HI(ACx), TAx and MOV SP/SSP/CDP/BRC0/BRC1/RPTC, TAx */
static int i_mov_44(C55x *c, Insn *in)
{
    static const u8 reg[8] = { C55X_SP, C55X_SSP, C55X_CDP, 0, C55X_BRC0, C55X_BRC1, C55X_RPTC, 0 };
    int d = in->b[1] & 0xF, k = in->b[1] >> 4;
    if (k < 4) {
        set_r16(c, d, (u16)(c55x_ac(c, (in->b[1] >> 4) & 3) >> 16));
    } else if (k >= 8 && reg[k - 8]) {
        set_r16(c, d, c->mmr[reg[k - 8]]);
    } else {
        return unmodelled(c, in, "this form");
    }
    return 1;
}

/* MOV TAx, SP/SSP/CDP/CSR/BRC1/BRC0 */
static int i_mov_ta_reg(C55x *c, Insn *in)
{
    static const u8 reg[8] = { C55X_SP, C55X_SSP, C55X_CDP, 0, C55X_CSR, C55X_BRC1, C55X_BRC0, 0 };
    int r = reg[in->b[1] & 7];
    if (!r) {
        return unmodelled(c, in, "this form");
    }
    c->mmr[r] = get_r16(c, in->b[1] >> 4);
    if (r == C55X_BRC1) {
        c->mmr[C55X_BRS1] = c->mmr[r]; /* [TRM 2.9.2] */
    }
    return 1;
}

/* MOV k12, BK03/BK47/BKC/CSR/BRC0/BRC1, MOV k9, PDP, MOV k7, DPH */
static int i_mov_k12(C55x *c, Insn *in)
{
    u16 k = (u16)((in->b[1] << 4) | (in->b[2] >> 4));
    switch (in->b[2] & 0xF) {
    case 0x0:
        c->mmr[C55X_DPH] = k & 0x7F;
        return 1;
    case 0x3:
        c->mmr[C55X_PDP] = k & 0x1FF;
        return 1;
    case 0x4:
        c->mmr[C55X_BK03] = k;
        return 1;
    case 0x5:
        c->mmr[C55X_BK47] = k;
        return 1;
    case 0x6:
        c->mmr[C55X_BKC] = k;
        return 1;
    case 0x8:
        c->mmr[C55X_CSR] = k;
        return 1;
    case 0x9:
        c->mmr[C55X_BRC0] = k;
        return 1;
    case 0xA:
        c->mmr[C55X_BRC1] = c->mmr[C55X_BRS1] = k; /* [TRM 2.9.2] */
        return 1;
    default:
        return unmodelled(c, in, "this form");
    }
}

/* AMOV D16, TAx */
static int i_amov_d16(C55x *c, Insn *in)
{
    set_r16(c, in->b[3] >> 4, imm16(in, 1));
    return 1;
}

/* AADD/AMOV/ASUB TAx, TAy and P8, TAx: in the address generation units */
static int i_aadd(C55x *c, Insn *in)
{
    int d = in->b[2] >> 4, op = in->b[2] & 3;
    u16 v = (in->b[2] & 4) ? in->b[1] : get_r16(c, in->b[1] >> 4);
    if (d < 8 ? 0 : (ST2 & (1u << (d - 8)))) {
        return unmodelled(c, in, "circular modification");
    }
    if (d < 4) {
        return unmodelled(c, in, "an accumulator operand");
    }
    switch (op) {
    case 0:
        set_r16(c, d, (u16)(get_r16(c, d) + v));
        break;
    case 1:
        set_r16(c, d, v);
        break;
    default:
        set_r16(c, d, (u16)(get_r16(c, d) - v));
        break;
    }
    return 1;
}

/* AADD K8, SP */
static int i_aadd_sp(C55x *c, Insn *in)
{
    c->mmr[C55X_SP] = (u16)(c->mmr[C55X_SP] + (s8)in->b[1]);
    return 1;
}

/* AMAR Smem: the address modification alone */
static int i_amar(C55x *c, Insn *in)
{
    u32 a;
    int io;
    return smem_ea(c, in, 1, &a, &io);
}

/* PSH src1, src2 / POP dst1, dst2 */
static int i_pshpop2(C55x *c, Insn *in)
{
    int r1 = in->b[1] >> 4, r2 = in->b[1] & 0xF;
    u32 sp = ((u32)c->mmr[C55X_SPH] << 16);
    u16 v1, v2;
    if ((in->b[0] & 0xFE) == 0x38) {
        c->mmr[C55X_SP] = (u16)(c->mmr[C55X_SP] - 2);
        return wr(c, sp | c->mmr[C55X_SP], 0, get_r16(c, r1)) &&
               wr(c, sp | (u16)(c->mmr[C55X_SP] + 1), 0, get_r16(c, r2));
    }
    if (!rd(c, sp | c->mmr[C55X_SP], 0, &v1) ||
        !rd(c, sp | (u16)(c->mmr[C55X_SP] + 1), 0, &v2)) {
        return 0;
    }
    c->mmr[C55X_SP] = (u16)(c->mmr[C55X_SP] + 2);
    if (r1 < 4) {
        c->mmr[ac_base(r1)] = v1;
    } else {
        set_r16(c, r1, v1);
    }
    if (r2 < 4) {
        c->mmr[ac_base(r2)] = v2;
    } else {
        set_r16(c, r2, v2);
    }
    return 1;
}

/* The 50h group: PSH/POP src, PSHBOTH/POPBOTH, PSH/POP dbl(ACx) */
static int i_50(C55x *c, Insn *in)
{
    int r = in->b[1] >> 4, ac = (in->b[1] >> 4) & 3;
    u16 lo, hi;
    switch (in->b[1] & 0xF) {
    case 0x2:
    case 0xA: /* POP dst */
        if (!pop(c, 0, &lo)) {
            return 0;
        }
        if (r < 4) {
            c->mmr[ac_base(r)] = lo;
        } else {
            set_r16(c, r, lo);
        }
        return 1;
    case 0x6:
    case 0xE: /* PSH src */
        return push(c, 0, get_r16(c, r));
    case 0x3:
    case 0xB:
    { /* POP dbl(ACx) */
        u64 v = c55x_ac(c, ac);
        if (!pop(c, 0, &hi) || !pop(c, 0, &lo)) {
            return 0;
        }
        set_ac(c, ac, (v & 0xFF00000000ull) | ((u32)hi << 16) | lo);
        return 1;
    }
    case 0x7:
    case 0xF:
    { /* PSH dbl(ACx) */
        u32 v = (u32)c55x_ac(c, ac);
        return push(c, 0, (u16)v) && push(c, 0, (u16)(v >> 16));
    }
    case 0x4:
    { /* POPBOTH xdst */
        if (!pop(c, 0, &lo) || !pop(c, 1, &hi)) {
            return 0;
        }
        if (r < 4) {
            set_ac(c, r, (c55x_ac(c, r) & 0xFF00000000ull) | ((u32)hi << 16) | lo);
        } else {
            set_x(c, r, ((u32)(hi & 0x7F) << 16) | lo);
        }
        return 1;
    }
    case 0x5:
    { /* PSHBOTH xsrc */
        u32 v = r < 4 ? (u32)c55x_ac(c, r) : get_x(c, r);
        return push(c, 0, (u16)v) && push(c, 1, (u16)(v >> 16));
    }
    default:
        return unmodelled(c, in, "this form");
    }
}

/* PSH Smem / PSH dbl(Lmem) */
static int i_psh_smem(C55x *c, Insn *in)
{
    u32 a, v;
    int io;
    u16 w;
    if (in->b[0] == 0xB5) {
        return smem_rd(c, in, &w) && push(c, 0, w);
    }
    return smem_ea(c, in, 2, &a, &io) && rd32(c, a, io, &v) && push(c, 0, (u16)v) &&
           push(c, 0, (u16)(v >> 16));
}

/* POP Smem / POP dbl(Lmem): [HYP] the address is formed before SP moves */
static int i_pop_smem(C55x *c, Insn *in)
{
    u32 a;
    int io;
    u16 hi, lo;
    if (in->b[0] == 0xBB) {
        return smem_ea(c, in, 1, &a, &io) && pop(c, 0, &lo) && wr(c, a, io, lo);
    }
    return smem_ea(c, in, 2, &a, &io) && pop(c, 0, &hi) && pop(c, 0, &lo) &&
           wr32(c, a, io, ((u32)hi << 16) | lo);
}

/* RPT k8 / RPT k16 / RPTCC k8, cond: the next instruction (pair) runs
 * RPTC + 1 times [ISA RPT, RPTCC] */
static int i_rpt(C55x *c, Insn *in)
{
    switch (in->b[0] & 0xFE) {
    case 0x4C:
        c->mmr[C55X_RPTC] = in->b[1];
        c->rpt_cond = -1;
        break;
    case 0x0C:
        c->mmr[C55X_RPTC] = imm16(in, 1);
        c->rpt_cond = -1;
        break;
    default: /* 0x00: RPTCC */
        c->mmr[C55X_RPTC] = (u16)(((in->b[1] & 0x7F) << 8) | in->b[2]);
        c->rpt_cond = in->b[1] & 0x7F;
        break;
    }
    c->rpt_state = 1;
    return 1;
}

/* RPT CSR / RPTADD CSR, TAx / RPTADD CSR, k4 / RPTSUB CSR, k4: repeat
 * CSR + 1 times, then CSR changes by the operand [ISA RPT, RPTADD, RPTSUB] */
static int i_rpt_csr(C55x *c, Insn *in)
{
    u16 *csr = &c->mmr[C55X_CSR];
    c->mmr[C55X_RPTC] = *csr;
    c->rpt_cond = -1;
    c->rpt_state = 1;
    switch (in->b[1] & 7) {
    case 1:
        *csr = (u16)(*csr + get_r16(c, in->b[1] >> 4));
        break;
    case 2:
        *csr = (u16)(*csr + (in->b[1] >> 4));
        break;
    case 3:
        *csr = (u16)(*csr - (in->b[1] >> 4));
        break;
    default:
        break;
    }
    return 1;
}

/* RPTB / RPTBLOCAL: the loop runs from the next instruction to the one at
 * pmad [ISA RPTB]; a second level when one already runs. */
static int start_block(C55x *c, Insn *in, u32 last)
{
    int k = (c->loops & 1) ? 1 : 0;
    if (c->loops & 2) {
        return unmodelled(c, in, "a third block-repeat level");
    }
    if (k) {
        c->mmr[C55X_BRC1] = c->mmr[C55X_BRS1];
    }
    c->mmr[k ? C55X_RSA1H : C55X_RSA0H] = (u16)((c->pc >> 16) & 0xFF);
    c->mmr[k ? C55X_RSA1L : C55X_RSA0L] = (u16)c->pc;
    c->mmr[k ? C55X_REA1H : C55X_REA0H] = (u16)((last >> 16) & 0xFF);
    c->mmr[k ? C55X_REA1L : C55X_REA0L] = (u16)last;
    c->loops |= (u8)(1u << k);
    ST1 |= C55X_ST1_BRAF;
    return 1;
}

static int i_rptb(C55x *c, Insn *in)
{
    return start_block(c, in, rel(in, imm16(in, 1)));
}

static int i_4a(C55x *c, Insn *in)
{
    if (in->b[1] & 0x80) { /* RPTBLOCAL pmad */
        return start_block(c, in, rel(in, in->b[1] & 0x7F));
    }
    c->pc = rel(in, (s8)(u8)(in->b[1] << 1) >> 1); /* B L7 */
    return 1;
}

/* XCC / XCCPART [ISA XCC]: 96h controls the instruction paired with it
 * (after it) and 9Fh, paired with the instruction before, the next
 * instruction (pair). 9Eh controls the instruction before it, its
 * parallel partner (see step) [IMG: the firmware puts branches, calls and
 * returns after 9Eh, which an XCC may not control, and its receive
 * decoder at 0x004675 only works this way]; met first, it is refused. */
static int i_xcc(C55x *c, Insn *in)
{
    int ok, t;
    int kind = (in->b[1] & 0x80) ? 2 : 1;
    if (in->b[0] == 0x9E) {
        return unmodelled(c, in, "XCC (9Eh) with no instruction before it");
    }
    t = cond(c, in, in->b[1] & 0x7F, &ok);
    if (!ok) {
        return 0;
    }
    if (in->b[0] == 0x96) {
        c->skip_partner = t ? 0 : kind;
    } else {
        c->skip = t ? 0 : kind;
    }
    return 1;
}

/* The D-unit signed shift of x into accumulator d [ISA SFTS]: overflow at
 * bit 31 (M40 = 0) or 39, saturated under SATD; none under C54CM. */
static s64 signed_shift(C55x *c, int d, s64 x, int sw)
{
    int m40 = (ST1 & C55X_ST1_M40) != 0;
    s64 r = sw >= 0 ? x * ((s64)1 << sw) : x >> -sw;
    if (!(ST1 & C55X_ST1_C54CM) && (m40 ? r != sx40((u64)r) : r != (s64)(s32)r)) {
        ST0 |= acov_bit(d);
        if (ST1 & C55X_ST1_SATD) {
            r = m40 ? (r < 0 ? -(s64)0x8000000000ll : 0x7FFFFFFFFFll)
                    : (r < 0 ? -(s64)0x80000000ll : 0x7FFFFFFFll);
        }
    }
    return r;
}

/* Logical shift of accumulator s into d: 32 bits (guards cleared) or 40
 * under M40; CARRY gets the bit shifted out, 0 for no shift [ISA SFTL]. */
static void sftl_acc(C55x *c, int d, int s, int sw)
{
    int m40 = (ST1 & C55X_ST1_M40) != 0, bits = m40 ? 40 : 32, out = 0;
    u64 mask = m40 ? M40MASK : 0xFFFFFFFFull, v = c55x_ac(c, s) & mask, r = v;
    if (sw > 0) {
        out = sw <= bits ? (int)((v >> (bits - sw)) & 1) : 0;
        r = sw >= bits ? 0 : (v << sw) & mask;
    } else if (sw < 0) {
        out = -sw <= bits ? (int)((v >> (-sw - 1)) & 1) : 0;
        r = -sw >= bits ? 0 : v >> -sw;
    }
    if (out) {
        ST0 |= C55X_ST0_CARRY;
    } else {
        ST0 = (u16)(ST0 & ~C55X_ST0_CARRY);
    }
    set_ac(c, d, r);
}

/* Signed shift of accumulator s into d: the input is 40 bits under M40 or
 * C54CM, else bits 31-0 extended under SXMD [ISA SFTS]. */
static void sfts_acc(C55x *c, int d, int s, int sw)
{
    u64 v = c55x_ac(c, s);
    s64 x;
    if (ST1 & (C55X_ST1_M40 | C55X_ST1_C54CM)) {
        x = sx40(v);
    } else {
        x = (ST1 & C55X_ST1_SXMD) ? (s64)(s32)(u32)v : (s64)(u32)v;
    }
    set_ac(c, d, (u64)signed_shift(c, d, x, sw) & M40MASK);
}

/* SFTS / SFTL ACx, #SHIFTW[, ACy] */
static int i_sft_acc(C55x *c, Insn *in)
{
    int d = in->b[1] >> 6, s = (in->b[1] >> 4) & 3, sw = (s8)(u8)(in->b[2] << 2) >> 2;
    if ((in->b[1] & 0xF) == 7) {
        sftl_acc(c, d, s, sw);
    } else {
        sfts_acc(c, d, s, sw);
    }
    return 1;
}

/* SFTL / SFTS ACx, Tx[, ACy]: [HYP] Tx clamped to -32..31 */
static int i_sft_tx(C55x *c, Insn *in)
{
    int d = in->b[1] >> 6, s = (in->b[1] >> 4) & 3;
    int t = (s16)c->mmr[C55X_T0 + ((in->b[1] >> 2) & 3)];
    t = t < -32 ? -32 : t > 31 ? 31
                               : t;
    if (in->b[1] & 1) {
        sfts_acc(c, d, s, t);
    } else {
        sftl_acc(c, d, s, t);
    }
    return 1;
}

/* SFTL dst, #1 / #-1 (50h group) and SFTS dst, #1 / #-1 (44h group) */
static int i_sft1(C55x *c, Insn *in)
{
    int logical = (in->b[0] & 0xFE) == 0x50;
    int d = logical ? in->b[1] >> 4 : in->b[1] & 0xF;
    int sw = logical ? ((in->b[1] & 1) ? -1 : 1) : ((in->b[1] & 0x10) ? 1 : -1);
    if (d < 4) {
        if (logical) {
            sftl_acc(c, d, d, sw);
        } else {
            sfts_acc(c, d, d, sw);
        }
        return 1;
    }
    {
        u16 v = get_r16(c, d);
        if (logical) {
            int out = sw > 0 ? v >> 15 : v & 1;
            if (out) {
                ST0 |= C55X_ST0_CARRY;
            } else {
                ST0 = (u16)(ST0 & ~C55X_ST0_CARRY);
            }
            set_r16(c, d, (u16)(sw > 0 ? v << 1 : v >> 1));
        } else {
            set_r16(c, d, (u16)(sw > 0 ? (u16)(v << 1) : (u16)((s16)v >> 1)));
        }
        return 1;
    }
}

/* BFXTR / BFXPA k16, ACx, dst: pack the bits of ACx(15-0) the mask selects
 * toward the LSBs, or spread ACx's LSBs to them [ISA BFXTR, BFXPA] */
static int i_bitfield(C55x *c, Insn *in)
{
    u16 mask = imm16(in, 1), src = (u16)c55x_ac(c, in->b[3] & 3), r = 0;
    int d = in->b[3] >> 4, i, k = 0;
    for (i = 0; i < 16; i++) {
        if (mask & (1u << i)) {
            if (in->b[3] & 4) { /* BFXPA */
                r |= (u16)(((src >> k) & 1u) << i);
            } else {
                r |= (u16)(((src >> i) & 1u) << k);
            }
            k++;
        }
    }
    if (d < 4) {
        set_ac(c, d, r); /* [HYP] zero extended */
    } else {
        set_r16(c, d, r);
    }
    return 1;
}

/* ---- the MACs [TRM 2.10.2.8, 2.10.4.9; ISA MPY, MAC] ---- */

#define ST3_SMUL (1u << 1)
#define ST2_RDM  (1u << 10)

/* ACx(32-16) as a 17-bit multiplier input. */
static s32 ac_hi17(C55x *c, int n)
{
    s32 v = (s32)((c55x_ac(c, n) >> 16) & 0x1FFFF);
    return (v ^ 0x10000) - 0x10000;
}

/* The multiplier: 17 x 17 bits, doubled under FRCT, 18000h x 18000h
 * saturated under SMUL, FRCT and SATD. */
static s64 mul17(C55x *c, s32 a, s32 b)
{
    s64 p = (s64)a * b;
    if (ST1 & C55X_ST1_FRCT) {
        if ((ST3 & ST3_SMUL) && (ST1 & C55X_ST1_SATD) && a == -65536 && b == -65536) {
            return 0x7FFFFFFF;
        }
        p *= 2;
    }
    return p;
}

/* Rounding [TRM 2.10.3.x RDM]: to +infinity (RDM = 0) or to the nearest
 * (RDM = 1); [HYP] bits 15-0 kept under C54CM. */
static void round_ac(C55x *c, int d)
{
    s64 v = sx40(c55x_ac(c, d));
    u32 low = (u32)v & 0xFFFF;
    if (!(ST2 & ST2_RDM)) {
        v += 0x8000;
    } else if (low > 0x8000 || (low == 0x8000 && (v & 0x10000))) {
        v += 0x8000;
    }
    if (!(ST1 & C55X_ST1_C54CM)) {
        v &= ~(s64)0xFFFF;
    }
    set_ac(c, d, (u64)v & M40MASK);
}

/* ACy = acc + p (sub: acc - p) with the adder's overflow rules; acc NULL for
 * a plain product, which has its overflow detected per M40 if ovf. */
static void mac_store(C55x *c, int d, const s64 *acc, s64 p, int sub, int rnd, int ovf)
{
    if (acc) {
        d_addsub(c, d, *acc, p, sub);
    } else if (ovf) {
        d_addsub(c, d, 0, p, 0);
    } else {
        set_ac(c, d, (u64)p & M40MASK);
    }
    if (rnd) {
        round_ac(c, d);
    }
}

/* MPYK[R] K8 / K16, [ACx,] ACy and MACK[R] Tx, K8 / K16, [ACx,] ACy */
static int i_mpyk(C55x *c, Insn *in)
{
    int at = in->b[0] == 0x79 ? 3 : 2, b = in->b[at];
    int s = b >> 6, d = (b >> 4) & 3, t = (b >> 2) & 3, rnd = b & 1;
    s32 k = in->b[0] == 0x79 ? (s16)imm16(in, 1) : (s8)in->b[1];
    if (b & 2) { /* MACK: ACy = ACx + Tx * K */
        s64 acc = sx40(c55x_ac(c, s));
        mac_store(c, d, &acc, mul17(c, (s16)c->mmr[C55X_T0 + t], k), 0, rnd, 1);
    } else {
        mac_store(c, d, NULL, mul17(c, ac_hi17(c, s), k), 0, rnd, 0);
    }
    return 1;
}

/* SQA / SQS / MPY / SQR [ACx,] ACy */
static int i_mpy_acc(C55x *c, Insn *in)
{
    int d = in->b[1] >> 6, s = (in->b[1] >> 4) & 3, op = (in->b[1] >> 1) & 7, rnd = in->b[1] & 1;
    s64 acc = sx40(c55x_ac(c, d));
    switch (op) {
    case 1:
        mac_store(c, d, &acc, mul17(c, ac_hi17(c, s), ac_hi17(c, s)), 0, rnd, 1);
        return 1;
    case 2:
        mac_store(c, d, &acc, mul17(c, ac_hi17(c, s), ac_hi17(c, s)), 1, rnd, 1);
        return 1;
    case 3:
        mac_store(c, d, NULL, mul17(c, ac_hi17(c, d), ac_hi17(c, s)), 0, rnd, 1);
        return 1;
    case 4:
        mac_store(c, d, NULL, mul17(c, ac_hi17(c, s), ac_hi17(c, s)), 0, rnd, 1);
        return 1;
    default:
        return unmodelled(c, in, "this form");
    }
}

/* MAC[R] ACx, Tx, ACy / MAS[R] Tx, [ACx,] ACy (56h); MPY[R] Tx, [ACx,] ACy /
 * MAC[R] ACy, Tx, ACx, ACy (58h) */
static int i_mac_tx(C55x *c, Insn *in)
{
    int d = in->b[1] >> 6, s = (in->b[1] >> 4) & 3, t = (in->b[1] >> 2) & 3;
    int alt = (in->b[1] >> 1) & 1, rnd = in->b[1] & 1;
    s32 tx = (s16)c->mmr[C55X_T0 + t];
    s64 acc;
    if ((in->b[0] & 0xFE) == 0x56) {
        acc = sx40(c55x_ac(c, d));
        mac_store(c, d, &acc, mul17(c, ac_hi17(c, s), tx), alt, rnd, 1);
    } else if (!alt) {
        mac_store(c, d, NULL, mul17(c, ac_hi17(c, s), tx), 0, rnd, 1);
    } else {
        acc = sx40(c55x_ac(c, s));
        mac_store(c, d, &acc, mul17(c, ac_hi17(c, d), tx), 0, rnd, 1);
    }
    return 1;
}

/* The Smem multiplies (D2h-D5h, F8h): the memory operand signed, both
 * operands unsigned in MPYMU [HYP]; U (T3 = Smem) loads T3 with it. */
static int i_mpym(C55x *c, Insn *in)
{
    int k = in->b[0] == 0xF8, b = in->b[k ? 3 : 2], u3, rnd, d, s, op;
    s32 x, y;
    s64 acc;
    u16 v;
    if (!smem_rd(c, in, &v)) {
        return 0;
    }
    u3 = k ? (b >> 1) & 1 : b >> 7;
    rnd = k ? b & 1 : (b >> 6) & 1;
    x = (s16)v;
    if (u3) {
        c->mmr[C55X_T0 + 3] = v;
    }
    if (k) { /* MPYMK Smem, K8, ACx / MACMK Smem, K8, [ACx,] ACy */
        d = (b >> 4) & 3;
        s = b >> 6;
        y = (s8)in->b[2];
        if (b & 4) {
            acc = sx40(c55x_ac(c, s));
            mac_store(c, d, &acc, mul17(c, x, y), 0, rnd, 1);
        } else {
            mac_store(c, d, NULL, mul17(c, x, y), 0, rnd, 1);
        }
        return 1;
    }
    d = (b >> 4) & 3;
    s = b & 3;
    op = (b >> 2) & 3;
    switch (in->b[0]) {
    case 0xD2: /* MACM / MASM Smem, [ACx,] ACy; SQAM / SQSM */
        if (op < 2) {
            acc = sx40(c55x_ac(c, d));
            mac_store(c, d, &acc, mul17(c, x, ac_hi17(c, s)), op, rnd, 1);
        } else {
            acc = sx40(c55x_ac(c, s));
            mac_store(c, d, &acc, mul17(c, x, x), op - 2, rnd, 1);
        }
        return 1;
    case 0xD3:
        if (op == 0) { /* MPYM Smem, [ACx,] ACy */
            mac_store(c, d, NULL, mul17(c, x, ac_hi17(c, s)), 0, rnd, 1);
        } else if (op == 2) { /* SQRM Smem, ACx */
            mac_store(c, d, NULL, mul17(c, x, x), 0, rnd, 1);
        } else if (op == 3 && (b & 8)) { /* MPYMU */
            y = c->mmr[C55X_T0 + s];
            mac_store(c, d, NULL, mul17(c, (s32)v, y), 0, rnd, 1);
        } else if (op & 1) { /* MPYM Smem, Tx, ACx */
            y = (s16)c->mmr[C55X_T0 + s];
            mac_store(c, d, NULL, mul17(c, x, y), 0, rnd, 1);
        } else {
            return unmodelled(c, in, "this form");
        }
        return 1;
    default: /* D4h MACM / D5h MASM Smem, Tx, [ACx,] ACy */
        y = (s16)c->mmr[C55X_T0 + ((b >> 2) & 3)];
        acc = sx40(c55x_ac(c, s));
        mac_store(c, d, &acc, mul17(c, x, y), in->b[0] == 0xD5, rnd, 1);
        return 1;
    }
}

/* The register-pair moves: the first register to or from the Lmem MSW,
 * the next one to or from the other word [ISA MOV pair]. HI() is bits
 * 31-16 (loads: low bits 0, sign extended per SXMD), LO() bits 15-0
 * (loads: extended per SXMD); TAx: T0-T3, AR0-AR7. */
static int i_mov_pair(C55x *c, Insn *in)
{
    int r = in->b[2] >> 4, load = in->b[0] == 0xED, k;
    int form = load ? (in->b[2] >> 1) & 7 : in->b[2] & 0xF;
    u32 a, v;
    int io;
    if (!smem_ea(c, in, 2, &a, &io)) {
        return 0;
    }
    if (!load) {
        u16 w[2];
        for (k = 0; k < 2; k++) {
            if (form == 0xC) {
                w[k] = get_r16(c, r + k);
            } else {
                u64 ac = c55x_ac(c, (r & 3) + k);
                w[k] = (u16)(form == 0xE ? ac >> 16 : ac);
            }
        }
        return wr32(c, a, io, ((u32)w[0] << 16) | w[1]);
    }
    if (!rd32(c, a, io, &v)) {
        return 0;
    }
    for (k = 0; k < 2; k++) {
        u16 w = (u16)(k ? v : v >> 16);
        if (form == 7) {
            set_r16(c, r + k, w);
        } else {
            s64 x = d_ext16(c, w);
            if (form == 5) {
                x *= 65536;
            }
            set_ac(c, (r & 3) + k, (u64)x & M40MASK);
        }
    }
    return 1;
}

/* EXP ACx, Tx and MANT ACx, ACy :: NEXP ACx, Tx: n = the left shifts that
 * align ACx on a signed 40-bit value; EXP gives n - 8, NEXP 8 - n, MANT
 * the shifted ACx; ACx = 0 gives 0 [ISA EXP, MANT::NEXP] */
static int i_exp(C55x *c, Insn *in)
{
    int s = (in->b[1] >> 4) & 3, t = (in->b[2] >> 4) & 3, n = 0;
    s64 v = sx40(c55x_ac(c, s));
    if (v) {
        while (n < 39 && ((v >> (38 - n)) & 1) == ((v >> 39) & 1)) {
            n++;
        }
    }
    if (in->b[1] & 1) {
        c->mmr[C55X_T0 + t] = (u16)(v ? 8 - n : 0);
        set_ac(c, in->b[1] >> 6, (u64)(v * ((s64)1 << n)) & M40MASK);
    } else {
        c->mmr[C55X_T0 + t] = (u16)(v ? n - 8 : 0);
    }
    return 1;
}

/* BSET / BCLR / BTSTP / BNOT / BTST Baddr, src: register-bit addressing
 * [TRM 6.3.3]: a direct @bitoffset, or the bit number an AR indirect mode
 * forms (its 16 low bits [HYP]) */
static int i_regbit(C55x *c, Insn *in)
{
    int r = in->b[2] >> 4, op = (in->b[2] >> 1) & 7, bits = r < 4 ? 40 : 16, n;
    u64 v = r < 4 ? c55x_ac(c, r) : get_r16(c, r);
    if (in->smem & 1) {
        u32 a;
        int io;
        if (!smem_ea(c, in, 1, &a, &io)) {
            return 0;
        }
        n = (int)(a & 0xFFFF);
    } else {
        n = in->smem >> 1;
    }
    if (n >= bits || (op == 2 && n + 1 >= bits)) {
        return unmodelled(c, in, "a bit beyond the register");
    }
    switch (op) {
    case 0:
        v |= 1ull << n;
        break;
    case 1:
        v &= ~(1ull << n);
        break;
    case 2: /* BTSTP: TC1 = bit n, TC2 = bit n + 1 */
        set_tc(c, 0, (int)((v >> n) & 1));
        set_tc(c, 1, (int)((v >> (n + 1)) & 1));
        return 1;
    case 3:
        v ^= 1ull << n;
        break;
    default:
        set_tc(c, in->b[2] & 1, (int)((v >> n) & 1));
        return 1;
    }
    if (r < 4) {
        set_ac(c, r, v);
    } else {
        set_r16(c, r, (u16)v);
    }
    return 1;
}

/* MOV -k4, dst */
static int i_mov_mk4(C55x *c, Insn *in)
{
    int d = in->b[1] & 0xF;
    s64 v = -(s64)(in->b[1] >> 4);
    if (d < 4) {
        set_ac(c, d, (u64)v & M40MASK);
    } else {
        set_r16(c, d, (u16)v);
    }
    return 1;
}

/* MAX / MIN [src,] dst [ISA MAX, MIN] */
static int i_maxmin(C55x *c, Insn *in)
{
    int s = in->b[1] >> 4, d = in->b[1] & 0xF, max = (in->b[0] & 0xFE) == 0x2E;
    if (d < 4) {
        int m40 = (ST1 & C55X_ST1_M40) != 0;
        s64 sv = d_src(c, s), dv = sx40(c55x_ac(c, d)), sc = sv, dc = dv;
        if (ST1 & C55X_ST1_C54CM) {
            return unmodelled(c, in, "C54CM = 1");
        }
        if (!m40) {
            sc = (s32)(u32)sv;
            dc = (s32)(u32)dv;
        }
        if (max ? sc > dc : sc < dc) {
            ST0 = (u16)(ST0 & ~C55X_ST0_CARRY);
            set_ac(c, d, (u64)sv & M40MASK);
        } else {
            ST0 |= C55X_ST0_CARRY;
        }
        return 1;
    }
    {
        s16 sv = (s16)get_r16(c, s), dv = (s16)get_r16(c, d);
        if (max ? sv > dv : sv < dv) {
            set_r16(c, d, (u16)sv);
        }
        return 1;
    }
}

/* ABS [src,] dst [ISA ABS] */
static int i_abs(C55x *c, Insn *in)
{
    int s = in->b[1] >> 4, d = in->b[1] & 0xF;
    if (d < 4) {
        s64 v = d_src(c, s);
        int neg = (ST1 & (C55X_ST1_M40 | C55X_ST1_C54CM)) ? v < 0 : ((v >> 31) & 1);
        if (neg) {
            d_addsub(c, d, 0, v, 1);
        } else {
            set_ac(c, d, (u64)v & M40MASK);
        }
        if (c55x_ac(c, d) == 0) {
            ST0 |= C55X_ST0_CARRY;
        } else {
            ST0 = (u16)(ST0 & ~C55X_ST0_CARRY);
        }
        return 1;
    }
    {
        u16 v = get_r16(c, s);
        set_r16(c, d, (v & 0x8000) ? a_addsub(c, 0, v, 1) : v);
        return 1;
    }
}

/* AND/OR/XOR ACx << #SHIFTW[, ACy] (logical shift, zero extended; 40 bits
 * under M40 or C54CM, else 32 with the guard bits cleared) and ADD/SUB
 * ACx << #SHIFTW, ACy (signed shift) [ISA OR, ADD] */
static int i_acc_shiftw(C55x *c, Insn *in)
{
    int d = in->b[1] >> 6, s = (in->b[1] >> 4) & 3, op = in->b[1] & 0xF;
    int sw = (s8)(u8)(in->b[2] << 2) >> 2;
    int wide = (ST1 & (C55X_ST1_M40 | C55X_ST1_C54CM)) != 0;
    u64 v = c55x_ac(c, s);
    if (op <= 2) {
        u64 mask = wide ? M40MASK : 0xFFFFFFFFull;
        v &= mask;
        v = sw >= 0 ? (sw >= 40 ? 0 : (v << sw) & mask) : v >> -sw;
        logic_to(c, d, c55x_ac(c, d), v, op);
        return 1;
    }
    {
        s64 x = wide ? sx40(v)
                     : ((ST1 & C55X_ST1_SXMD) ? (s64)(s32)(u32)v : (s64)(u32)v);
        x = sw >= 0 ? x * ((s64)1 << sw) : x >> -sw;
        d_addsub(c, d, sx40(c55x_ac(c, d)), x, op == 4);
        return 1;
    }
}

/* ADD/SUB/MOV [uns(]Smem[)] << #SHIFTW, [ACx,] ACy */
static int i_smem_shiftw(C55x *c, Insn *in)
{
    int sw = (s8)(u8)(in->b[2] << 2) >> 2, s = in->b[3] >> 6, d = (in->b[3] >> 4) & 3;
    int op = (in->b[3] >> 2) & 3;
    u16 m;
    s64 x;
    if (!smem_rd(c, in, &m)) {
        return 0;
    }
    x = (in->b[2] & 0x80) ? (s64)m : d_ext16(c, m);
    if (op == 2) {
        set_ac(c, d, (u64)signed_shift(c, d, x, sw) & M40MASK);
        return 1;
    }
    if (op == 3) {
        return unmodelled(c, in, "this form");
    }
    d_addsub(c, d, sx40(c55x_ac(c, s)), sw >= 0 ? x * ((s64)1 << sw) : x >> -sw, op == 1);
    return 1;
}

typedef struct
{
    const char *bits;
    Handler fn;
} HandlerOf;

/* By the opcode's bit pattern in c55x_ops.h. */
static const HandlerOf handlers[] = {
    { "0010000E", i_nop },
    { "0100011Ekkkk0000", i_bitst },
    { "0100011Ekkkk0001", i_bitst },
    { "0100011Ekkkk0010", i_bitst },
    { "0100011Ekkkk0011", i_bitst },
    { "0100011Ekkkk0100", i_bitst },
    { "0100011Ekkkk0101", i_bitst },
    { "0100011Ekkkk0110", i_bitst },
    { "0100011Ekkkk0111", i_bitst },
    { "11100110AAAAAAAIKKKKKKKK", i_mov_k8_smem },
    { "11101100AAAAAAAIXDDD1110", i_amar_x },
    { "01111000kkkkkkkkkkkkkkkkxxx0000x", i_mov_k16_78 },
    { "01111000kkkkkkkkkkkkkkkkxxx0001x", i_mov_k16_78 },
    { "01111000kkkkkkkkkkkkkkkkxxx0010x", i_mov_k16_78 },
    { "01111000kkkkkkkkkkkkkkkkxxx0011x", i_mov_k16_78 },
    { "01111000kkkkkkkkkkkkkkkkxxx0100x", i_mov_k16_78 },
    { "01111000kkkkkkkkkkkkkkkkxxx0101x", i_mov_k16_78 },
    { "01111000kkkkkkkkkkkkkkkkxxx0110x", i_mov_k16_78 },
    { "01111000kkkkkkkkkkkkkkkkxxx0111x", i_mov_k16_78 },
    { "01111000kkkkkkkkkkkkkkkkxxx1000x", i_mov_k16_78 },
    { "01110110KKKKKKKKKKKKKKKKFDDD10xx", i_mov_k16_dst },
    { "01111011KKKKKKKKKKKKKKKKFDDDFSSS", i_addsub_k16 },
    { "01111100KKKKKKKKKKKKKKKKFDDDFSSS", i_addsub_k16 },
    { "0010001EFSSSFDDD", i_mov_src_dst },
    { "0011110EkkkkFDDD", i_mov_k4_dst },
    { "10010000XSSSXDDD", i_mov_x },
    { "11110100AAAAAAAIkkkkkkkkkkkkkkkk", i_logic_k16_smem },
    { "11110101AAAAAAAIkkkkkkkkkkkkkkkk", i_logic_k16_smem },
    { "11110110AAAAAAAIkkkkkkkkkkkkkkkk", i_logic_k16_smem },
    { "11111011AAAAAAAIKKKKKKKKKKKKKKKK", i_mov_k16_smem },
    { "1010FDDDAAAAAAAI", i_mov_smem_dst },
    { "1100FSSSAAAAAAAI", i_mov_src_smem },
    { "0000011ELLLLLLLLLLLLLLLL", i_b },
    { "01101010PPPPPPPPPPPPPPPPPPPPPPPP", i_b },
    { "0000100ELLLLLLLLLLLLLLLL", i_call },
    { "01101100PPPPPPPPPPPPPPPPPPPPPPPP", i_call },
    { "0000010ExCCCCCCCLLLLLLLL", i_bcc },
    { "01100llllCCCCCCC", i_bcc },
    { "01101101xCCCCCCCLLLLLLLLLLLLLLLL", i_bcc },
    { "01101000xCCCCCCCPPPPPPPPPPPPPPPPPPPPPPPP", i_bcc },
    { "0100100Exxxxx100", i_ret },
    { "0000001ExCCCCCCCxxxxxxxx", i_retcc },
    { "10000000XXXMMMYYYMMM00xx", i_mov_xy },
    { "10000000XXXMMMYYYMMM01xx", i_mov_xy },
    { "0010010EFSSSFDDD", i_addsub_rr },
    { "0010011EFSSSFDDD", i_addsub_rr },
    { "0100000EkkkkFDDD", i_addsub_k4 },
    { "0100001EkkkkFDDD", i_addsub_k4 },
    { "11010110AAAAAAAIFDDDFSSS", i_addsub_smem },
    { "11010111AAAAAAAIFDDDFSSS", i_addsub_smem },
    { "11011000AAAAAAAIFDDDFSSS", i_addsub_smem },
    { "11110111AAAAAAAIKKKKKKKKKKKKKKKK", i_add_k16_smem },
    { "01110000KKKKKKKKKKKKKKKKSSDDSHFT", i_addsub_k16_shift },
    { "01110001KKKKKKKKKKKKKKKKSSDDSHFT", i_addsub_k16_shift },
    { "01111010KKKKKKKKKKKKKKKKSSDD000x", i_addsub_k16_shift },
    { "01111010KKKKKKKKKKKKKKKKSSDD001x", i_addsub_k16_shift },
    { "01111010KKKKKKKKKKKKKKKKxxDD101x", i_mov_k16_shift },
    { "01110101KKKKKKKKKKKKKKKKxxDDSHFT", i_mov_k16_shift },
    { "0010100EFSSSFDDD", i_logic_rr },
    { "0010101EFSSSFDDD", i_logic_rr },
    { "0010110EFSSSFDDD", i_logic_rr },
    { "0001100EkkkkkkkkFDDDFSSS", i_logic_k8 },
    { "0001101EkkkkkkkkFDDDFSSS", i_logic_k8 },
    { "0001110EkkkkkkkkFDDDFSSS", i_logic_k8 },
    { "01111101kkkkkkkkkkkkkkkkFDDDFSSS", i_logic_k16 },
    { "01111110kkkkkkkkkkkkkkkkFDDDFSSS", i_logic_k16 },
    { "01111111kkkkkkkkkkkkkkkkFDDDFSSS", i_logic_k16 },
    { "01110010kkkkkkkkkkkkkkkkSSDDSHFT", i_logic_k16_shift },
    { "01110011kkkkkkkkkkkkkkkkSSDDSHFT", i_logic_k16_shift },
    { "01110100kkkkkkkkkkkkkkkkSSDDSHFT", i_logic_k16_shift },
    { "11011001AAAAAAAIFDDDFSSS", i_logic_smem },
    { "11011010AAAAAAAIFDDDFSSS", i_logic_smem },
    { "11011011AAAAAAAIFDDDFSSS", i_logic_smem },
    { "0011011EFSSSFDDD", i_not },
    { "0011010EFSSSFDDD", i_neg },
    { "0001001EFSSScc00FDDDxuxt", i_cmp_rr },
    { "11110000AAAAAAAIKKKKKKKKKKKKKKKK", i_cmp_smem_k16 },
    { "11110001AAAAAAAIKKKKKKKKKKKKKKKK", i_cmp_smem_k16 },
    { "11100000AAAAAAAIFSSSxxxt", i_btst },
    { "0001000ExxSS1000xxddxxxx", i_exp },
    { "11101011AAAAAAAIFSSS1100", i_mov_pair },
    { "11101011AAAAAAAIxxSS1110", i_mov_pair },
    { "11101011AAAAAAAIxxSS1111", i_mov_pair },
    { "11101101AAAAAAAIxxDD101x", i_mov_pair },
    { "11101101AAAAAAAIxxDD110x", i_mov_pair },
    { "11101101AAAAAAAIFDDD111x", i_mov_pair },
    { "0001000EDDSS1001xxddxxxx", i_exp },
    { "100101010xxkkkkk", i_intr },
    { "100101011xxkkkkk", i_intr },
    { "0100100Exxxxx101", i_reti },
    { "11010010AAAAAAAIU%DD00SS", i_mpym },
    { "11010010AAAAAAAIU%DD01SS", i_mpym },
    { "11010010AAAAAAAIU%DD10SS", i_mpym },
    { "11010010AAAAAAAIU%DD11SS", i_mpym },
    { "11010011AAAAAAAIU%DD00SS", i_mpym },
    { "11010011AAAAAAAIU%DD10xx", i_mpym },
    { "11010011AAAAAAAIU%DDu1ss", i_mpym },
    { "11010100AAAAAAAIU%DDssSS", i_mpym },
    { "11010101AAAAAAAIU%DDssSS", i_mpym },
    { "11111000AAAAAAAIKKKKKKKKxxDDx0U%", i_mpym },
    { "11111000AAAAAAAIKKKKKKKKSSDDx1U%", i_mpym },
    { "11011110AAAAAAAISSDD0011", i_subc },
    { "11110010AAAAAAAIkkkkkkkkkkkkkkkk", i_band },
    { "11110011AAAAAAAIkkkkkkkkkkkkkkkk", i_band },
    { "11011100AAAAAAAIkkkkxx00", i_btst_k4 },
    { "11011100AAAAAAAIkkkkxx01", i_btst_k4 },
    { "11100011AAAAAAAIkkkk000x", i_bit_mem },
    { "11100011AAAAAAAIkkkk001x", i_bit_mem },
    { "11100011AAAAAAAIkkkk010x", i_bit_mem },
    { "11100011AAAAAAAIkkkk011x", i_bit_mem },
    { "11100011AAAAAAAIkkkk100x", i_bit_mem },
    { "11100011AAAAAAAIkkkk101x", i_bit_mem },
    { "11100011AAAAAAAIFSSS1100", i_bit_mem },
    { "11100011AAAAAAAIFSSS1101", i_bit_mem },
    { "11100011AAAAAAAIFSSS111x", i_bit_mem },
    { "01101111FSSSccxuKKKKKKKKLLLLLLLL", i_bcc_relop },
    { "11111100AAAAAAAILLLLLLLLLLLLLLLL", i_bcc_ar },
    { "0100101E0LLLLLLL", i_4a },
    { "0100101E1lllllll", i_4a },
    { "01101110xCCCCCCCLLLLLLLLLLLLLLLL", i_callcc },
    { "01101001xCCCCCCCPPPPPPPPPPPPPPPPPPPPPPPP", i_callcc },
    { "10010001xxxxxxSS", i_call_ac },
    { "10010010xxxxxxSS", i_call_ac },
    { "11101101AAAAAAAIXDDD1111", i_mov_lmem_x },
    { "11101011AAAAAAAIXSSS0101", i_mov_lmem_x },
    { "11101101AAAAAAAIxxDD100g", i_mov_lmem_ac },
    { "11101101AAAAAAAISSDD000n", i_addsub_lmem },
    { "11101101AAAAAAAISSDD001n", i_addsub_lmem },
    { "11101101AAAAAAAISSDD010x", i_addsub_lmem },
    { "11101011AAAAAAAIxxSS10x0", i_mov_ac_lmem },
    { "11101011AAAAAAAIxxxx0100", i_mov_reta },
    { "11101101AAAAAAAIxxxx011x", i_mov_reta },
    { "101100DDAAAAAAAI", i_mov_smem_hi },
    { "101111SSAAAAAAAI", i_mov_hi_smem },
    { "11011111AAAAAAAIxxDD010u", i_mov_uns_smem },
    { "11011111AAAAAAAISSDD110u", i_addsub_uns_smem },
    { "11011111AAAAAAAISSDD111u", i_addsub_uns_smem },
    { "0101001EFSSS00DD", i_mov_ta_hi },
    { "0100010E00SSFDDD", i_mov_44 },
    { "0100010E1000FDDD", i_mov_44 },
    { "0100010E1001FDDD", i_mov_44 },
    { "0100010E1010FDDD", i_mov_44 },
    { "0100010E1100FDDD", i_mov_44 },
    { "0100010E1101FDDD", i_mov_44 },
    { "0100010E1110FDDD", i_mov_44 },
    { "0101001EFSSS1000", i_mov_ta_reg },
    { "0101001EFSSS1001", i_mov_ta_reg },
    { "0101001EFSSS1010", i_mov_ta_reg },
    { "0101001EFSSS1100", i_mov_ta_reg },
    { "0101001EFSSS1101", i_mov_ta_reg },
    { "0101001EFSSS1110", i_mov_ta_reg },
    { "0001011Ekkkkkkkkkkkk0100", i_mov_k12 },
    { "0001011Ekkkkkkkkkkkk0101", i_mov_k12 },
    { "0001011Ekkkkkkkkkkkk0110", i_mov_k12 },
    { "0001011Ekkkkkkkkkkkk1000", i_mov_k12 },
    { "0001011Ekkkkkkkkkkkk1001", i_mov_k12 },
    { "0001011Ekkkkkkkkkkkk1010", i_mov_k12 },
    { "0001011Exxxkkkkkkkkk0011", i_mov_k12 },
    { "0001011Exxxxxkkkkkkk0000", i_mov_k12 },
    { "01110111DDDDDDDDDDDDDDDDFDDDxxxx", i_amov_d16 },
    { "0001010EFSSSxxxxFDDD0000", i_aadd },
    { "0001010EFSSSxxxxFDDD0001", i_aadd },
    { "0001010EFSSSxxxxFDDD0010", i_aadd },
    { "0001010EPPPPPPPPFDDD0100", i_aadd },
    { "0001010EPPPPPPPPFDDD0101", i_aadd },
    { "0001010EPPPPPPPPFDDD0110", i_aadd },
    { "0001010EFSSSxxxxFDDD1000", i_aadd },
    { "0001010EFSSSxxxxFDDD1001", i_aadd },
    { "0001010EFSSSxxxxFDDD1010", i_aadd },
    { "0001010EPPPPPPPPFDDD1100", i_aadd },
    { "0001010EPPPPPPPPFDDD1101", i_aadd },
    { "0001010EPPPPPPPPFDDD1110", i_aadd },
    { "0100111EKKKKKKKK", i_aadd_sp },
    { "10110100AAAAAAAI", i_amar },
    { "0011100EFSSSFDDD", i_pshpop2 },
    { "0011101EFSSSFDDD", i_pshpop2 },
    { "0101000EFDDDx010", i_50 },
    { "0101000EFSSSx110", i_50 },
    { "0101000EXDDD0100", i_50 },
    { "0101000EXSSS0101", i_50 },
    { "0101000ExxDDx011", i_50 },
    { "0101000ExxSSx111", i_50 },
    { "10110101AAAAAAAI", i_psh_smem },
    { "10110111AAAAAAAI", i_psh_smem },
    { "10111011AAAAAAAI", i_pop_smem },
    { "10111000AAAAAAAI", i_pop_smem },
    { "0100110Ekkkkkkkk", i_rpt },
    { "0100100Exxxxx000", i_rpt_csr },
    { "0100100EFSSSx001", i_rpt_csr },
    { "0100100Ekkkkx010", i_rpt_csr },
    { "0100100Ekkkkx011", i_rpt_csr },
    { "0000110Ekkkkkkkkkkkkkkkk", i_rpt },
    { "0000000ExCCCCCCCkkkkkkkk", i_rpt },
    { "0000111Ellllllllllllllll", i_rptb },
    { "100101100CCCCCCC", i_xcc },
    { "100101101CCCCCCC", i_xcc },
    { "100111100CCCCCCC", i_xcc },
    { "100111101CCCCCCC", i_xcc },
    { "100111110CCCCCCC", i_xcc },
    { "100111111CCCCCCC", i_xcc },
    { "0001000EDDSS0101xxSHIFTW", i_sft_acc },
    { "0101110EDDSSss00", i_sft_tx },
    { "0101110EDDSSss01", i_sft_tx },
    { "0101000EFDDDx000", i_sft1 },
    { "0101000EFDDDx001", i_sft1 },
    { "0100010E01x0FDDD", i_sft1 },
    { "0100010E01x1FDDD", i_sft1 },
    { "0011111EkkkkFDDD", i_mov_mk4 },
    { "11101100AAAAAAAIFSSS000x", i_regbit },
    { "11101100AAAAAAAIFSSS001x", i_regbit },
    { "11101100AAAAAAAIFSSS010x", i_regbit },
    { "11101100AAAAAAAIFSSS011x", i_regbit },
    { "11101100AAAAAAAIFSSS100t", i_regbit },
    { "0001111EKKKKKKKKSSDDxx0%", i_mpyk },
    { "0001111EKKKKKKKKSSDDss1%", i_mpyk },
    { "01111001KKKKKKKKKKKKKKKKSSDDxx0%", i_mpyk },
    { "01111001KKKKKKKKKKKKKKKKSSDDss1%", i_mpyk },
    { "0101010EDDSS001%", i_mpy_acc },
    { "0101010EDDSS010%", i_mpy_acc },
    { "0101010EDDSS011%", i_mpy_acc },
    { "0101010EDDSS100%", i_mpy_acc },
    { "0101011EDDSSss0%", i_mac_tx },
    { "0101011EDDSSss1%", i_mac_tx },
    { "0101100EDDSSss0%", i_mac_tx },
    { "0101100EDDSSss1%", i_mac_tx },
    { "01110110kkkkkkkkkkkkkkkkFDDD00SS", i_bitfield },
    { "01110110kkkkkkkkkkkkkkkkFDDD01SS", i_bitfield },
    { "0010111EFSSSFDDD", i_maxmin },
    { "0011000EFSSSFDDD", i_maxmin },
    { "0011001EFSSSFDDD", i_abs },
    { "11111001AAAAAAAIuxSHIFTWSSDD00xx", i_smem_shiftw },
    { "0001000EDDSS0000xxSHIFTW", i_acc_shiftw },
    { "0001000EDDSS0001xxSHIFTW", i_acc_shiftw },
    { "0001000EDDSS0010xxSHIFTW", i_acc_shiftw },
    { "0001000EDDSS0011xxSHIFTW", i_acc_shiftw },
    { "0001000EDDSS0100xxSHIFTW", i_acc_shiftw },
    { "11111001AAAAAAAIuxSHIFTWSSDD01xx", i_smem_shiftw },
    { "11111001AAAAAAAIuxSHIFTWxxDD10xx", i_smem_shiftw },
    { "0001000EDDSS0111xxSHIFTW", i_sft_acc },
};

static void build_index(void)
{
    static int built;
    int b, i, n = 0, h;
    if (built) {
        return;
    }
    /* per first byte, the matching opcodes, the most specific first */
    for (b = 0; b < 256; b++) {
        first[b] = n;
        for (i = 0; i < NOPS; i++) {
            u8 m0 = (u8)(ops[i].mask >> 40), v0 = (u8)(ops[i].val >> 40);
            if (((u8)b & m0) == v0 && n < (int)(sizeof by_first / sizeof by_first[0])) {
                int j = n++;
                while (j > first[b] &&
                       popcount64(ops[by_first[j - 1]].mask) < popcount64(ops[i].mask)) {
                    by_first[j] = by_first[j - 1];
                    j--;
                }
                by_first[j] = (short)i;
            }
        }
    }
    first[256] = n;
    for (i = 0; i < NOPS; i++) {
        for (h = 0; h < (int)(sizeof handlers / sizeof handlers[0]); h++) {
            if (!strcmp(handlers[h].bits, ops[i].bits)) {
                handler_of[i] = handlers[h].fn;
            }
        }
    }
    built = 1;
}

/* ---- running ---- */

void c55x_init(C55x *c, u16 *ram, const u8 *flash, u32 flash_size)
{
    memset(c, 0, sizeof *c);
    c->ram = ram;
    c->flash = flash;
    c->flash_size = flash_size;
    /* hardware reset values [TRM Figure 2-16, 2.8.1]; MPNMC (ST3_55 bit 6)
     * comes from pins: [HYP] 0, the boot ROM enabled */
    c->mmr[C55X_ST0] = 0x3800;
    c->mmr[C55X_ST1] = 0x2920;
    c->mmr[C55X_ST2] = 0x7000;
    c->mmr[C55X_ST3] = 0x1C00;
    c->mmr[C55X_IVPD] = 0xFFFF;
    c->mmr[C55X_IVPH] = 0xFFFF;
    c->watch = C55X_NO_PC;
    c->idle_next = ~(u64)0;
    build_index();
}

int c55x_reset_to(C55x *c, u32 vec)
{
    u8 b[4];
    int k;
    for (k = 0; k < 4; k++) {
        if (!pbyte(c, vec + (u32)k, &b[k])) {
            return stop(c, C55X_STOP_BUS, "reset vector at %06X outside the modelled memory",
                        (unsigned)vec);
        }
    }
    if (((b[0] >> 4) & 3) != 0) {
        c->pc = ((u32)b[1] << 16) | ((u32)b[2] << 8) | b[3];
        return stop(c, C55X_STOP_UNMODELLED, "stack configuration %d not modelled",
                    (b[0] >> 4) & 3);
    }
    c->fast_return = 1;
    c->pc = ((u32)b[1] << 16) | ((u32)b[2] << 8) | b[3];
    return 1;
}

/* The instruction after in is its parallel partner: it has its
 * parallel-enable bit set (XCC's 9Fh form included), or in is a form that
 * names its partner as the next instruction (XCC 96h; AADD/AMOV/ASUB with
 * bit 3 of the last byte set [HYP]). An XCC 9Eh after it controls it. */
static int pairs_with(const Insn *in, const Insn *next)
{
    if (par_bit(next) || next->b[0] == 0x9F || next->b[0] == 0x9E) {
        return 1;
    }
    if (in->b[0] == 0x96) {
        return 1;
    }
    return (in->b[0] & 0xFE) == 0x14 && (in->b[2] & 0x08);
}

static int quiet_decode(C55x *c, u32 pc, Insn *in)
{
    int saved = c->stopped, ok;
    c->stopped = C55X_STOP_UNMODELLED; /* stop() then keeps why as it is */
    ok = decode(c, pc, in) && in->op;
    c->stopped = saved;
    return ok;
}

/* What a skipped instruction still does under XCCPART: its address phase
 * (pointer modifications, and the address-unit instructions). */
static int address_phase(C55x *c, Insn *in)
{
    const char *syn = in->op->syn;
    u32 a;
    int io;
    if (!strncmp(syn, "AADD", 4) || !strncmp(syn, "ASUB", 4) || !strncmp(syn, "AMOV", 4) ||
        !strncmp(syn, "AMAR", 4)) {
        return in->fn(c, in);
    }
    if (strstr(syn, "Xmem") || strstr(syn, "Cmem")) {
        return unmodelled(c, in, "XCCPART over dual-operand addressing");
    }
    if (in->smem >= 0) {
        return smem_ea(c, in, strstr(syn, "Lmem") ? 2 : 1, &a, &io);
    }
    return 1;
}

static int run_or_skip(C55x *c, Insn *in, int skip)
{
    if (skip == 1) {
        return 1;
    }
    return skip == 2 ? address_phase(c, in) : in->fn(c, in);
}

/* The block-repeat loops at the end of an instruction (pair) from start to
 * end [ISA RPTB]. */
static void block_repeat(C55x *c, u32 start, u32 end)
{
    int k;
    u32 rsa, rea;
    if (!(ST1 & C55X_ST1_BRAF)) {
        c->loops = 0; /* cleared by software */
        return;
    }
    if (!c->loops) {
        return;
    }
    k = (c->loops & 2) ? 1 : 0;
    rsa = ((u32)c->mmr[k ? C55X_RSA1H : C55X_RSA0H] << 16) | c->mmr[k ? C55X_RSA1L : C55X_RSA0L];
    rea = ((u32)c->mmr[k ? C55X_REA1H : C55X_REA0H] << 16) | c->mmr[k ? C55X_REA1L : C55X_REA0L];
    if (c->pc != end) {
        if (c->pc < rsa || c->pc > rea) { /* branched out of the loop */
            c->loops = (u8)(c->loops & ~(1u << k));
        }
    } else if (rea >= start && rea < end) {
        u16 *brc = &c->mmr[k ? C55X_BRC1 : C55X_BRC0];
        if (*brc) {
            (*brc)--;
            c->pc = rsa;
            return;
        }
        c->loops = (u8)(c->loops & ~(1u << k));
    }
    if (!c->loops) {
        ST1 = (u16)(ST1 & ~C55X_ST1_BRAF);
    }
}

/* The CPU registers, for run_pair. */
typedef struct
{
    u16 mmr[C55X_MMRS];
    u8 arh[8];
    u32 pc;
} Regs;

static void save_regs(const C55x *c, Regs *r)
{
    memcpy(r->mmr, c->mmr, sizeof r->mmr);
    memcpy(r->arh, c->arh, sizeof r->arh);
    r->pc = c->pc;
}

/* The second instruction of a pair: both read their register operands
 * before either writes [SPRU371F 1.4, the pipeline's read and write
 * phases], so it runs on the registers as they were before the pair, and
 * then each bit takes the second's value where it changed it, else the
 * first's. Memory is shared: a memory operand the first writes and the
 * second reads is not modelled [HYP: no program does that]. */
static int run_pair(C55x *c, Insn *b, int skip, const Regs *before)
{
    Regs after_a;
    int i, ok;
    save_regs(c, &after_a);
    memcpy(c->mmr, before->mmr, sizeof c->mmr);
    memcpy(c->arh, before->arh, sizeof c->arh);
    c->pc = after_a.pc;
    ok = run_or_skip(c, b, skip);
    for (i = 0; i < C55X_MMRS; i++) {
        u16 mask = (u16)(c->mmr[i] ^ before->mmr[i]);
        c->mmr[i] = (u16)((after_a.mmr[i] & ~mask) | (c->mmr[i] & mask));
    }
    for (i = 0; i < 8; i++) {
        u8 mask = (u8)(c->arh[i] ^ before->arh[i]);
        c->arh[i] = (u8)((after_a.arh[i] & ~mask) | (c->arh[i] & mask));
    }
    return ok; /* pc: the first's, unless the second branched */
}

static void note_jump(C55x *c, u32 from, u32 to)
{
    c->jump_from[c->jump_n % C55X_JUMPS] = from;
    c->jump_to[c->jump_n % C55X_JUMPS] = to;
    c->jump_n++;
}

/* Decodes the instruction or pair at pc into s. */
static int decode_step(C55x *c, u32 pc, Slot *s)
{
    u32 end;
    s->pc = C55X_NO_PC;
    s->pair = PAIR_NONE;
    if (!decode(c, pc, &s->a)) {
        return 0;
    }
    end = s->a.next;
    if (quiet_decode(c, end, &s->b) && pairs_with(&s->a, &s->b)) {
        end = s->b.next;
        s->a.next = end;
        if (s->b.b[0] == 0x9E) {
            s->pair = PAIR_XCC;
        } else if (s->b.fn != i_nop) { /* a NOP in parallel does nothing */
            s->pair = PAIR_BOTH;
        }
    }
    s->pc = pc;
    s->end = end;
    return 1;
}

/* The step at pc, from the cache where there is one, else in tmp. */
static Slot *find_step(C55x *c, u32 pc, Slot *tmp)
{
    Slot *s = tmp;
    if (c->fast) {
        s = &c->fast->slot[slot_index(pc)];
        if (s->pc == pc) {
            return s;
        }
    }
    if (!decode_step(c, pc, s)) {
        return NULL;
    }
    if (c->fast && pc < C55X_RAM_WORDS * 2) {
        /* every byte that decided how it decodes */
        u32 a = pc / 2, last = (s->end + INSN_BYTES) / 2;
        for (; a <= last && a < C55X_RAM_WORDS; a++) {
            if (c->mark[a] & MARK_OWN) {
                c55x_idle_drop(c); /* a loop must not write code */
            }
            c->mark[a] |= MARK_CODE;
        }
    }
    return s;
}

/* A step with a pair, a skip or a single repeat. */
static int complex_step(C55x *c, Slot *s, u32 start)
{
    Regs before;
    Insn *a = &s->a, *b = &s->b;
    int paired = s->pair == PAIR_BOTH, skip, ok, repeated;
    u32 end = s->end;
    if (c->rpt_state == 1) {
        c->rpt_state = 2;
    }
    /* This instruction is the one a single repeat runs; a RETI that
     * returns into a repeat restores rpt_state but is not repeated. */
    repeated = c->rpt_state == 2;
    skip = c->skip;
    c->skip = 0;
    if (!skip && c->rpt_state == 2 && c->rpt_cond >= 0) {
        int t = cond(c, a, c->rpt_cond, &ok);
        if (!ok) {
            c->pc = start;
            return 0;
        }
        if (!t) { /* RPTCC: the condition ends the repetition */
            c->rpt_state = 0;
            skip = 1;
        }
    }
    c->skip_partner = 0;
    if (s->pair == PAIR_XCC) { /* instruction || XCC: the XCC decides */
        int t = cond(c, b, b->b[1] & 0x7F, &ok);
        if (!ok) {
            c->pc = start;
            return 0;
        }
        if (!skip && !t) {
            skip = (b->b[1] & 0x80) ? 2 : 1;
        }
    }
    if (paired) {
        save_regs(c, &before);
    }
    ok = run_or_skip(c, a, skip);
    if (ok && paired) {
        int ps = skip ? skip : c->skip_partner;
        c->skip_partner = 0;
        c->insn_pc = b->pc;
        ok = run_pair(c, b, ps, &before);
    }
    if (!ok) {
        c->pc = start;
        return 0;
    }
    if (c->pc != end) {
        note_jump(c, start, c->pc);
    }
    if (repeated && c->rpt_state == 2) {
        if (c->pc == end && (c->mmr[C55X_RPTC] & (c->rpt_cond >= 0 ? 0xFF : 0xFFFF))) {
            c->mmr[C55X_RPTC]--;
            c->pc = start;
        } else {
            c->rpt_state = 0;
        }
        return 1;
    }
    block_repeat(c, start, end);
    return 1;
}

static int step(C55x *c)
{
    Slot tmp, *s;
    u32 start = c->pc, end;
    c->insn_pc = start;
    s = find_step(c, start, &tmp);
    if (!s) {
        return 0;
    }
    end = s->end;
    c->pc = end;
    /* [HYP] one cycle an instruction (pair): the pipeline is not modelled
     * (but see run_pair for the order of reads and writes). */
    c->cycles++;
    if (s->pair | c->rpt_state | c->skip) {
        return complex_step(c, s, start);
    }
    if (!s->a.fn(c, &s->a)) {
        c->pc = start;
        return 0;
    }
    if (c->pc != end) {
        note_jump(c, start, c->pc);
    }
    if (c->loops) {
        block_repeat(c, start, end);
    }
    return 1;
}

int c55x_step(C55x *c)
{
    return step(c);
}

void c55x_log_jumps(const C55x *c)
{
    u32 n = c->jump_n < C55X_JUMPS ? c->jump_n : C55X_JUMPS, i;
    for (i = c->jump_n - n; i != c->jump_n; i++) {
        ng_log(NG_LOG_INFO, "  jump %06X -> %06X", (unsigned)c->jump_from[i % C55X_JUMPS],
               (unsigned)c->jump_to[i % C55X_JUMPS]);
    }
}

int c55x_interrupt_waits(const C55x *c)
{
    return (c->mmr[C55X_IFR0] & c->mmr[C55X_IER0] & 0xFFFC) ||
           (c->mmr[C55X_IFR1] & c->mmr[C55X_IER1] & 0x7FF);
}

C55xStop c55x_run(C55x *c, u64 budget)
{
    u64 end = c->cycles + budget;
    if (c->stopped) {
        return (C55xStop)c->stopped;
    }
    while (!c->stopped && c->cycles < end) {
        if (c55x_interrupt_waits(c)) {
            u32 at;
            if (c->idling) {
                c55x_settle(c);
            } else if (c->recording) {
                c55x_idle_drop(c);
            }
            at = c->pc;
            if (!take_interrupt(c)) {
                break;
            }
            if (c->pc != at) {
                note_jump(c, at, c->pc); /* an interrupt */
            }
        } else if (c->idling) {
            c55x_idle_skip(c, end);
            break;
        } else if (c->pc == c->watch && c55x_idle_resume(c)) {
            continue;
        } else if (c->cycles >= c->idle_next) {
            c55x_idle_record(c, end);
            if (c->yield) {
                c->yield = 0;
                break;
            }
            continue;
        }
        if (!step(c)) {
            break;
        }
        if (c->yield) {
            c->yield = 0;
            break;
        }
    }
    return c->stopped ? (C55xStop)c->stopped : C55X_STOP_BUDGET;
}

struct C55xFast *c55x_fast(C55x *c, struct C55xFast *f)
{
    u32 i;
    if (!f) {
        f = (struct C55xFast *)calloc(1, sizeof *f);
        if (!f) {
            return NULL;
        }
        f->idle = c55x_idle_new(f->mark);
        if (!f->idle) {
            free(f);
            return NULL;
        }
    }
    memset(f->mark, 0, sizeof f->mark);
    c->fast = f;
    c->mark = f->mark;
    for (i = 0; i < SLOTS; i++) {
        f->slot[i].pc = C55X_NO_PC;
    }
    c55x_idle_drop(c);
    c->idle_next = c->cycles;
    return f;
}

void c55x_fast_free(struct C55xFast *f)
{
    if (f) {
        free(f->idle);
        free(f);
    }
}

void c55x_code_changed(C55x *c, u32 a)
{
    if (c->fast) {
        c55x_settle(c);
        c55x_idle_drop(c);
        forget_code(c, a & ~1u);
    }
}

C55xIdle *c55x_idle_of(const C55x *c)
{
    return c->fast->idle;
}

/* The values of an instruction's operand fields, by their letters in its
 * bit pattern (A: the Smem byte, its extension as "ext"): " [A=63 k=1FF8]". */
static int disasm_fields(const Insn *in, char *out, int cap)
{
    const char *bits = in->op->bits;
    char seen[16];
    int nseen = 0, n = 0, i;
    if (cap < 4) {
        return 0;
    }
    for (i = 0; bits[i]; i++) {
        char f = bits[i];
        u32 v = 0;
        int j, w = 0;
        if (f == '0' || f == '1' || f == 'x' || memchr(seen, f, (size_t)nseen) || nseen == 16) {
            continue;
        }
        seen[nseen++] = f;
        for (j = i; bits[j]; j++) {
            if (bits[j] == f) {
                v = (v << 1) | ((in->b[j >> 3] >> (7 - (j & 7))) & 1u);
                w++;
            }
        }
        n += snprintf(out + n, (size_t)(cap - n), "%s%c=%0*X", n ? " " : " [", f, (w + 3) / 4,
                      (unsigned)v);
        if (n >= cap - 2) {
            return cap - 1;
        }
    }
    if (in->smem >= 0 && in->len > in->op->bytes) {
        n += snprintf(out + n, (size_t)(cap - n), "%sext=%X", n ? " " : " [", (unsigned)in->ext);
    }
    if (n && n < cap - 1) {
        out[n++] = ']';
        out[n] = 0;
    }
    return n < cap ? n : cap - 1;
}

int c55x_disasm(C55x *c, u32 pc, char *out, int cap)
{
    Insn in[2];
    int i, k, n = 0, total = 0, count = 1;
    if (!quiet_decode(c, pc, &in[0])) {
        snprintf(out, (size_t)cap, "%06X: ??", (unsigned)pc);
        return 0;
    }
    if (quiet_decode(c, pc + (u32)in[0].len, &in[1]) && pairs_with(&in[0], &in[1])) {
        count = 2;
    }
    n += snprintf(out + n, (size_t)(cap - n), "%06X: ", (unsigned)pc);
    for (i = 0; i < count; i++) {
        for (k = 0; k < in[i].len && n < cap - 3; k++) {
            n += snprintf(out + n, (size_t)(cap - n), "%02X", in[i].b[k]);
        }
        total += in[i].len;
    }
    for (; n < 8 + 24 && n < cap - 1; n++) {
        out[n] = ' ';
    }
    for (i = 0; i < count && n < cap - 1; i++) {
        n += snprintf(out + n, (size_t)(cap - n), "%s%s%s%s", i ? " || " : "", in[i].op->syn,
                      in[i].mmap ? " (mmap)" : "", in[i].port ? " (port)" : "");
        n += disasm_fields(&in[i], out + n, cap - n);
    }
    return total;
}

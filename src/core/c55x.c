#include "c55x.h"
#include "alu.h"
#include "c55x_int.h"
#include "log.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Rare paths kept out of their callers, whose registers they would cost. */
#if defined(__GNUC__) || defined(__clang__)
#define NOINLINE __attribute__((noinline))
#elif defined(_MSC_VER)
#define NOINLINE __declspec(noinline)
#else
#define NOINLINE
#endif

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

/* The longest opcode, without operand extension. */
#define OP_BYTES 6

/* One decoded instruction, in half a cache line: a pair fills one. */
struct Insn
{
    Handler fn;
    u32 pc;         /* its byte address */
    u32 next;       /* the address after it, or after the pair it is in */
    u32 ext;        /* the Smem operand's extension (k16, K16 or k23) */
    s16 smem;       /* the AAAAAAAI byte, or -1 */
    u16 row;        /* its row in ops[] */
    u8 len;         /* opcode + extension + qualifier bytes */
    u8 mmap : 1;    /* mmap() qualifier */
    u8 port : 2;    /* readport()/writeport() qualifier: 0 none, or PORT_* */
    u8 circ : 2;    /* .LR/.CR qualifier: 0 as ST2_55 says, or CIRC_* */
    u8 dual : 1;    /* one half of a soft-dual pair: dual AR addressing */
    u8 ea : 3;      /* EA_* */
    u8 b[OP_BYTES]; /* bytes from pc on */
};

static const C55xOp *op_of(const Insn *in)
{
    return &ops[in->row];
}

/* Insn.ea: Smem operands without a qualifier smem_ea has a short way for. */
enum
{
    EA_OTHER = 0,
    EA_SP,    /* direct, from SP under CPL */
    EA_AR,    /* *ARn */
    EA_AR_K,  /* *ARn(#K16) */
    EA_AR_MOD /* *ARn+, *ARn- */
};

enum
{
    PORT_READ = 1, /* readport(): the source is a port */
    PORT_WRITE     /* writeport(): the destination is one */
};

enum
{
    CIRC_LINEAR = 1, /* .LR */
    CIRC_CIRCULAR    /* .CR */
};

/* What runs in one step: an instruction or a parallel pair. */
typedef struct Slot
{
    Insn a, b;
} Slot;

/* A step's address, and what is to know before running it. */
typedef struct Tag
{
    u32 pc;    /* its byte address, C55X_NO_PC for none */
    u8 pair;   /* PAIR_* */
    u16 early; /* the registers (bits 4-15) a changes before b reads them, see set_pair */
} Tag;

enum
{
    PAIR_NONE = 0,
    PAIR_BOTH, /* b runs in parallel with a */
    PAIR_LOW,  /* the same, and a writes_low */
    PAIR_XCC   /* b is an XCC (9Eh) that controls a */
};

/* The decode cache, by the address of the step. The firmware's code is
 * 1.4 MB, what it runs at a time far smaller. */
#define SLOTS 32768u
/* Bytes before a word a step that includes it can start at: two
 * instructions and the byte looked at after each. */
#define SLOT_SPAN (2 * INSN_BYTES)

struct C55xFast
{
    Slot slot[SLOTS];
    Tag tag[SLOTS];
    u8 *mark; /* a byte per word of RAM */
    C55xIdle *idle;
};

/* ---- stopping ---- */

NG_PRINTF(3, 4)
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
    return stop(c, C55X_STOP_UNMODELLED, "%s not modelled (%s)", what, op_of(in)->syn);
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

/* The 40 bits of an accumulator. */
#define M40MASK ((u64)0xFFFFFFFFFFull)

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
        set_ac(c, r, v & 0x7FFFFF);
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

/* 2Ch and 2Dh are registers in the first revision only. (The audio DSP's
 * program saves 37h, too, a reserved address there.) */
static int rev1_only(u32 a)
{
    return a == C55X_MDP05 || a == C55X_MDP67;
}

/* The status registers of the first revision, k = 0-3. They hold their bits
 * in other places than the later ones; the core keeps the later layout and
 * these tables tell where each bit of ST0 and ST1 is in it (register << 4 |
 * bit). [IMG] unless said otherwise, from what the program sets around the
 * instructions that need it:
 * ST0 8-0 DP[15:7], 9 TC1, 10 TC2, 11 C [HYP], 12-15 ACOV0-3 (12 seen);
 * ST1 0 SXMD, 1 SATD, 2 M40, 3 FRCT, 4 RDM [HYP], 5 SMUL, 6 SATA, 7 the
 *     compatible mode [HYP], 8 CPL, 9 ARMS, 10 INTM, 11-15 not seen in use;
 * ST2 8-0 as later;
 * ST3 0-1 host-only modes of the memory, 13 clears the cache (reads 0 when
 *     done), 14 turns it on.
 * They are at 06h, 07h, 4Bh and 37h only. */
static const u8 rev1_st0[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x0D, 0x0C, 0x0B, 0x0A, 0x09, 0x0F, 0x0E };
static const u8 rev1_st1[11] = { 0x18, 0x19, 0x1A, 0x16, 0x2A, 0x31, 0x35, 0x15, 0x1E, 0x2F, 0x1B };

static u16 *rev1_bit(C55x *c, u8 where, u16 *mask)
{
    static const u8 reg[4] = { C55X_ST0, C55X_ST1, C55X_ST2, C55X_ST3 };
    *mask = (u16)(1u << (where & 15));
    return &c->mmr[reg[where >> 4]];
}

static u16 rev1_status(C55x *c, int k)
{
    const u8 *map = k ? rev1_st1 : rev1_st0;
    u16 v = 0, mask;
    int i;
    if (k == 2) {
        return ST2 & 0x1FF;
    }
    if (k == 3) {
        return c->mmr[C55X_ST3_REV1];
    }
    if (!k) {
        v = (u16)(c->mmr[C55X_DP] >> 7);
    }
    for (i = k ? 0 : 9; i < (k ? 11 : 16); i++) {
        if (*rev1_bit(c, map[i], &mask) & mask) {
            v |= (u16)(1u << i);
        }
    }
    return v;
}

static void rev1_set_status(C55x *c, int k, u16 v)
{
    const u8 *map = k ? rev1_st1 : rev1_st0;
    int i;
    if (k == 2) {
        ST2 = (u16)((ST2 & ~0x1FFu) | (v & 0x1FF));
        return;
    }
    if (k == 3) {
        c->mmr[C55X_ST3_REV1] = (u16)(v & ~0x2000u);
        return;
    }
    if (!k) {
        c->mmr[C55X_DP] = (u16)((c->mmr[C55X_DP] & 0x7F) | ((v & 0x1FF) << 7));
    }
    for (i = k ? 0 : 9; i < (k ? 11 : 16); i++) {
        u16 mask, *r = rev1_bit(c, map[i], &mask);
        *r = (u16)((v >> i) & 1 ? *r | mask : *r & ~mask);
    }
}

/* Which of them is at an MMR address: -1 none, -2 a reserved address. */
static int rev1_status_at(u32 a)
{
    switch (a) {
    case 0x02:
    case 0x03:
    case 0x04:
    case 0x1D:
        return -2;
    case 0x06:
        return 0;
    case 0x07:
        return 1;
    case C55X_ST2:
        return 2;
    case C55X_ST3_REV1:
        return 3;
    default:
        return -1;
    }
}

static int mmr_read(C55x *c, u32 a, u16 *v)
{
    int prot, r = mmr_canon(a, &prot);
    if (r < 0 || (!c->rev1 && rev1_only(a))) {
        return 0;
    }
    if (c->rev1 && rev1_status_at(a) != -1) {
        if (rev1_status_at(a) < 0) {
            return 0;
        }
        *v = rev1_status(c, rev1_status_at(a));
        return 1;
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
    if (r < 0 || (!c->rev1 && rev1_only(a))) {
        return 0;
    }
    if (c->rev1 && rev1_status_at(a) != -1) {
        if (rev1_status_at(a) < 0) {
            return 0;
        }
        rev1_set_status(c, rev1_status_at(a), v);
        return 1;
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
    case C55X_MDP05:
    case C55X_MDP67:
    {
        int n = r == C55X_MDP05 ? 0 : 6, last = r == C55X_MDP05 ? 6 : 8;
        c->mmr[r] = (u16)(v & 0x7F);
        for (; n < last; n++) {
            c->arh[n] = (u8)(v & 0x7F);
        }
        return 1;
    }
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
        Tag *t = &c->fast->tag[slot_index(--pc)];
        if (t->pc == pc) {
            t->pc = C55X_NO_PC;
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

static int is_ram(const C55x *c, u32 a)
{
    return a - C55X_MMRS < c->ram_words - C55X_MMRS;
}

/* The core's own accesses; a is a 23-bit word address. */
static int mem_read(C55x *c, u32 a, u16 *v)
{
    if (is_ram(c, a)) {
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
    if (is_ram(c, a)) {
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
    if (c->idling && (!is_ram(c, a) || (c->mark[a] & MARK_OWN))) {
        c55x_settle(c);
    }
    return mem_read(c, a, v);
}

int c55x_write(C55x *c, u32 a, u16 v)
{
    a &= 0x7FFFFF;
    if (c->mark && (!is_ram(c, a) || (c->mark[a] && c->ram[a] != v))) {
        c55x_settle(c);
        if (is_ram(c, a) && (c->mark[a] & MARK_OWN)) {
            c55x_idle_drop(c); /* the loop is not alone with its words */
        }
    }
    return mem_write(c, a, v);
}

/* A program-space byte. */
static int pbyte(C55x *c, u32 a, u8 *v)
{
    a &= 0xFFFFFF;
    if (a < c->ram_words * 2) {
        u16 w = c->ram[a >> 1];
        *v = (u8)(a & 1 ? w : w >> 8);
        return 1;
    }
    if (a >= C55X_FLASH_BYTE && a - C55X_FLASH_BYTE < c->flash_size) {
        *v = c->flash[a - C55X_FLASH_BYTE];
        return 1;
    }
    if (c->rev1 && c->ext_read) {
        u16 w;
        if (c->ext_read(c->io_ctx, a >> 1, &w)) {
            *v = (u8)(a & 1 ? w : w >> 8);
            return 1;
        }
    }
    return 0;
}

static NOINLINE int slow_rd(C55x *c, u32 a, int io, u16 *v)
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

NG_ALWAYS_INLINE int rd(C55x *c, u32 a, int io, u16 *v)
{
    u32 w = a & 0x7FFFFF;
    if (is_ram(c, w) && !(io | c->logging)) {
        *v = c->ram[w];
        return 1;
    }
    return slow_rd(c, a, io, v);
}

static NOINLINE int slow_wr(C55x *c, u32 a, int io, u16 v)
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

NG_ALWAYS_INLINE int wr(C55x *c, u32 a, int io, u16 v)
{
    u32 w = a & 0x7FFFFF;
    if (is_ram(c, w) && c->mark && !(io | c->logging | c->mark[w])) {
        c->ram[w] = v;
        return 1;
    }
    return slow_wr(c, a, io, v);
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
    if (!push(c, 1, (u16)(((u32)c->cfct << 8) | ((c->reta >> 16) & 0xFF))) ||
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
 * EALLOW = 0. The first revision saves the return address alone: its ISRs
 * save and restore the status registers themselves [IMG], and RETI clears
 * INTM [US 6658578]. Bytes 1-3 of the vector at IVPD:k*8 (IVPH for 16-23) are the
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
    if (!c->rev1 && (!push(c, 0, ST2) || !push(c, 1, (u16)(ST0 & 0xFE00)) || !push(c, 0, ST1) ||
                     !push(c, 1, c->dbstat))) {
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

static NOINLINE int take_interrupt(C55x *c)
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
    if (c->rev1) {
        ST1 = (u16)(ST1 & ~C55X_ST1_INTM);
        return ret(c);
    }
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

/* The D unit's overflow rules for a result r on its way to accumulator
 * acc: overflow at bit 31 (m40 = 0) or 39 sets ACOVx and saturates under
 * SATD. A rounded result saturates with its 16 low bits 0. */
static s64 d_limit(C55x *c, int acc, s64 r, int m40, int rnd)
{
    if (m40 ? r != sx40((u64)r) : r != (s64)(s32)r) {
        ST0 |= acov_bit(acc);
        if (ST1 & C55X_ST1_SATD) {
            if (m40) {
                r = r < 0 ? -(s64)0x8000000000ll : 0x7FFFFFFFFFll;
            } else {
                r = r < 0 ? -(s64)0x80000000ll : 0x7FFFFFFFll;
            }
            if (rnd) {
                r &= ~(s64)0xFFFF;
            }
        }
    }
    return r;
}

static void set_carry(C55x *c, int v)
{
    if (v) {
        ST0 |= C55X_ST0_CARRY;
    } else {
        ST0 = (u16)(ST0 & ~C55X_ST0_CARRY);
    }
}

/* a + b (or a - b), 40-bit operands sign extended into s64, for
 * accumulator acc, with M40, SATD, CARRY and ACOVx. */
static s64 d_sum(C55x *c, int acc, s64 a, s64 b, int sub)
{
    int m40 = (ST1 & C55X_ST1_M40) != 0;
    u64 m = m40 ? M40MASK : 0xFFFFFFFFull;
    u64 ua = (u64)a & m, ub = (u64)b & m;
    set_carry(c, sub ? ua >= ub : ua + ub > m);
    return d_limit(c, acc, sub ? a - b : a + b, m40, 0);
}

/* acc = a + b (or a - b) */
static void d_addsub(C55x *c, int acc, s64 a, s64 b, int sub)
{
    set_ac(c, acc, (u64)d_sum(c, acc, a, b, sub) & M40MASK);
}

/* A 16-bit register as a D-unit operand: sign extended under SXMD. Not
 * written with ?: between (s16)v and v: cl 19.52 (/O2) then extends only one
 * of the two operands of SUBADD Tx, Smem when it puts this into i_de. */
static s64 d_ext16(C55x *c, u16 v)
{
    s32 sign = (ST1 & C55X_ST1_SXMD) ? 0x8000 : 0;
    return (v ^ sign) - sign;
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

/* A pointer as an operand uses it [TRM 6.11]: linear, or an index into a
 * circular buffer of size words from base on. */
typedef struct
{
    u16 *reg;
    u16 base, size;
    int circ;
} Ptr;

/* ARn (n = 0-7) or CDP (8). Its linear/circular bit in ST2_55 yields to a
 * .LR or .CR qualifier. */
NG_ALWAYS_INLINE int get_ptr(C55x *c, const Insn *in, int n, Ptr *p)
{
    p->reg = &c->mmr[n == 8 ? C55X_CDP : C55X_AR0 + n];
    p->base = 0;
    p->size = 0;
    p->circ = in->circ ? in->circ == CIRC_CIRCULAR : (ST2 >> n) & 1;
    if (p->circ) {
        if (n == 8) {
            p->base = c->mmr[C55X_BSAC];
            p->size = c->mmr[C55X_BKC];
        } else {
            p->base = c->mmr[C55X_BSA01 + n / 2];
            p->size = c->mmr[n < 4 || (ST1 & C55X_ST1_C54CM) ? C55X_BK03 : C55X_BK47];
        }
        if (!p->size) {
            return stop(c, C55X_STOP_UNMODELLED, "a circular buffer of size 0 not modelled (%s)",
                        op_of(in)->syn);
        }
    }
    return 1;
}

/* The pointer moved by d. In a circular buffer of R words the N low bits
 * (the smallest N with 2^N > R) go round it and the others stay. */
NG_ALWAYS_INLINE u16 ptr_plus(const Ptr *p, s32 d)
{
    u32 mask;
    s32 i;
    if (!p->circ || !d) {
        return (u16)(*p->reg + d);
    }
    mask = p->size;
    mask |= mask >> 1;
    mask |= mask >> 2;
    mask |= mask >> 4;
    mask |= mask >> 8;
    i = (s32)(*p->reg & mask) + d;
    if (d >= 0 && i >= p->size) {
        i -= p->size;
    } else if (i < 0) {
        i += p->size;
    }
    return (u16)((*p->reg & ~mask) | ((u32)i & mask));
}

/* Where the pointer moved by d points, without its main data page. */
NG_ALWAYS_INLINE u16 ptr_at(const Ptr *p, s32 d)
{
    return (u16)(p->base + ptr_plus(p, d));
}

/* The pointer plus d with the carry going from the most to the least
 * significant bit; never circular [TRM 6.5.3.9]. */
static u16 ptr_reversed(const Ptr *p, u16 d, int sub)
{
    u32 a = 0, b = 0, r = 0;
    int i;
    for (i = 0; i < 16; i++) {
        a |= ((*p->reg >> i) & 1u) << (15 - i);
        b |= ((d >> i) & 1u) << (15 - i);
    }
    b = sub ? a - b : a + b;
    for (i = 0; i < 16; i++) {
        r |= ((b >> i) & 1u) << (15 - i);
    }
    return (u16)r;
}

/* The address of the instruction's Smem (words = 1) or Lmem (words = 2)
 * operand, with the pointer modification done. */
static NOINLINE int other_smem_ea(C55x *c, Insn *in, int words, u32 *addr, int *io)
{
    int s = in->smem;
    Ptr p;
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
        if (!get_ptr(c, in, 8, &p)) {
            return 0;
        }
        *addr = hi | ptr_at(&p, 0);
        switch (s >> 5) {
        case 3:
            break;
        case 4:
            *p.reg = ptr_plus(&p, words);
            break;
        case 5:
            *p.reg = ptr_plus(&p, -words);
            break;
        case 6:
            *addr = hi | ptr_at(&p, (s16)in->ext);
            break;
        default:
            *p.reg = ptr_plus(&p, (s16)in->ext);
            *addr = hi | ptr_at(&p, 0);
            break;
        }
        return 1;
    }
    {
        int n = s >> 5, arms = (ST2 & C55X_ST2_ARMS) != 0 && !in->dual;
        s16 t0 = (s16)c->mmr[ST1 & C55X_ST1_C54CM ? C55X_AR0 : C55X_T0];
        s16 t1 = (s16)c->mmr[C55X_T0 + 1];
        u32 hi = in->port ? 0 : (u32)c->arh[n] << 16; /* I/O addresses are 16-bit [HYP] */
        if (!get_ptr(c, in, n, &p)) {
            return 0;
        }
        *addr = hi | ptr_at(&p, 0);
        switch (s & 0x1F) {
        case 0x01:
            return 1;
        case 0x03:
            *p.reg = ptr_plus(&p, words);
            return 1;
        case 0x05:
            *p.reg = ptr_plus(&p, -words);
            return 1;
        case 0x07:
            *p.reg = ptr_plus(&p, t0);
            return 1;
        case 0x09:
            *p.reg = ptr_plus(&p, -t0);
            return 1;
        case 0x0B:
            *addr = hi | ptr_at(&p, t0);
            return 1;
        case 0x0D:
            *addr = hi | ptr_at(&p, (s16)in->ext);
            return 1;
        case 0x0F:
            *p.reg = ptr_plus(&p, (s16)in->ext);
            *addr = hi | ptr_at(&p, 0);
            return 1;
        default:
            break;
        }
        if (arms) { /* *ARn(short(#1..7)) */
            *addr = hi | ptr_at(&p, ((s & 0x1F) - 0x11) >> 1);
            return 1;
        }
        switch (s & 0x1F) {
        case 0x13:
            *p.reg = ptr_plus(&p, t1);
            return 1;
        case 0x15:
            *p.reg = ptr_plus(&p, -t1);
            return 1;
        case 0x17:
            *addr = hi | ptr_at(&p, t1);
            return 1;
        case 0x19:
        case 0x1B:
            *p.reg = ptr_plus(&p, (s & 0x1F) == 0x19 ? words : -words);
            *addr = hi | ptr_at(&p, 0);
            return 1;
        default: /* *(ARn + T0B) and *(ARn - T0B) */
            *p.reg = ptr_reversed(&p, (u16)t0, (s & 0x1F) == 0x1F);
            return 1;
        }
    }
}

/* The same; the common operands go the short way. */
NG_ALWAYS_INLINE int smem_ea(C55x *c, Insn *in, int words, u32 *addr, int *io)
{
    if (in->ea == EA_SP && (ST1 & C55X_ST1_CPL)) {
        *addr = ((u32)c->mmr[C55X_SPH] << 16) | (u16)(c->mmr[C55X_SP] + (in->smem >> 1));
        *io = 0;
        return 1;
    }
    if (in->ea >= EA_AR && !((ST2 >> (in->smem >> 5)) & 1)) {
        int n = in->smem >> 5;
        u16 *reg = &c->mmr[C55X_AR0 + n];
        *addr = ((u32)c->arh[n] << 16) | (u16)(*reg + (in->ea == EA_AR_K ? in->ext : 0));
        if (in->ea == EA_AR_MOD) {
            *reg = (u16)(*reg + ((in->smem & 0x1F) == 3 ? words : -words));
        }
        *io = 0;
        return 1;
    }
    return other_smem_ea(c, in, words, addr, io);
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

/* The table row of the instruction in in->b. */
static int find_op(Insn *in)
{
    u64 w = word48(in->b);
    int i;
    for (i = first[in->b[0]]; i < first[in->b[0] + 1]; i++) {
        const C55xOp *op = &ops[by_first[i]];
        if ((w & op->mask) == op->val) {
            in->row = (u16)by_first[i];
            in->fn = handler_of[by_first[i]] ? handler_of[by_first[i]] : i_unmodelled;
            return 1;
        }
    }
    return 0;
}

static void set_ea(Insn *in)
{
    int s = in->smem;
    in->ea = EA_OTHER;
    if (s < 0 || in->mmap || in->port || in->circ) {
        return;
    }
    if (!(s & 1)) {
        in->ea = EA_SP;
    } else if ((s & 0x1F) == 1) {
        in->ea = EA_AR;
    } else if ((s & 0x1F) == 0x0D) {
        in->ea = EA_AR_K;
    } else if ((s & 0x1F) == 3 || (s & 0x1F) == 5) {
        in->ea = EA_AR_MOD;
    }
}

static int decode(C55x *c, u32 pc, Insn *in)
{
    int k, nb;
    u8 b[INSN_BYTES] = { 0 };
    memset(in, 0, sizeof *in);
    in->pc = pc;
    in->smem = -1;
    for (k = 0; k < INSN_BYTES; k++) {
        if (!pbyte(c, pc + (u32)k, &b[k])) {
            if (k == 0) {
                return stop(c, C55X_STOP_BUS, "fetch from %06X outside the modelled memory",
                            (unsigned)pc);
            }
            break; /* the rest reads 0; an instruction that needs it stops below */
        }
    }
    memcpy(in->b, b, sizeof in->b);
    if (!find_op(in)) {
        return stop(c, C55X_STOP_UNMODELLED, "undefined opcode %02X %02X %02X at %06X",
                    in->b[0], in->b[1], in->b[2], (unsigned)pc);
    }
    nb = op_of(in)->bytes;
    in->len = (u8)nb;
    if (op_of(in)->smem >= 0) {
        int e;
        in->smem = in->b[op_of(in)->smem / 8];
        e = ext_bytes(in->smem);
        for (k = 0; k < e; k++) {
            in->ext = (in->ext << 8) | b[nb + k];
        }
        in->len = (u8)(in->len + e);
    }
    if (in->len < INSN_BYTES) {
        u8 q = b[in->len];
        if (q == 0x98) {
            in->mmap = 1;
            in->len++;
        } else if (q == 0x99 || q == 0x9A) {
            in->port = q == 0x99 ? PORT_READ : PORT_WRITE;
            in->len++;
        } else if (q == 0x9C || q == 0x9D) {
            in->circ = q == 0x9C ? CIRC_LINEAR : CIRC_CIRCULAR;
            in->len++;
        }
    }
    in->next = (pc + (u32)in->len) & 0xFFFFFF;
    set_ea(in);
    return 1;
}

/* The soft-dual form [SPRU374G 2.4]: two memory instructions in parallel,
 * both with dual AR indirect operands. The manual does not give its opcode.
 * [IMG: the MP3 decoder's butterflies at 03220D, and every other place in
 * the firmware that has it, make sense this way]
 *
 *   10001hhh XXXMMMYY YMMMllll second, the first's rest, the second's rest
 *
 * 1hhhllll is the first instruction's opcode byte and X its operand, second
 * the second's opcode byte and Y its operand; each one's rest is what
 * follows its AAAAAAAI byte. With a second byte of 0001oooo the partner is
 * instead AADD, AMOV or ASUB (opcode 14h):
 *
 *   10001hhh AAAAAAAI FDDDllll 0001oooo, the first's rest, PPPPPPPP
 *
 * 1 = one, 0 = no such pair. */
static int decode_dual(C55x *c, u32 pc, Insn *x, Insn *y)
{
    /* AAAAAAAI's low bits for each MMM */
    static const u8 mode[8] = { 0x01, 0x03, 0x05, 0x07, 0x13, 0x09, 0x15, 0x0B };
    u8 b[INSN_BYTES] = { 0 };
    int at = 4, k, modify;
    for (k = 0; k < INSN_BYTES && pbyte(c, pc + (u32)k, &b[k]); k++) {
    }
    if ((b[0] & 0xF8) != 0x88) {
        return 0;
    }
    memset(x, 0, sizeof *x);
    memset(y, 0, sizeof *y);
    modify = (b[3] & 0xF0) == 0x10;
    x->pc = y->pc = pc;
    x->dual = y->dual = !modify;
    x->smem = modify ? b[1] : (s16)((b[1] & 0xE0) | mode[(b[1] >> 2) & 7]);
    if (modify && ((b[1] & 0x1D) == 0x0D || b[1] == 0x11 || b[1] == 0x31 || b[1] == 0x51 ||
                   b[1] == 0xD1 || b[1] == 0xF1)) {
        return 0; /* an address extension: no such pair seen */
    }
    x->b[0] = (u8)(0x80 | (b[0] & 7) << 4 | (b[2] & 0xF));
    x->b[1] = (u8)x->smem;
    for (k = 2; k < 6; k++) {
        x->b[k] = b[at + k - 2];
    }
    if (!find_op(x) || op_of(x)->smem != 8) {
        return 0;
    }
    x->len = (u8)op_of(x)->bytes;
    at += x->len - 2;
    if (modify) {
        y->smem = -1;
        y->b[0] = 0x14;
        y->b[1] = b[at];
        y->b[2] = (u8)((b[2] & 0xF0) | (b[3] & 0xF));
        if (!find_op(y)) {
            return 0;
        }
        y->len = 3;
        at++;
    } else {
        y->smem = (s16)((b[1] & 3) << 6 | (b[2] & 0x80) >> 2 | mode[(b[2] >> 4) & 7]);
        y->b[0] = b[3];
        y->b[1] = (u8)y->smem;
        for (k = 2; k < 6; k++) {
            y->b[k] = b[at + k - 2];
        }
        if (!find_op(y) || op_of(y)->smem != 8) {
            return 0;
        }
        y->len = (u8)op_of(y)->bytes;
        at += y->len - 2;
    }
    x->next = y->next = (pc + (u32)at) & 0xFFFFFF;
    set_ea(x);
    set_ea(y);
    return 1;
}

/* Whether an instruction writes its memory operand: the last one named. */
static int stores(const Insn *in)
{
    const char *last = strrchr(op_of(in)->syn, ',');
    return (last && strstr(last, "mem")) || !strncmp(op_of(in)->syn, "POP", 3);
}

static int par_bit(const Insn *in)
{
    int p = op_of(in)->par;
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

/* IDLE [TRM 8.2]: the domains the idle configuration register (port 0001h)
 * names go to sleep, among them the CPU (bit 0) and the clock generator
 * (bit 4) until an enabled interrupt is flagged. */
static int i_idle(C55x *c, Insn *in)
{
    u16 icr;
    if (!c->rev1) {
        return unmodelled(c, in, "this instruction"); /* the audio DSP never runs it */
    }
    if (!slow_rd(c, 1, 1, &icr)) {
        return 0;
    }
    c->asleep = icr & 1 ? 1 + (icr >> 4 & 1) : 0;
    return 1;
}

/* BCLR/BSET k4, STx_55 */
static int i_bitst(C55x *c, Insn *in)
{
    static const u8 reg[4] = { C55X_ST0, C55X_ST1, C55X_ST2, C55X_ST3 };
    int r = reg[(in->b[1] >> 1) & 3], k = in->b[1] >> 4;
    u16 v;
    if (c->rev1) {
        int n = (in->b[1] >> 1) & 3;
        v = rev1_status(c, n);
        rev1_set_status(c, n, (u16)(in->b[1] & 1 ? v | (1u << k) : v & ~(1u << k)));
        return 1;
    }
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
        s64 v = (s16)k;
        set_ac(c, d, (u64)v & M40MASK);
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
        set_ac(c, d, (u64)d_src(c, s) & M40MASK);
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
        set_ac(c, d, (u64)d_ext16(c, v) & M40MASK);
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

/* What an MMM field adds to ARn after its use: words (1, 2), T0 (3, 5) or
 * T1 (4, 6), negated in 2, 5 and 6. 7 is *ARn(T0), which adds nothing. */
NG_ALWAYS_INLINE s32 xmem_step(const C55x *c, int mod, int words)
{
    static const s8 of_words[8] = { 0, 1, -1 }, of_t0[8] = { 0, 0, 0, 1, 0, -1 },
                    of_t1[8] = { 0, 0, 0, 0, 1, 0, -1 };
    s32 t0 = (s16)c->mmr[ST1 & C55X_ST1_C54CM ? C55X_AR0 : C55X_T0];
    s32 t1 = (s16)c->mmr[C55X_T0 + 1];
    return words * of_words[mod] + t0 * of_t0[mod] + t1 * of_t1[mod];
}

/* The address of ARn as mod says, and the register after it. */
NG_ALWAYS_INLINE int circular_xmem(C55x *c, Insn *in, int n, int mod, int words, u32 *addr,
                                   u16 *after)
{
    s16 t0 = (s16)c->mmr[ST1 & C55X_ST1_C54CM ? C55X_AR0 : C55X_T0];
    Ptr p;
    if (!get_ptr(c, in, n, &p)) {
        return 0;
    }
    *addr = ((u32)c->arh[n] << 16) | ptr_at(&p, mod == 7 ? t0 : 0);
    *after = ptr_plus(&p, xmem_step(c, mod, words));
    return 1;
}

/* xy_ea with a circular pointer. */
static NOINLINE int circular_xy_ea(C55x *c, Insn *in, int words, u32 *xa, u32 *ya)
{
    int x = in->b[1] >> 5, xm = (in->b[1] >> 2) & 7;
    int y = ((in->b[1] & 3) << 1) | (in->b[2] >> 7), ym = (in->b[2] >> 4) & 7;
    u16 *ar = &c->mmr[C55X_AR0], x0 = ar[x], x1, y1;
    if (!circular_xmem(c, in, x, xm, words, xa, &x1) ||
        !circular_xmem(c, in, y, ym, words, ya, &y1)) {
        return 0;
    }
    ar[y] = y1;
    if (x1 != x0) {
        ar[x] = x1;
    }
    return 1;
}

/* The X and Y operands of an 8xh instruction: XXXMMMYY YMMMxxxx. Both
 * addresses come from the registers as they were before the instruction. */
NG_ALWAYS_INLINE int xy_ea(C55x *c, Insn *in, int words, u32 *xa, u32 *ya)
{
    int x = in->b[1] >> 5, xm = (in->b[1] >> 2) & 7;
    int y = ((in->b[1] & 3) << 1) | (in->b[2] >> 7), ym = (in->b[2] >> 4) & 7;
    u16 *ar = &c->mmr[C55X_AR0], x0 = ar[x], y0 = ar[y], t0, dx, dy;
    if (in->circ | (ST2 & ((1u << x) | (1u << y)))) {
        return circular_xy_ea(c, in, words, xa, ya);
    }
    t0 = c->mmr[ST1 & C55X_ST1_C54CM ? C55X_AR0 : C55X_T0];
    dx = (u16)xmem_step(c, xm, words);
    dy = (u16)xmem_step(c, ym, words);
    *xa = ((u32)c->arh[x] << 16) | (u16)(x0 + (xm == 7 ? t0 : 0));
    *ya = ((u32)c->arh[y] << 16) | (u16)(y0 + (ym == 7 ? t0 : 0));
    ar[y] = (u16)(y0 + dy);
    if (dx) { /* one register for both: Xmem's change stays */
        ar[x] = (u16)(x0 + dx);
    }
    return 1;
}

/* The coefficient operand Cmem: *CDP, *CDP+, *CDP-, *(CDP + T0) (AR0 for
 * T0 under C54CM) [ISA Table 6-2, mm]. */
NG_ALWAYS_INLINE int cmem_ea(C55x *c, Insn *in, int words, u32 *addr)
{
    int mm = in->b[2] & 3;
    Ptr p;
    if (!(in->circ | (ST2 & C55X_ST2_CDPLC))) {
        u16 *reg = &c->mmr[C55X_CDP], t0 = c->mmr[ST1 & C55X_ST1_C54CM ? C55X_AR0 : C55X_T0];
        *addr = ((u32)c->mmr[C55X_CDPH] << 16) | *reg;
        *reg = (u16)(*reg + (mm == 3 ? t0 : mm == 1 ? words
                                        : mm        ? -words
                                                    : 0));
        return 1;
    }
    if (!get_ptr(c, in, 8, &p)) {
        return 0;
    }
    *addr = ((u32)c->mmr[C55X_CDPH] << 16) | ptr_at(&p, 0);
    if (mm == 3) {
        *p.reg = ptr_plus(&p, (s16)c->mmr[ST1 & C55X_ST1_C54CM ? C55X_AR0 : C55X_T0]);
    } else if (mm) {
        *p.reg = ptr_plus(&p, mm == 1 ? words : -words);
    }
    return 1;
}

/* ---- the batch from the image's reset path on ---- */

static s64 signed_shift(C55x *c, int d, s64 x, int sw);

/* MOV Xmem, Ymem / MOV dbl(Xmem), dbl(Ymem); with readport() Xmem and with
 * writeport() Ymem is a port. */
static int i_mov_xy(C55x *c, Insn *in)
{
    u32 xa, ya, v;
    u16 w;
    if ((in->b[2] & 0x0C) == 0) {
        return xy_ea(c, in, 2, &xa, &ya) && rd32(c, xa, 0, &v) && wr32(c, ya, 0, v);
    }
    return xy_ea(c, in, 1, &xa, &ya) && rd(c, xa, in->port == PORT_READ, &w) &&
           wr(c, ya, in->port == PORT_WRITE, w);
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

/* ADD K16, Smem: in the D-unit ALU, both shifted left by 16 bits; the flags
 * are accumulator 0's */
static int i_add_k16_smem(C55x *c, Insn *in)
{
    u32 a;
    int io;
    u16 v;
    s64 r;
    if (!smem_ea(c, in, 1, &a, &io) || !rd(c, a, io, &v)) {
        return 0;
    }
    set_carry(c, (u32)v + imm16(in, 2) > 0xFFFF); /* at bit 31 whatever M40 says */
    r = d_limit(c, 0, (d_ext16(c, v) + d_ext16(c, imm16(in, 2))) * 65536, 0, 0);
    return wr(c, a, io, (u16)(r >> 16));
}

/* ADD/SUB K16 << #SHFT, [ACx,] ACy and ADD/SUB K16 << #16 */
static int i_addsub_k16_shift(C55x *c, Insn *in)
{
    int s = in->b[3] >> 6, d = (in->b[3] >> 4) & 3, sh, sub;
    if (in->b[0] == 0x7A) {
        sh = 16;
        sub = (in->b[3] & 0x0E) == 0x02;
    } else {
        sh = in->b[3] & 0xF;
        sub = in->b[0] == 0x71;
    }
    d_addsub(c, d, sx40(c55x_ac(c, s)), signed_shift(c, d, d_ext16(c, imm16(in, 1)), sh), sub);
    return 1;
}

/* MOV K16 << #16, ACx / MOV K16 << #SHFT, ACx */
static int i_mov_k16_shift(C55x *c, Insn *in)
{
    int d = (in->b[3] >> 4) & 3, sh = in->b[0] == 0x7A ? 16 : in->b[3] & 0xF;
    set_ac(c, d, (u64)signed_shift(c, d, d_ext16(c, imm16(in, 1)), sh) & M40MASK);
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

/* NEG [src,] dst: 0 - src */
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
    r = sx40((u64)(x - m) & M40MASK);
    if (((u64)x & 0xFFFFFFFFull) >= ((u64)m & 0xFFFFFFFFull)) {
        ST0 |= C55X_ST0_CARRY;
    } else {
        ST0 = (u16)(ST0 & ~C55X_ST0_CARRY);
    }
    if (r != (s64)(s32)r) {
        ST0 |= acov_bit(dst);
    }
    set_ac(c, dst, (r >= 0 ? (u64)r * 2u + 1u : (u64)x * 2u) & M40MASK);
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
    s64 ext;
    int io;
    if (!smem_ea(c, in, 2, &a, &io) || !rd32(c, a, io, &v)) {
        return 0;
    }
    ext = (ST1 & C55X_ST1_SXMD) ? (s64)(s32)v : (s64)v;
    set_ac(c, (in->b[2] >> 4) & 3, (u64)ext & M40MASK);
    return 1;
}

/* ADD dbl(Lmem), [ACx,] ACy / SUB dbl(Lmem), [ACx,] ACy / SUB ACx,
 * dbl(Lmem), ACy: the long word sign extended under SXMD [HYP] */
static int i_addsub_lmem(C55x *c, Insn *in)
{
    u32 a, v;
    int io, s = in->b[2] >> 6, d = (in->b[2] >> 4) & 3, op = (in->b[2] >> 1) & 7;
    s64 m;
    if ((ST1 & C55X_ST1_C16) && (ST1 & C55X_ST1_C54CM)) { /* [TRM 2.10.2.3] */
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
    set_ac(c, in->b[0] & 3, (u64)signed_shift(c, in->b[0] & 3, d_ext16(c, v), 16) & M40MASK);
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

/* MOV k12, BK03/BK47/BKC/CSR/BRC0/BRC1, MOV k9, PDP, MOV k7, DPH,
 * and in the first revision MOV k7, MDP05/MDP67 [IMG] */
static int i_mov_k12(C55x *c, Insn *in)
{
    u16 k = (u16)((in->b[1] << 4) | (in->b[2] >> 4));
    switch (in->b[2] & 0xF) {
    case 0x0:
        c->mmr[C55X_DPH] = k & 0x7F;
        return 1;
    case 0x1:
    case 0x2:
        if (!c->rev1) {
            return unmodelled(c, in, "this form");
        }
        return mmr_write(c, (in->b[2] & 0xF) == 1 ? C55X_MDP05 : C55X_MDP67, k);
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
    if (d < 4) {
        return unmodelled(c, in, "an accumulator operand");
    }
    if (op != 1 && d >= 8) { /* circular as the pointer is [ISA AADD] */
        Ptr p;
        if (!get_ptr(c, in, d - 8, &p)) {
            return 0;
        }
        *p.reg = ptr_plus(&p, op == 0 ? (s16)v : -(s16)v);
        return 1;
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

/* XCC / XCCPART [ISA XCC]: 96h, not paired, and 9Fh, paired with the
 * instruction before, control the next instruction (pair) [IMG: the MP3
 * decoder's 96h at 031D91 must keep both halves of the pair after it from
 * running]. 9Eh controls the instruction before it, its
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
    c->skip = t ? 0 : kind;
    return 1;
}

/* The D-unit signed shift of x, a 40-bit value, for accumulator d [ISA
 * SFTS]: overflow at bit 31 (M40 = 0) or 39, saturated under SATD; none
 * under C54CM. */
static s64 signed_shift(C55x *c, int d, s64 x, int sw)
{
    int top = (ST1 & C55X_ST1_M40) ? 39 : 31;
    if (!(ST1 & C55X_ST1_C54CM)) {
        s64 lost = sw < 0 ? (x >> -sw) >> top : x >> (top - sw);
        if (lost != 0 && lost != -1) {
            ST0 |= acov_bit(d);
            if (ST1 & C55X_ST1_SATD) {
                return x < 0 ? -((s64)1 << top) : ((s64)1 << top) - 1;
            }
        }
    }
    return sx40(sw < 0 ? (u64)(x >> -sw) : (u64)x << sw);
}

/* The shift count in Tx [ISA SFTS]: clamped to -32..31, *far set when it was
 * beyond; its 6 low bits under C54CM, -32..-17 taken modulo 16. */
static int shift_count(C55x *c, int t, int *far)
{
    int n = (s16)c->mmr[C55X_T0 + t];
    *far = 0;
    if (ST1 & C55X_ST1_C54CM) {
        n = ((n & 63) ^ 32) - 32;
        return n < -16 ? n + 16 : n;
    }
    if (n < -32 || n > 31) {
        *far = 1;
        return n < 0 ? -32 : 31;
    }
    return n;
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

/* Accumulator s as the shifter takes it: 40 bits under M40 or C54CM, else
 * bits 31-0 extended under SXMD [ISA SFTS]. */
static s64 shift_in(C55x *c, int s)
{
    u64 v = c55x_ac(c, s);
    if (ST1 & (C55X_ST1_M40 | C55X_ST1_C54CM)) {
        return sx40(v);
    }
    return (ST1 & C55X_ST1_SXMD) ? (s64)(s32)(u32)v : (s64)(u32)v;
}

/* Signed shift of accumulator s into d. */
static void sfts_acc(C55x *c, int d, int s, int sw)
{
    set_ac(c, d, (u64)signed_shift(c, d, shift_in(c, s), sw) & M40MASK);
}

/* SFTSC: the same, the last bit shifted out to CARRY, 0 for no shift. */
static void sftsc_acc(C55x *c, int d, int s, int sw)
{
    int bits = (ST1 & (C55X_ST1_M40 | C55X_ST1_C54CM)) ? 40 : 32;
    s64 x = shift_in(c, s);
    set_carry(c, sw ? (int)((x >> (sw > 0 ? bits - sw : -sw - 1)) & 1) : 0);
    set_ac(c, d, (u64)signed_shift(c, d, x, sw) & M40MASK);
}

/* SFTS[C] / SFTL ACx, #SHIFTW[, ACy] */
static int i_sft_acc(C55x *c, Insn *in)
{
    int d = in->b[1] >> 6, s = (in->b[1] >> 4) & 3, sw = (s8)(u8)(in->b[2] << 2) >> 2;
    if ((in->b[1] & 0xF) == 7) {
        sftl_acc(c, d, s, sw);
    } else if ((in->b[1] & 0xF) == 6) {
        sftsc_acc(c, d, s, sw);
    } else {
        sfts_acc(c, d, s, sw);
    }
    return 1;
}

/* SFTL / SFTS[C] ACx, Tx[, ACy]: the signed ones report a count beyond
 * -32..31 as an overflow */
static int i_sft_tx(C55x *c, Insn *in)
{
    int d = in->b[1] >> 6, s = (in->b[1] >> 4) & 3, far;
    int t = shift_count(c, (in->b[1] >> 2) & 3, &far);
    if (in->b[1] & 2) {
        sftsc_acc(c, d, s, t);
    } else if (in->b[1] & 1) {
        sfts_acc(c, d, s, t);
    } else {
        sftl_acc(c, d, s, t);
        return 1;
    }
    if (far) {
        ST0 |= acov_bit(d);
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

/* The multiplier: 17 x 17 bits, doubled under FRCT, 18000h x 18000h (the
 * 17-bit -8000h) saturated under SMUL, FRCT and SATD. */
static s64 mul17(C55x *c, s32 a, s32 b)
{
    s64 p = (s64)a * b;
    if (ST1 & C55X_ST1_FRCT) {
        if ((ST3 & ST3_SMUL) && (ST1 & C55X_ST1_SATD) && a == -32768 && b == -32768) {
            return 0x7FFFFFFF;
        }
        p *= 2;
    }
    return p;
}

/* Rounding [TRM 2.10.3, RDM]: to +infinity (RDM = 0) or to the nearest
 * (RDM = 1), bits 15-0 then 0. ROUND, SATR and LMS (keep) leave them under
 * C54CM. */
static s64 rounded(C55x *c, s64 v, int keep)
{
    u32 low = (u32)v & 0xFFFF;
    if (!(ST2 & ST2_RDM) || low > 0x8000 || (low == 0x8000 && (v & 0x10000))) {
        v += 0x8000;
    }
    return keep && (ST1 & C55X_ST1_C54CM) ? v : v & ~(s64)0xFFFF;
}

/* What a MAC gives accumulator d: M40(rnd(acc + p)) (sub: acc - p), the
 * overflow found after rounding; CARRY stays as it is. */
static s64 mac_sum(C55x *c, int d, s64 acc, s64 p, int sub, int rnd, int m40)
{
    s64 r = sub ? acc - p : acc + p;
    if (rnd) {
        r = rounded(c, r, 0);
    }
    return d_limit(c, d, r, m40, rnd);
}

/* ACy = acc + p (sub: acc - p); acc NULL for a plain product, which has its
 * overflow detected per M40 if ovf. */
static void mac_store(C55x *c, int d, const s64 *acc, s64 p, int sub, int rnd, int ovf)
{
    s64 r;
    if (acc || ovf) {
        r = mac_sum(c, d, acc ? *acc : 0, p, sub, rnd, (ST1 & C55X_ST1_M40) != 0);
    } else {
        r = rnd ? rounded(c, p, 0) : p;
    }
    set_ac(c, d, (u64)r & M40MASK);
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
 * operands unsigned in MPYMU [IMG: the 32-bit multiply at 01F78E needs that
 * for its low words; the manual's "sign extended to 17 bits" cannot be]; U (T3 = Smem) loads T3 with it. */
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
 * align ACx on a signed 40-bit value; EXP gives n - 8 (0 for ACx = 0), NEXP
 * 8 - n (8000h for ACx = 0) and MANT ACx aligned on a signed 32-bit value,
 * shifted left by n - 8 [ISA EXP, MANT::NEXP] */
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
        c->mmr[C55X_T0 + t] = (u16)(v ? 8 - n : 0x8000);
        v = n >= 8 ? v * ((s64)1 << (n - 8)) : v >> (8 - n);
        set_ac(c, in->b[1] >> 6, (u64)v & M40MASK);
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
        s64 acc = sx40(c55x_ac(c, d));
        d_addsub(c, d, acc, signed_shift(c, d, shift_in(c, s), sw), op == 4);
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
    d_addsub(c, d, sx40(c55x_ac(c, s)), signed_shift(c, d, x, sw), op == 1);
    return 1;
}

/* ---- the rest of Table 6-1, from the manual [ISA, by mnemonic] ---- */

/* A shift by Tx for accumulator d, as signed_shift; a count beyond
 * -32..31 is an overflow too. */
static s64 shift_by_tx(C55x *c, int d, s64 x, int t)
{
    int far, n = shift_count(c, t, &far);
    if (far) {
        ST0 |= acov_bit(d);
    }
    return signed_shift(c, d, x, n);
}

static s64 acc40(C55x *c, int n)
{
    return sx40(c55x_ac(c, n));
}

static void put_acc(C55x *c, int n, s64 v)
{
    set_ac(c, n, (u64)v & M40MASK);
}

/* BCNT ACx, ACy, TCx, Tx: the ones in ACx AND ACy; TCx = an odd number */
static int i_bcnt(C55x *c, Insn *in)
{
    int n = popcount64(c55x_ac(c, (in->b[1] >> 4) & 3) & c55x_ac(c, in->b[2] >> 6));
    c->mmr[C55X_T0 + ((in->b[2] >> 4) & 3)] = (u16)n;
    set_tc(c, in->b[2] & 1, n & 1);
    return 1;
}

/* CMPAND / CMPOR[U] src RELOP dst, [!]TCy, TCx */
static int i_cmp_logic(C55x *c, Insn *in)
{
    int y = (ST0 & (in->b[2] & 2 ? C55X_ST0_TC2 : C55X_ST0_TC1)) != 0;
    int s = in->b[1] >> 4, d = in->b[2] >> 4, uns = (in->b[2] >> 2) & 1, r;
    if (s < 4 && d < 4) {
        r = relop(in->b[1] >> 2, ac_cmp(c, s, uns), ac_cmp(c, d, uns));
    } else {
        u16 a = get_r16(c, s), b = get_r16(c, d);
        r = uns ? relop(in->b[1] >> 2, a, b) : relop(in->b[1] >> 2, (s16)a, (s16)b);
    }
    if (in->b[2] & 8) {
        y = !y;
    }
    set_tc(c, in->b[2] & 1, (in->b[1] & 3) == 1 ? r && y : r || y);
    return 1;
}

/* ROL BitOut, src, BitIn, dst / ROR BitIn, src, BitOut, dst: BitIn and
 * BitOut are CARRY or TC2 */
static int i_rotate(C55x *c, Insn *in)
{
    int s = in->b[1] >> 4, d = in->b[2] >> 4, right = (in->b[2] >> 3) & 1;
    int bits = d >= 4 ? 16 : (ST1 & C55X_ST1_M40) ? 40
                                                  : 32;
    u64 mask = ((u64)1 << bits) - 1, v = logic_val(c, s) & mask;
    u64 bit_in = (ST0 & (in->b[2] & 2 ? C55X_ST0_TC2 : C55X_ST0_CARRY)) != 0;
    int out = (int)((v >> (right ? 0 : bits - 1)) & 1);
    v = right ? v >> 1 | bit_in << (bits - 1) : (v << 1 | bit_in) & mask;
    if (d < 4) {
        set_ac(c, d, v);
    } else {
        set_r16(c, d, (u16)v);
    }
    if (in->b[2] & 1) {
        set_tc(c, 1, out);
    } else {
        set_carry(c, out);
    }
    return 1;
}

/* |ACx(32-16)|, from the multiplier: x 1 or -1 */
static s64 mac_abs(C55x *c, int n)
{
    s32 h = ac_hi17(c, n);
    return mul17(c, h, h < 0 ? -1 : 1);
}

/* ADD[R]V, ROUND, SAT[R] [ACx,] ACy */
static int i_addv_round_sat(C55x *c, Insn *in)
{
    int d = in->b[1] >> 6, s = (in->b[1] >> 4) & 3, rnd = in->b[1] & 1;
    int m40 = (ST1 & C55X_ST1_M40) != 0;
    s64 v = acc40(c, s);
    switch ((in->b[1] >> 1) & 7) {
    case 0:
        put_acc(c, d, mac_sum(c, d, acc40(c, d), mac_abs(c, s), 0, rnd, m40));
        return 1;
    case 5:
        put_acc(c, d, d_limit(c, d, rounded(c, v, 1), m40, 1));
        return 1;
    default: /* SAT[R]: to 32 bits whatever M40 and SATD say */
        if (rnd) {
            v = rounded(c, v, 1);
        }
        if (v != (s64)(s32)v) {
            ST0 |= acov_bit(d);
            v = v < 0 ? -(s64)0x80000000ll : 0x7FFFFFFFll;
            if (rnd && !(ST1 & C55X_ST1_C54CM)) {
                v &= ~(s64)0xFFFF;
            }
        }
        put_acc(c, d, v);
        return 1;
    }
}

/* ADD / SUB ACx << Tx, ACy and SFTCC ACx, TCx */
static int i_5a(C55x *c, Insn *in)
{
    int d = in->b[1] >> 6, s = (in->b[1] >> 4) & 3;
    if (in->b[1] & 2) { /* SFTCC: a left shift while there are two sign bits */
        u64 v = c55x_ac(c, d);
        int t = v == 0 || ((v >> 31) ^ (v >> 30)) & 1;
        if (!t) {
            set_ac(c, d, v << 1 & M40MASK);
        }
        set_tc(c, in->b[1] & 1, t);
        return 1;
    }
    {
        s64 x = shift_by_tx(c, d, shift_in(c, s), (in->b[1] >> 2) & 3);
        d_addsub(c, d, acc40(c, d), x, in->b[1] & 1);
        return 1;
    }
}

/* SWAP, SWAPP, SWAP4 [ISA Table 6-2, kkkkkk] */
static int i_swap(C55x *c, Insn *in)
{
    static const struct
    {
        u8 a, b, n; /* FSSS numbers of the first two, and how many pairs */
    } pair[64] = {
        [0x00] = { 0, 2, 1 },
        [0x01] = { 1, 3, 1 },
        [0x04] = { 4, 6, 1 },
        [0x05] = { 5, 7, 1 },
        [0x08] = { 8, 10, 1 },
        [0x09] = { 9, 11, 1 },
        [0x0C] = { 12, 4, 1 },
        [0x0D] = { 13, 5, 1 },
        [0x0E] = { 14, 6, 1 },
        [0x0F] = { 15, 7, 1 },
        [0x10] = { 0, 2, 2 },
        [0x14] = { 4, 6, 2 },
        [0x18] = { 8, 10, 2 },
        [0x1C] = { 12, 4, 2 },
        [0x1E] = { 14, 6, 2 },
        [0x2C] = { 12, 4, 4 },
        [0x38] = { 8, 9, 1 },
    };
    int k = in->b[1] & 0x3F, i;
    if (!pair[k].n) {
        return unmodelled(c, in, "a reserved swap");
    }
    for (i = 0; i < pair[k].n; i++) {
        int a = pair[k].a + i, b = pair[k].b + i;
        if (a < 4) {
            u64 v = c55x_ac(c, a);
            set_ac(c, a, c55x_ac(c, b));
            set_ac(c, b, v);
        } else {
            u16 v = get_r16(c, a);
            set_r16(c, a, get_r16(c, b));
            set_r16(c, b, v);
        }
    }
    return 1;
}

/* AND / OR / XOR k16 << #16, [ACx,] ACy */
static int i_logic_k16_hi(C55x *c, Insn *in)
{
    logic_to(c, (in->b[3] >> 4) & 3, c55x_ac(c, in->b[3] >> 6), (u64)imm16(in, 1) << 16,
             ((in->b[3] >> 1) & 7) - 2);
    return 1;
}

/* ---- the dual-operand instructions, 80h-87h ---- */

/* A 24-bit value and a 16-bit one, as the D-unit ALU works on them when it
 * is split. */
typedef struct
{
    s32 hi, lo;
} Dual;

static Dual dual_acc(C55x *c, int n)
{
    s64 v = acc40(c, n);
    Dual r;
    r.hi = (s32)(v >> 16);
    r.lo = (s16)(u16)v;
    return r;
}

static Dual dual_words(C55x *c, u16 hi, u16 lo)
{
    Dual r;
    r.hi = (s32)d_ext16(c, hi);
    r.lo = (s16)lo;
    return r;
}

/* acc = a op b on both halves: overflow at bits 31 and 15, each saturated
 * by itself under SATD; CARRY from bit 31. Under C54CM only the high half's
 * overflow counts and nothing is saturated [ISA ADD dual]. */
static void dual_alu(C55x *c, int acc, Dual a, Dual b, int sub_hi, int sub_lo)
{
    s32 hi = sub_hi ? a.hi - b.hi : a.hi + b.hi, lo = sub_lo ? a.lo - b.lo : a.lo + b.lo;
    u32 ua = (u32)a.hi & 0xFFFF, ub = (u32)b.hi & 0xFFFF;
    int c54 = (ST1 & C55X_ST1_C54CM) != 0, sat = !c54 && (ST1 & C55X_ST1_SATD);
    set_carry(c, sub_hi ? ua >= ub : ua + ub > 0xFFFF);
    if (hi != (s16)hi) {
        ST0 |= acov_bit(acc);
        hi = !sat ? hi : hi < 0 ? -0x8000
                                : 0x7FFF;
    }
    if (lo != (s16)lo && !c54) {
        ST0 |= acov_bit(acc);
        lo = !sat ? lo : lo < 0 ? -0x8000
                                : 0x7FFF;
    }
    set_ac(c, acc, (u64)((u32)hi & 0xFFFFFF) << 16 | ((u32)lo & 0xFFFF));
}

/* MOV ACx, Xmem, Ymem: LO to Xmem, HI to Ymem */
static int i_mov_ac_xy(C55x *c, Insn *in)
{
    u32 xa, ya, v = (u32)c55x_ac(c, in->b[2] & 3);
    return xy_ea(c, in, 1, &xa, &ya) && wr(c, xa, 0, (u16)v) && wr(c, ya, 0, (u16)(v >> 16));
}

/* ADD / SUB / MOV Xmem, Ymem, ACx */
static int i_81(C55x *c, Insn *in)
{
    int d = in->b[2] & 3, op = (in->b[2] >> 2) & 3;
    u32 xa, ya;
    u16 x, y;
    if (!xy_ea(c, in, 1, &xa, &ya) || !rd(c, xa, 0, &x) || !rd(c, ya, 0, &y)) {
        return 0;
    }
    if (op == 2) { /* LO(ACx) = Xmem :: HI(ACx) = Ymem */
        s64 hi = d_limit(c, d, d_ext16(c, y) * 65536, 0, 1);
        set_ac(c, d, ((u64)hi & M40MASK) | x);
    } else {
        s64 a = signed_shift(c, d, d_ext16(c, x), 16), b = signed_shift(c, d, d_ext16(c, y), 16);
        d_addsub(c, d, a, b, op);
    }
    return 1;
}

/* One MAC unit's work: ACn = the product, or ACn +/- it, or (ACn >> 16) +
 * it. */
enum
{
    MU_NONE = 0,
    MU_MPY,
    MU_MAC,
    MU_MAS,
    MU_MAC16
};

NG_ALWAYS_INLINE s64 mac_unit(C55x *c, int op, int n, s64 p, int rnd, int m40)
{
    s64 acc = op == MU_MPY ? 0 : acc40(c, n);
    if (op == MU_MAC16) {
        acc >>= 16;
    }
    return mac_sum(c, n, acc, p, op == MU_MAS, rnd, m40);
}

/* The two MACs of 82h-85h: Xmem x Cmem for ACx :: Ymem x Cmem for ACy, and
 * AMAR Xmem :: Ymem x Cmem. Bits uu: the first makes Xmem and Ymem
 * unsigned, the second Cmem, and the first DD is ACx [IMG: the 32 x 32-bit
 * multiplies at 021079-02108D, whose low words are the unsigned ones, only
 * work this way]. */
NG_ALWAYS_INLINE int dual_mac(C55x *c, Insn *in, int x_op, int y_op)
{
    int b = in->b[3], x_acc = (b >> 4) & 3, y_acc = (b >> 2) & 3, rnd = b & 1;
    int m40 = (b & 2) || (ST1 & C55X_ST1_M40);
    u32 xa, ya, ca;
    u16 x = 0, y, k;
    s32 kv;
    s64 rx = 0, ry;
    if (!xy_ea(c, in, 1, &xa, &ya) || !cmem_ea(c, in, 1, &ca) || (x_op && !rd(c, xa, 0, &x)) ||
        !rd(c, ya, 0, &y) || !rd(c, ca, 0, &k)) {
        return 0;
    }
    kv = b & 0x40 ? (s32)k : (s16)k;
    if (x_op) {
        rx = mac_unit(c, x_op, x_acc, mul17(c, b & 0x80 ? (s32)x : (s16)x, kv), rnd, m40);
    }
    ry = mac_unit(c, y_op, y_acc, mul17(c, b & 0x80 ? (s32)y : (s16)y, kv), rnd, m40);
    if (x_op) {
        put_acc(c, x_acc, rx);
    }
    put_acc(c, y_acc, ry);
    return 1;
}

/* One function for each pair of operations: dual_ACx_ACy, "none" for
 * AMAR Xmem. */
#define DUAL_MAC(name, x_op, y_op)          \
    static int name(C55x *c, Insn *in)      \
    {                                       \
        return dual_mac(c, in, x_op, y_op); \
    }
DUAL_MAC(dual_mpy_mpy, MU_MPY, MU_MPY)
DUAL_MAC(dual_mac_mpy, MU_MAC, MU_MPY)
DUAL_MAC(dual_mas_mpy, MU_MAS, MU_MPY)
DUAL_MAC(dual_none_mpy, MU_NONE, MU_MPY)
DUAL_MAC(dual_mac_mac, MU_MAC, MU_MAC)
DUAL_MAC(dual_mas_mac, MU_MAS, MU_MAC)
DUAL_MAC(dual_mac16_mac, MU_MAC16, MU_MAC)
DUAL_MAC(dual_none_mac, MU_NONE, MU_MAC)
DUAL_MAC(dual_mas_mac16, MU_MAS, MU_MAC16)
DUAL_MAC(dual_none_mac16, MU_NONE, MU_MAC16)
DUAL_MAC(dual_mpy_mac16, MU_MPY, MU_MAC16)
DUAL_MAC(dual_mac16_mac16, MU_MAC16, MU_MAC16)
DUAL_MAC(dual_none_mas, MU_NONE, MU_MAS)
DUAL_MAC(dual_mas_mas, MU_MAS, MU_MAS)

/* AMAR Xmem, Ymem, Cmem */
static int i_amar_xyc(C55x *c, Insn *in)
{
    u32 a, b;
    return xy_ea(c, in, 1, &a, &b) && cmem_ea(c, in, 1, &a);
}

/* FIRSADD / FIRSSUB: ACy += ACx(32-16) x Cmem :: ACx = (Xmem << 16) +/-
 * (Ymem << 16) */
static int i_firs(C55x *c, Insn *in)
{
    int b = in->b[3], ax = b >> 6, ay = (b >> 2) & 3;
    u32 xa, ya, ca;
    u16 x, y, k;
    s64 r;
    if (b & 2) {
        return unmodelled(c, in, "bit U"); /* the syntax has no T3 = */
    }
    if (!xy_ea(c, in, 1, &xa, &ya) || !cmem_ea(c, in, 1, &ca) || !rd(c, xa, 0, &x) ||
        !rd(c, ya, 0, &y) || !rd(c, ca, 0, &k)) {
        return 0;
    }
    r = mac_unit(c, MU_MAC, ay, mul17(c, ac_hi17(c, ax), (s16)k), b & 1, (ST1 & C55X_ST1_M40) != 0);
    d_addsub(c, ax, signed_shift(c, ax, d_ext16(c, x), 16), signed_shift(c, ax, d_ext16(c, y), 16),
             (b >> 4) & 1);
    put_acc(c, ay, r);
    return 1;
}

/* 86h: MPYM / MACM / MASM of Xmem x Ymem, MASM / MACM of Xmem x Tx ::
 * MOV Ymem << #16, LMS, SQDST, ABDST */
static int i_86(C55x *c, Insn *in)
{
    int b = in->b[3], op = b >> 5, p1 = (in->b[2] >> 2) & 3, p2 = in->b[2] & 3, rnd = b & 1;
    int m40 = (ST1 & C55X_ST1_M40) != 0;
    s16 t = (s16)c->mmr[C55X_T0 + ((b >> 2) & 3)];
    u32 xa, ya;
    u16 x, y;
    s64 r, xh, yh;
    if (!xy_ea(c, in, 1, &xa, &ya) || !rd(c, xa, 0, &x) || !rd(c, ya, 0, &y)) {
        return 0;
    }
    if (op < 6 && (b & 2)) { /* U: T3 = Xmem */
        c->mmr[C55X_T0 + 3] = x;
    }
    if (op < 4) { /* ACy = ACx op Xmem x Ymem; [IMG] the first u is Xmem's */
        s64 acc = op == 0 ? 0 : acc40(c, p1);
        r = mul17(c, b & 8 ? (s32)x : (s16)x, b & 4 ? (s32)y : (s16)y);
        if (op == 2) {
            acc >>= 16;
        }
        put_acc(c, p2, mac_sum(c, p2, acc, r, op == 3, rnd, m40 || (b & 0x10)));
        return 1;
    }
    if (op < 6) {
        r = mac_unit(c, op == 4 ? MU_MAS : MU_MAC, p1, mul17(c, (s16)x, t), rnd, m40);
        put_acc(c, p2, signed_shift(c, p2, d_ext16(c, y), 16));
        put_acc(c, p1, r);
        return 1;
    }
    xh = signed_shift(c, p1, d_ext16(c, x), 16);
    if (op == 6) { /* LMS: ACy += Xmem x Ymem :: ACx = rnd(ACx + (Xmem << 16)) */
        s64 sum = acc40(c, p1);
        u64 m = m40 ? M40MASK : 0xFFFFFFFFull;
        r = mac_unit(c, MU_MAC, p2, mul17(c, (s16)x, (s16)y), 0, m40);
        set_carry(c, ((u64)sum & m) + ((u64)xh & m) > m);
        put_acc(c, p1, d_limit(c, p1, rounded(c, sum + xh, 1), m40, 1));
        put_acc(c, p2, r);
        return 1;
    }
    /* SQDST / ABDST: ACy += HI(ACx) squared, or its absolute value :: ACx =
     * (Xmem << 16) - (Ymem << 16) */
    yh = signed_shift(c, p1, d_ext16(c, y), 16);
    r = b & 0x10 ? mac_abs(c, p1) : mul17(c, ac_hi17(c, p1), ac_hi17(c, p1));
    r = mac_unit(c, MU_MAC, p2, r, rnd, m40);
    d_addsub(c, p1, xh, yh, 1);
    put_acc(c, p2, r);
    return 1;
}

/* Accumulator n shifted by sw for a store of its low or high word [ISA MOV
 * ACx, Smem]: the input 40 bits, signed under SXMD unless uns; rounded if
 * rnd; if sat, a result that does not fit in 32 bits is saturated. */
static u32 store_value(C55x *c, int n, int sw, int uns, int rnd, int sat)
{
    u64 v = c55x_ac(c, n);
    s64 x = !uns && (ST1 & C55X_ST1_SXMD) ? sx40(v) : (s64)v, r;
    int top = uns ? 32 : 31, over;
    s64 lost = sw < 0 ? (x >> -sw) >> top : x >> (top - sw);
    over = lost != 0 && (uns || lost != -1);
    r = sw < 0 ? x >> -sw : (s64)((u64)x << sw);
    if (rnd) {
        r = rounded(c, r, 0);
        if (!over) {
            lost = r >> top;
            over = lost != 0 && (uns || lost != -1);
        }
    }
    if (over && sat) {
        return uns ? 0xFFFFFFFFu : x < 0 ? 0x80000000u
                                         : 0x7FFFFFFFu;
    }
    return (u32)(u64)r;
}

/* Under C54CM the SST bit saturates what these instructions store. */
static int sst_on(C55x *c)
{
    return (ST1 & C55X_ST1_C54CM) && (ST3 & 1);
}

/* 87h: an operation on Xmem :: MOV HI(ACx << T2), Ymem (ACy for ADD, SUB),
 * the accumulator stored being the one before the operation */
static int i_87(C55x *c, Insn *in)
{
    int b = in->b[3], op = b >> 5, s = (in->b[2] >> 2) & 3, d = in->b[2] & 3, far;
    u32 xa, ya, w;
    u16 x;
    s64 r;
    if (sst_on(c)) {
        return unmodelled(c, in, "saturation on store (SST)");
    }
    if (!xy_ea(c, in, 1, &xa, &ya) || !rd(c, xa, 0, &x)) {
        return 0;
    }
    w = store_value(c, op == 4 || op == 5 ? d : s, shift_count(c, 2, &far), 0, 0, 0);
    if (op < 3) { /* MPYM / MACM / MASM Xmem, Tx, ACy */
        s16 t = (s16)c->mmr[C55X_T0 + ((b >> 2) & 3)];
        if (b & 2) {
            c->mmr[C55X_T0 + 3] = x;
        }
        r = mac_unit(c, op == 0 ? MU_MPY : op == 1 ? MU_MAC
                                                   : MU_MAS,
                     d, mul17(c, (s16)x, t), b & 1, (ST1 & C55X_ST1_M40) != 0);
    } else {
        r = signed_shift(c, d, d_ext16(c, x), 16);
        if (op == 4) {
            r = d_sum(c, d, acc40(c, s), r, 0);
        } else if (op == 5) {
            r = d_sum(c, d, r, acc40(c, s), 1);
        }
    }
    put_acc(c, d, r);
    return wr(c, ya, in->port == PORT_WRITE, (u16)(w >> 16));
}

/* RESET [ISA Table 5-6]: ST0-ST2, T2 and IFR0-1; then the reset vector */
static int i_reset(C55x *c, Insn *in)
{
    (void)in;
    c->mmr[C55X_T0 + 2] = 0;
    c->mmr[C55X_IFR0] = 0;
    c->mmr[C55X_IFR1] = 0;
    c->mmr[C55X_DP] &= 0x7F;
    ST0 = 0x3800;
    ST1 = 0x2920;
    ST2 = 0x7000;
    c->loops = 0;
    c->rpt_state = 0;
    return c55x_reset_to(c, (u32)c->mmr[C55X_IVPD] << 8);
}

/* ---- Smem with Cmem, or with a register ---- */

static u32 next_word(u32 a)
{
    return (a & ~0xFFFFu) | ((a + 1) & 0xFFFF);
}

/* DELAY Smem: the word copied to the next address (never circular) */
static int i_delay(C55x *c, Insn *in)
{
    u32 a;
    int io;
    u16 v;
    return smem_ea(c, in, 1, &a, &io) && rd(c, a, io, &v) && wr(c, next_word(a), io, v);
}

/* MACM[R]Z / MPYM[R] / MACM[R] / MASM[R] [T3 = ]Smem, Cmem, ACx */
static int i_mac_cmem(C55x *c, Insn *in)
{
    static const u8 unit[4] = { MU_MPY, MU_MAC, MU_MAS, MU_NONE };
    int b = in->b[2], d = (b >> 4) & 3, z = in->b[0] == 0xD0, io;
    u32 a, ca;
    u16 v, k;
    if (!smem_ea(c, in, 1, &a, &io) || !cmem_ea(c, in, 1, &ca) || !rd(c, a, io, &v) ||
        !rd(c, ca, 0, &k)) {
        return 0;
    }
    if (b & 0x80) {
        c->mmr[C55X_T0 + 3] = v;
    }
    put_acc(c, d, mac_unit(c, z ? MU_MAC : unit[(b >> 2) & 3], d, mul17(c, (s16)v, (s16)k), (b >> 6) & 1, (ST1 & C55X_ST1_M40) != 0));
    return !z || wr(c, next_word(a), io, v);
}

/* The registers DCh loads from and E5h stores to memory, by the bits that
 * number them: with xx10 and with xx11 at the end of a load (10xx, 11xx of
 * a store). */
static const u8 ctl_reg[16] = { C55X_DP, C55X_CDP, C55X_BSA01, C55X_BSA01 + 1,
                                C55X_BSA01 + 2, C55X_BSA01 + 3, C55X_BSAC, C55X_SP,
                                C55X_SSP, C55X_BK03, C55X_BK47, C55X_BKC,
                                C55X_DPH, C55X_MDP05, C55X_MDP67, C55X_PDP };
static const u8 loop_reg[8] = { C55X_CSR, C55X_BRC0, C55X_BRC1, C55X_TRN0, C55X_TRN1, 0, 0, 0 };

/* MOV Smem, DP ... TRN1 */
static int i_load_ctl(C55x *c, Insn *in)
{
    int r = in->b[2] & 1 ? loop_reg[(in->b[2] >> 4) & 7] : ctl_reg[in->b[2] >> 4];
    u16 v;
    if (rev1_only((u32)r) && !c->rev1) {
        return unmodelled(c, in, "this register");
    }
    if (!smem_rd(c, in, &v)) {
        return 0;
    }
    return mmr_write(c, (u32)r, v); /* it knows their widths, and BRS1 */
}

/* MOV DP ... TRN1, Smem */
static int i_store_ctl(C55x *c, Insn *in)
{
    int r = in->b[2] & 4 ? loop_reg[(in->b[2] >> 4) & 7] : ctl_reg[in->b[2] >> 4];
    if (rev1_only((u32)r) && !c->rev1) {
        return unmodelled(c, in, "this register");
    }
    return smem_wr(c, in, c->mmr[r]);
}

/* ADD / SUB / MOV Smem << Tx and ADDSUB2CC Smem, ACx, Tx, TC1, TC2, ACy */
static int i_dd(C55x *c, Insn *in)
{
    int b = in->b[2], s = b >> 6, d = (b >> 4) & 3, t = (b >> 2) & 3, op = b & 3;
    int sub = op == 2 ? !(ST0 & C55X_ST0_TC1) : op;
    u16 v;
    s64 x;
    if (!smem_rd(c, in, &v)) {
        return 0;
    }
    x = d_ext16(c, v);
    x = op == 2 && (ST0 & C55X_ST0_TC2) ? signed_shift(c, d, x, 16) : shift_by_tx(c, d, x, t);
    if (op == 3) {
        if (b & 0x40) {
            x = d_limit(c, d, rounded(c, x, 0), (ST1 & C55X_ST1_M40) != 0, 1);
        }
        put_acc(c, d, x);
    } else {
        d_addsub(c, d, acc40(c, s), x, sub);
    }
    return 1;
}

/* DEh: ADDSUBCC, ADD / SUB with Smem << #16, ADDSUB / SUBADD Tx, Smem */
static int i_de(C55x *c, Insn *in)
{
    int b = in->b[2], s = b >> 6, d = (b >> 4) & 3, op = b & 0xF, sub;
    int tc1 = (ST0 & C55X_ST0_TC1) != 0, tc2 = (ST0 & C55X_ST0_TC2) != 0;
    u16 v, carry = ST0 & C55X_ST0_CARRY;
    s64 x;
    if (!smem_rd(c, in, &v)) {
        return 0;
    }
    if (op & 8) { /* HI(ACx) = Smem +/- Tx :: LO(ACx) = Smem -/+ Tx */
        u16 t = c->mmr[C55X_T0 + s];
        dual_alu(c, d, dual_words(c, v, v), dual_words(c, t, t), op & 1, !(op & 1));
        return 1;
    }
    if (op == 2 && tc2) { /* ADDSUBCC with two conditions: a move */
        put_acc(c, d, d_limit(c, d, acc40(c, s), (ST1 & C55X_ST1_M40) != 0, 0));
        return 1;
    }
    x = signed_shift(c, d, d_ext16(c, v), 16);
    if (op == 6) {
        d_addsub(c, d, x, acc40(c, s), 1);
        return 1;
    }
    sub = op == 5 || op == 4 ? op == 5 : !(op == 1 ? tc2 : tc1);
    d_addsub(c, d, acc40(c, s), x, sub);
    /* ADD can only set CARRY and SUB only clear it [TRM 2.10.1.2] */
    if (op == 4) {
        ST0 |= carry;
    } else if (op == 5 && !carry) {
        ST0 = (u16)(ST0 & ~C55X_ST0_CARRY);
    }
    return 1;
}

/* A byte of a word, extended for a register: signed for TAx, by SXMD for
 * an accumulator, unless uns */
static s64 byte_of(C55x *c, u16 w, int low, int uns, int d)
{
    u8 v = (u8)(low ? w : w >> 8);
    return uns || (d < 4 && !(ST1 & C55X_ST1_SXMD)) ? (s64)v : (s64)(s8)v;
}

/* MOV [uns(]high_byte / low_byte(Smem)[)], dst */
static int i_mov_byte_dst(C55x *c, Insn *in)
{
    int d = in->b[2] >> 4;
    u16 w;
    s64 v;
    if (!smem_rd(c, in, &w)) {
        return 0;
    }
    v = byte_of(c, w, in->b[2] & 2, in->b[2] & 1, d);
    if (d < 4) {
        put_acc(c, d, v);
    } else {
        set_r16(c, d, (u16)v);
    }
    return 1;
}

/* MOV low_byte (E1h) / high_byte (E2h) (Smem) << #SHIFTW, ACx */
static int i_mov_byte_shift(C55x *c, Insn *in)
{
    int d = in->b[2] >> 6, sw = (s8)(u8)(in->b[2] << 2) >> 2;
    u16 w;
    if (!smem_rd(c, in, &w)) {
        return 0;
    }
    put_acc(c, d, signed_shift(c, d, byte_of(c, w, in->b[0] == 0xE1, 0, d), sw));
    return 1;
}

/* MOV src, high_byte / low_byte(Smem): the other byte stays */
static int i_mov_src_byte(C55x *c, Insn *in)
{
    u16 v, s = get_r16(c, in->b[2] >> 4);
    u32 a;
    int io;
    if (!smem_ea(c, in, 1, &a, &io) || !rd(c, a, io, &v)) {
        return 0;
    }
    return wr(c, a, io, in->b[2] & 1 ? (u16)((v & 0xFF00) | (s & 0xFF)) : (u16)(s << 8 | (v & 0xFF)));
}

/* ADD Smem, CARRY / SUB Smem, BORROW, [ACx,] ACy */
static int i_add_carry(C55x *c, Insn *in)
{
    int b = in->b[2], s = b >> 6, d = (b >> 4) & 3, sub = (b >> 1) & 1;
    int m40 = (ST1 & C55X_ST1_M40) != 0, cy = (ST0 & C55X_ST0_CARRY) != 0;
    u64 m = m40 ? M40MASK : 0xFFFFFFFFull, ua, ub;
    u16 w;
    s64 x, acc = acc40(c, s);
    if (!smem_rd(c, in, &w)) {
        return 0;
    }
    x = b & 1 ? (s64)w : d_ext16(c, w);
    ua = (u64)acc & m;
    ub = ((u64)x & m) + (u64)(sub ? !cy : cy);
    set_carry(c, sub ? ua >= ub : ua + ub > m);
    x += sub ? !cy : cy;
    put_acc(c, d, d_limit(c, d, sub ? acc - x : acc + x, m40, 0));
    return 1;
}

/* PSH src, Smem / POP dst, Smem: src and dst at the top of the stack, Smem
 * below them; [HYP] the address is formed before SP moves */
static int i_pshpop_smem(C55x *c, Insn *in)
{
    int r = in->b[2] >> 4, io;
    u32 a;
    u16 v, w;
    if (!smem_ea(c, in, 1, &a, &io)) {
        return 0;
    }
    if (!(in->b[2] & 4)) {
        return rd(c, a, io, &v) && push(c, 0, v) && push(c, 0, get_r16(c, r));
    }
    if (!pop(c, 0, &v) || !pop(c, 0, &w)) {
        return 0;
    }
    if (r < 4) {
        c->mmr[ac_base(r)] = v;
    } else {
        set_r16(c, r, v);
    }
    return wr(c, a, io, w);
}

/* The stores of a shifted, rounded or saturated accumulator: E7h (by Tx),
 * E8h (not shifted), E9h and EAh (by #SHIFTW), FAh (that, with the rest) */
static int i_store_shifted(C55x *c, Insn *in)
{
    int b = in->b[2], s = b >> 6, sw = 0, rnd = 0, sat = 0, uns = 0, far;
    u32 v;
    if (sst_on(c)) {
        return unmodelled(c, in, "saturation on store (SST)");
    }
    switch (in->b[0]) {
    case 0xE7:
        sw = shift_count(c, (b >> 4) & 3, &far);
        if (b & 8) { /* 10x% and 11u%: HI() */
            rnd = b & 1;
            sat = (b >> 2) & 1;
            uns = sat && (b & 2);
        }
        break;
    case 0xE8:
        rnd = b & 1;
        sat = (b >> 2) & 1;
        uns = sat && (b & 2);
        break;
    default: /* E9h, EAh SSSHIFTW; FAh uxSHIFTW SSxxx?x% */
        sw = (s8)(u8)(b << 2) >> 2;
        if (in->b[0] == 0xFA) {
            s = in->b[3] >> 6;
            rnd = in->b[3] & 1;
            sat = (in->b[3] >> 2) & 1;
            uns = sat && (b & 0x80);
        }
        break;
    }
    v = store_value(c, s, sw, uns, rnd, sat);
    if (in->b[0] == 0xE9 || (in->b[0] == 0xE7 && !(b & 8))) {
        return smem_wr(c, in, (u16)v); /* LO() */
    }
    return smem_wr(c, in, (u16)(v >> 16));
}

/* MOV [uns(]saturate(ACx)[)], dbl(Lmem) and MOV ACx >> #1, dual(Lmem) */
static int i_store_long(C55x *c, Insn *in)
{
    int s = (in->b[2] >> 4) & 3, io;
    u32 a, v;
    if (sst_on(c)) {
        return unmodelled(c, in, "saturation on store (SST)");
    }
    if ((in->b[2] & 0xF) == 0xD) {
        u32 w = (u32)c55x_ac(c, s);
        v = ((u32)(d_ext16(c, (u16)(w >> 16)) >> 1) & 0xFFFF) << 16 |
            ((u32)(d_ext16(c, (u16)w) >> 1) & 0xFFFF);
    } else {
        v = store_value(c, s, 0, (in->b[2] >> 1) & 1, 0, 1);
    }
    return smem_ea(c, in, 2, &a, &io) && wr32(c, a, io, v);
}

/* EEh: the dual 16-bit arithmetic with dual(Lmem) and ACx, or Tx twice */
static int i_dual_lmem(C55x *c, Insn *in)
{
    int b = in->b[2], s = b >> 6, d = (b >> 4) & 3, op = (b >> 1) & 7, io;
    u16 t = c->mmr[C55X_T0 + s];
    u32 a, v;
    Dual m, x;
    if (!smem_ea(c, in, 2, &a, &io) || !rd32(c, a, io, &v)) {
        return 0;
    }
    m = dual_words(c, (u16)(v >> 16), (u16)v);
    x = op < 3 ? dual_acc(c, s) : dual_words(c, t, t);
    switch (op) {
    case 0: /* ACy = ACx + Lmem */
        dual_alu(c, d, x, m, 0, 0);
        break;
    case 1: /* ACy = ACx - Lmem */
    case 3: /* ACx = Tx - Lmem */
        dual_alu(c, d, x, m, 1, 1);
        break;
    case 2: /* ACy = Lmem - ACx */
    case 5: /* ACx = Lmem - Tx */
        dual_alu(c, d, m, x, 1, 1);
        break;
    case 4:
        dual_alu(c, d, m, x, 0, 0);
        break;
    case 6: /* ADDSUB: + in the high half, - in the low one */
        dual_alu(c, d, m, x, 0, 1);
        break;
    default: /* SUBADD */
        dual_alu(c, d, m, x, 1, 0);
        break;
    }
    return 1;
}

/* MAXDIFF / MINDIFF ACx, ACy, ACz, ACw, and with D the 40-bit pair of them:
 * ACw = ACy - ACx, ACz the larger (smaller) of the two, and a 0 for ACx or
 * a 1 for ACy shifted into the top of TRNx. Without D both halves do so on
 * their own, the high one with TRN0 and the low one with TRN1. [IMG] The
 * fields, as the cellular DSP's Viterbi decoder uses them: ACz, ACx in the
 * second byte, ACy, ACw in the third. */
static int i_maxdiff(C55x *c, Insn *in)
{
    int z = in->b[1] >> 6, x = (in->b[1] >> 4) & 3, y = in->b[2] >> 6, w = (in->b[2] >> 4) & 3;
    int min = (in->b[1] & 2) != 0;
    u64 ax = c55x_ac(c, x), ay = c55x_ac(c, y);
    u16 *t0 = &c->mmr[C55X_TRN0], *t1 = &c->mmr[C55X_TRN1];
    if (in->b[1] & 1) {
        s64 sx = ac_signed(c, x), sy = ac_signed(c, y);
        int take_x = min ? sx < sy : sx > sy;
        u16 *t = in->b[2] & 1 ? t1 : t0;
        *t = (u16)(*t >> 1 | (take_x ? 0 : 0x8000));
        d_addsub(c, w, sx40(ay), sx40(ax), 1);
        set_ac(c, z, take_x ? ax : ay);
    } else {
        s16 xh = (s16)(ax >> 16), yh = (s16)(ay >> 16), xl = (s16)ax, yl = (s16)ay;
        int hi = min ? xh < yh : xh > yh, lo = min ? xl < yl : xl > yl;
        *t0 = (u16)(*t0 >> 1 | (hi ? 0 : 0x8000));
        *t1 = (u16)(*t1 >> 1 | (lo ? 0 : 0x8000));
        dual_alu(c, w, dual_acc(c, y), dual_acc(c, x), 1, 1);
        set_ac(c, z, ((hi ? ax : ay) & 0xFFFFFF0000u) | ((lo ? ax : ay) & 0xFFFFu));
    }
    return 1;
}

/* EFh: MOV between Cmem and Smem, dbl(Lmem) */
static int i_mov_cmem(C55x *c, Insn *in)
{
    int op = (in->b[2] >> 2) & 3, words = op & 2 ? 2 : 1, io;
    u32 a, ca, v;
    u16 w;
    if (!smem_ea(c, in, words, &a, &io) || !cmem_ea(c, in, words, &ca)) {
        return 0;
    }
    switch (op) {
    case 0:
        return rd(c, ca, 0, &w) && wr(c, a, io, w);
    case 1:
        return rd(c, a, io, &w) && wr(c, ca, 0, w);
    case 2:
        return rd32(c, ca, 0, &v) && wr32(c, a, io, v);
    default:
        return rd32(c, a, io, &v) && wr32(c, ca, 0, v);
    }
}

typedef struct
{
    const char *bits;
    Handler fn;
} HandlerOf;

/* By the opcode's bit pattern in c55x_ops.h. */
static const HandlerOf handlers[] = {
    { "0010000E", i_nop },
    { "0101111E10000000", i_nop },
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
    { "01111010xxxxxxxxxxxxxxxxxxxx110x", i_idle },
    { "0001011Ekkkkkkkkkkkk0100", i_mov_k12 },
    { "0001011Ekkkkkkkkkkkk0101", i_mov_k12 },
    { "0001011Ekkkkkkkkkkkk0110", i_mov_k12 },
    { "0001011Ekkkkkkkkkkkk1000", i_mov_k12 },
    { "0001011Ekkkkkkkkkkkk1001", i_mov_k12 },
    { "0001011Ekkkkkkkkkkkk1010", i_mov_k12 },
    { "0001011Exxxkkkkkkkkk0011", i_mov_k12 },
    { "0001011Exxxxxkkkkkkk0000", i_mov_k12 },
    { "0001011Exxxxxkkkkkkk0001", i_mov_k12 },
    { "0001011Exxxxxkkkkkkk0010", i_mov_k12 },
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
    { "0001000EDDSS0110xxSHIFTW", i_sft_acc },
    { "0001000ExxSS1010SSddxxxt", i_bcnt },
    { "0001001EFSSScc01FDDD0utt", i_cmp_logic },
    { "0001001EFSSScc01FDDD1utt", i_cmp_logic },
    { "0001001EFSSScc10FDDD0utt", i_cmp_logic },
    { "0001001EFSSScc10FDDD1utt", i_cmp_logic },
    { "0001001EFSSSxx11FDDD0xvv", i_rotate },
    { "0001001EFSSSxx11FDDD1xvv", i_rotate },
    { "0101010EDDSS000%", i_addv_round_sat },
    { "0101010EDDSS101%", i_addv_round_sat },
    { "0101010EDDSS110%", i_addv_round_sat },
    { "0101101EDDSSss00", i_5a },
    { "0101101EDDSSss01", i_5a },
    { "0101101EDDxxxx1t", i_5a },
    { "0101110EDDSSss10", i_sft_tx },
    { "0101111E00kkkkkk", i_swap },
    { "01111010kkkkkkkkkkkkkkkkSSDD010x", i_logic_k16_hi },
    { "01111010kkkkkkkkkkkkkkkkSSDD011x", i_logic_k16_hi },
    { "01111010kkkkkkkkkkkkkkkkSSDD100x", i_logic_k16_hi },
    { "10000000XXXMMMYYYMMM10SS", i_mov_ac_xy },
    { "10000001XXXMMMYYYMMM00DD", i_81 },
    { "10000001XXXMMMYYYMMM01DD", i_81 },
    { "10000001XXXMMMYYYMMM10DD", i_81 },
    { "10000010XXXMMMYYYMMM00mmuuDDDDg%", dual_mpy_mpy },
    { "10000010XXXMMMYYYMMM01mmuuDDDDg%", dual_mac_mpy },
    { "10000010XXXMMMYYYMMM10mmuuDDDDg%", dual_mas_mpy },
    { "10000010XXXMMMYYYMMM11mmuuxxDDg%", dual_none_mpy },
    { "10000011XXXMMMYYYMMM00mmuuDDDDg%", dual_mac_mac },
    { "10000011XXXMMMYYYMMM01mmuuDDDDg%", dual_mas_mac },
    { "10000011XXXMMMYYYMMM10mmuuDDDDg%", dual_mac16_mac },
    { "10000011XXXMMMYYYMMM11mmuuxxDDg%", dual_none_mac },
    { "10000100XXXMMMYYYMMM00mmuuDDDDg%", dual_mas_mac16 },
    { "10000100XXXMMMYYYMMM01mmuuxxDDg%", dual_none_mac16 },
    { "10000100XXXMMMYYYMMM10mmuuDDDDg%", dual_mpy_mac16 },
    { "10000100XXXMMMYYYMMM11mmuuDDDDg%", dual_mac16_mac16 },
    { "10000101XXXMMMYYYMMM00mmuuxxDDg%", dual_none_mas },
    { "10000101XXXMMMYYYMMM01mmuuDDDDg%", dual_mas_mas },
    { "10000101XXXMMMYYYMMM10mmxxxxxxxx", i_amar_xyc },
    { "10000101XXXMMMYYYMMM11mmDDx0DDU%", i_firs },
    { "10000101XXXMMMYYYMMM11mmDDx1DDU%", i_firs },
    { "10000110XXXMMMYYYMMMxxDD000guuU%", i_86 },
    { "10000110XXXMMMYYYMMMSSDD001guuU%", i_86 },
    { "10000110XXXMMMYYYMMMSSDD010guuU%", i_86 },
    { "10000110XXXMMMYYYMMMSSDD011guuU%", i_86 },
    { "10000110XXXMMMYYYMMMDDDD100xssU%", i_86 },
    { "10000110XXXMMMYYYMMMDDDD101xssU%", i_86 },
    { "10000110XXXMMMYYYMMMDDDD110xxxx%", i_86 },
    { "10000110XXXMMMYYYMMMDDDD1110xxn%", i_86 },
    { "10000110XXXMMMYYYMMMDDDD1111xxn%", i_86 },
    { "10000111XXXMMMYYYMMMSSDD000xssU%", i_87 },
    { "10000111XXXMMMYYYMMMSSDD001xssU%", i_87 },
    { "10000111XXXMMMYYYMMMSSDD010xssU%", i_87 },
    { "10000111XXXMMMYYYMMMSSDD100xxxxx", i_87 },
    { "10000111XXXMMMYYYMMMSSDD101xxxxx", i_87 },
    { "10000111XXXMMMYYYMMMSSDD110xxxxx", i_87 },
    { "10010100xxxxxxxx", i_reset },
    { "10110110AAAAAAAI", i_delay },
    { "11010000AAAAAAAIU%DDxxmm", i_mac_cmem },
    { "11010001AAAAAAAIU%DD00mm", i_mac_cmem },
    { "11010001AAAAAAAIU%DD01mm", i_mac_cmem },
    { "11010001AAAAAAAIU%DD10mm", i_mac_cmem },
    { "11011100AAAAAAAI0000xx10", i_load_ctl },
    { "11011100AAAAAAAI0001xx10", i_load_ctl },
    { "11011100AAAAAAAI0010xx10", i_load_ctl },
    { "11011100AAAAAAAI0011xx10", i_load_ctl },
    { "11011100AAAAAAAI0100xx10", i_load_ctl },
    { "11011100AAAAAAAI0101xx10", i_load_ctl },
    { "11011100AAAAAAAI0110xx10", i_load_ctl },
    { "11011100AAAAAAAI0111xx10", i_load_ctl },
    { "11011100AAAAAAAI1000xx10", i_load_ctl },
    { "11011100AAAAAAAI1001xx10", i_load_ctl },
    { "11011100AAAAAAAI1010xx10", i_load_ctl },
    { "11011100AAAAAAAI1011xx10", i_load_ctl },
    { "11011100AAAAAAAI1100xx10", i_load_ctl },
    { "11011100AAAAAAAI1110xx10", i_load_ctl },
    { "11011100AAAAAAAI1101xx10", i_load_ctl },
    { "11011100AAAAAAAI1111xx10", i_load_ctl },
    { "11011100AAAAAAAIx000xx11", i_load_ctl },
    { "11011100AAAAAAAIx001xx11", i_load_ctl },
    { "11011100AAAAAAAIx010xx11", i_load_ctl },
    { "11011100AAAAAAAIx011xx11", i_load_ctl },
    { "11011100AAAAAAAIx100xx11", i_load_ctl },
    { "11011101AAAAAAAISSDDss00", i_dd },
    { "11011101AAAAAAAISSDDss01", i_dd },
    { "11011101AAAAAAAISSDDss10", i_dd },
    { "11011101AAAAAAAIx%DDss11", i_dd },
    { "11011110AAAAAAAISSDD0000", i_de },
    { "11011110AAAAAAAISSDD0001", i_de },
    { "11011110AAAAAAAISSDD0010", i_de },
    { "11011110AAAAAAAISSDD0100", i_de },
    { "11011110AAAAAAAISSDD0101", i_de },
    { "11011110AAAAAAAISSDD0110", i_de },
    { "11011110AAAAAAAIssDD1000", i_de },
    { "11011110AAAAAAAIssDD1001", i_de },
    { "11011111AAAAAAAIFDDD000u", i_mov_byte_dst },
    { "11011111AAAAAAAIFDDD001u", i_mov_byte_dst },
    { "11011111AAAAAAAISSDD100u", i_add_carry },
    { "11011111AAAAAAAISSDD101u", i_add_carry },
    { "11100001AAAAAAAIDDSHIFTW", i_mov_byte_shift },
    { "11100010AAAAAAAIDDSHIFTW", i_mov_byte_shift },
    { "11100100AAAAAAAIFSSSx0xx", i_pshpop_smem },
    { "11100100AAAAAAAIFDDDx1xx", i_pshpop_smem },
    { "11100101AAAAAAAIFSSS01x0", i_mov_src_byte },
    { "11100101AAAAAAAIFSSS01x1", i_mov_src_byte },
    { "11100101AAAAAAAI000010xx", i_store_ctl },
    { "11100101AAAAAAAI000110xx", i_store_ctl },
    { "11100101AAAAAAAI001010xx", i_store_ctl },
    { "11100101AAAAAAAI001110xx", i_store_ctl },
    { "11100101AAAAAAAI010010xx", i_store_ctl },
    { "11100101AAAAAAAI010110xx", i_store_ctl },
    { "11100101AAAAAAAI011010xx", i_store_ctl },
    { "11100101AAAAAAAI011110xx", i_store_ctl },
    { "11100101AAAAAAAI100010xx", i_store_ctl },
    { "11100101AAAAAAAI100110xx", i_store_ctl },
    { "11100101AAAAAAAI101010xx", i_store_ctl },
    { "11100101AAAAAAAI101110xx", i_store_ctl },
    { "11100101AAAAAAAI110010xx", i_store_ctl },
    { "11100101AAAAAAAI111010xx", i_store_ctl },
    { "11100101AAAAAAAI110110xx", i_store_ctl },
    { "11100101AAAAAAAI111110xx", i_store_ctl },
    { "11100101AAAAAAAIx00011xx", i_store_ctl },
    { "11100101AAAAAAAIx00111xx", i_store_ctl },
    { "11100101AAAAAAAIx01011xx", i_store_ctl },
    { "11100101AAAAAAAIx01111xx", i_store_ctl },
    { "11100101AAAAAAAIx10011xx", i_store_ctl },
    { "11100111AAAAAAAISSss00xx", i_store_shifted },
    { "11100111AAAAAAAISSss10x%", i_store_shifted },
    { "11100111AAAAAAAISSss11u%", i_store_shifted },
    { "11101000AAAAAAAISSxxx0x%", i_store_shifted },
    { "11101000AAAAAAAISSxxx1u%", i_store_shifted },
    { "11101001AAAAAAAISSSHIFTW", i_store_shifted },
    { "11101010AAAAAAAISSSHIFTW", i_store_shifted },
    { "11101011AAAAAAAIxxSS10u1", i_store_long },
    { "11101011AAAAAAAIxxSS1101", i_store_long },
    { "0001000EDDSS1100SSDDnnnn", i_maxdiff },
    { "0001000EDDSS1101SSDDxxxr", i_maxdiff },
    { "0001000EDDSS1110SSDDxxxx", i_maxdiff },
    { "0001000EDDSS1111SSDDxxxr", i_maxdiff },
    { "11101110AAAAAAAISSDD000x", i_dual_lmem },
    { "11101110AAAAAAAISSDD001x", i_dual_lmem },
    { "11101110AAAAAAAISSDD010x", i_dual_lmem },
    { "11101110AAAAAAAIssDD011x", i_dual_lmem },
    { "11101110AAAAAAAIssDD100x", i_dual_lmem },
    { "11101110AAAAAAAIssDD101x", i_dual_lmem },
    { "11101110AAAAAAAIssDD110x", i_dual_lmem },
    { "11101110AAAAAAAIssDD111x", i_dual_lmem },
    { "11101111AAAAAAAIxxxx00mm", i_mov_cmem },
    { "11101111AAAAAAAIxxxx01mm", i_mov_cmem },
    { "11101111AAAAAAAIxxxx10mm", i_mov_cmem },
    { "11101111AAAAAAAIxxxx11mm", i_mov_cmem },
    { "11111010AAAAAAAIxxSHIFTWSSxxx0x%", i_store_shifted },
    { "11111010AAAAAAAIuxSHIFTWSSxxx1x%", i_store_shifted },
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
    c->ram_words = C55X_RAM_WORDS;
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

void c55x_rev1(C55x *c, u32 ram_words)
{
    c->rev1 = 1;
    c->ram_words = ram_words;
    /* Reset [US 6658578]: SXMD, INTM, TC1, TC2 and the host-only modes set;
     * the others clear [HYP]. */
    rev1_set_status(c, 0, 0x0600);
    rev1_set_status(c, 1, 0x0401);
    rev1_set_status(c, 2, 0);
    rev1_set_status(c, 3, 0x000F);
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
 * names its partner as the next instruction (AADD/AMOV/ASUB with bit 3 of
 * the last byte set [HYP]). An XCC 9Eh after it controls it. */
static int pairs_with(const Insn *in, const Insn *next)
{
    if (par_bit(next) || next->b[0] == 0x9F || next->b[0] == 0x9E) {
        return 1;
    }
    return (in->b[0] & 0xFE) == 0x14 && (in->b[2] & 0x08);
}

static int quiet_decode(C55x *c, u32 pc, Insn *in)
{
    int saved = c->stopped, ok;
    c->stopped = C55X_STOP_UNMODELLED; /* stop() then keeps why as it is */
    ok = decode(c, pc, in);
    c->stopped = saved;
    return ok;
}

/* What a skipped instruction still does under XCCPART: its address phase
 * (pointer modifications, and the address-unit instructions). */
static int address_phase(C55x *c, Insn *in)
{
    const char *syn = op_of(in)->syn;
    u32 a;
    int io;
    if (!strncmp(syn, "AADD", 4) || !strncmp(syn, "ASUB", 4) || !strncmp(syn, "AMOV", 4) ||
        !strncmp(syn, "AMAR", 4)) {
        return in->fn(c, in);
    }
    if (in->fn == i_swap && (in->b[1] & 0x3F) != 0 && (in->b[1] & 0x3E) != 0x10 &&
        (in->b[1] & 0x3F) != 1) {
        return in->fn(c, in); /* ARx and Tx are swapped in the address phase */
    }
    if (strstr(syn, "Xmem") && !xy_ea(c, in, strstr(syn, "dbl(Xmem)") ? 2 : 1, &a, &a)) {
        return 0;
    }
    if (in->smem >= 0 && !smem_ea(c, in, strstr(syn, "Lmem") ? 2 : 1, &a, &io)) {
        return 0;
    }
    return !strstr(syn, "Cmem") || cmem_ea(c, in, strstr(syn, "Lmem") ? 2 : 1, &a);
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
NG_ALWAYS_INLINE void block_repeat(C55x *c, u32 start, u32 end)
{
    int k;
    u32 rsa, rea;
    u16 *brc;
    if (!(ST1 & C55X_ST1_BRAF)) {
        c->loops = 0; /* cleared by software */
        return;
    }
    if (!c->loops) {
        return;
    }
    do { /* [IMG] two loops may end at the same instruction */
        k = (c->loops & 2) ? 1 : 0;
        rsa = ((u32)c->mmr[k ? C55X_RSA1H : C55X_RSA0H] << 16) | c->mmr[k ? C55X_RSA1L : C55X_RSA0L];
        rea = ((u32)c->mmr[k ? C55X_REA1H : C55X_REA0H] << 16) | c->mmr[k ? C55X_REA1L : C55X_REA0L];
        if (c->pc != end) {
            if (c->pc < rsa || c->pc > rea) { /* branched out of the loop */
                c->loops = (u8)(c->loops & ~(1u << k));
            }
            break;
        }
        if (rea < start || rea >= end) {
            break;
        }
        brc = &c->mmr[k ? C55X_BRC1 : C55X_BRC0];
        if (*brc) {
            (*brc)--;
            c->pc = rsa;
            return;
        }
        c->loops = (u8)(c->loops & ~(1u << k));
    } while (c->loops);
    if (!c->loops) {
        ST1 = (u16)(ST1 & ~C55X_ST1_BRAF);
    }
}

/* The CPU registers, for run_pair, as whole words of 64 bits. */
#define REG_WORDS (C55X_MMRS / 4)
/* Those with ST0, ST1, the accumulators, ARn, Tn, CDP and DP. */
#define LOW_WORDS (C55X_BK47 / 4)

typedef struct
{
    u64 mmr[REG_WORDS];
    u64 arh;
} Regs;

NG_ALWAYS_INLINE void save_regs(const C55x *c, Regs *r, int words)
{
    int i;
    for (i = 0; i < words; i++) {
        memcpy(&r->mmr[i], &c->mmr[4 * i], 8);
    }
    memcpy(&r->arh, c->arh, 8);
}

/* v with each bit b changed from before as b has it. */
NG_ALWAYS_INLINE u64 merged(u64 v, u64 b, u64 before)
{
    u64 mask = b ^ before;
    return (v & ~mask) | (b & mask);
}

/* Whether an instruction uses TAx register tax (4-15, as FDDD names it) in
 * the address phase: as a pointer or an index of a memory operand. */
static int addresses_with(const Insn *in, int tax)
{
    const char *syn = op_of(in)->syn;
    int xmem = strstr(syn, "Xmem") != NULL;
    if (in->fn == i_xcc && !(in->b[1] & 0x80)) {
        return 1; /* its condition is tested in the address phase */
    }
    if (xmem && (tax == 8 + (in->b[1] >> 5) ||
                 tax == 8 + (((in->b[1] & 3) << 1) | (in->b[2] >> 7)))) {
        return 1;
    }
    if (in->smem >= 0 && (in->smem & 1) && (in->smem & 0x1F) != 0x11) {
        return tax == 8 + (in->smem >> 5) || tax < 6;
    }
    return tax < 6 && (xmem || strstr(syn, "Cmem"));
}

/* The registers (bits 4-15, as FDDD numbers them) an instruction changes in
 * the pipeline's address phase, before a parallel one reads its operands:
 * what AADD, ASUB and AMOV load, and the pointers a memory operand moves.
 * Not a pointer the instruction also loads. */
static u16 address_phase_regs(const Insn *in)
{
    const char *syn = op_of(in)->syn, *d;
    u16 r = 0;
    if (in->fn == i_aadd) {
        return (u16)((1u << (in->b[2] >> 4)) & 0xFFF0u);
    }
    if (in->fn == i_amov_d16) {
        return (u16)((1u << (in->b[3] >> 4)) & 0xFFF0u);
    }
    if (strstr(syn, "Xmem")) {
        r = (u16)(0x100u << (in->b[1] >> 5));
        if (strstr(syn, "Ymem")) {
            r |= (u16)(0x100u << (((in->b[1] & 3) << 1) | (in->b[2] >> 7)));
        }
    } else if (in->smem >= 0 && (in->smem & 1) && (in->smem & 0x1F) != 0x11 && !in->mmap) {
        r = (u16)(0x100u << (in->smem >> 5));
    }
    d = r ? strstr(op_of(in)->bits, "DDD") : NULL;
    if (d) {
        int at = (int)(d - op_of(in)->bits) - 1;
        int reg = (in->b[at / 8] >> (4 - at % 8)) & 15;
        r &= (u16) ~(1u << reg);
        if (strstr(syn, "pair(")) {
            r &= (u16) ~(1u << ((reg + 1) & 15));
        }
    }
    return r;
}

/* Whether an instruction changes no register from BK47 on but through a
 * memory address. */
static int writes_low(const Insn *in)
{
    static const Handler low[] = {
        i_mov_ac_lmem, i_mov_lmem_ac, i_addsub_lmem, i_mov_smem_dst, i_mov_src_smem,
        i_mov_xy, i_mpym, i_aadd, i_amov_d16, i_smem_shiftw, i_store_shifted, i_mov_hi_smem,
        i_mov_uns_smem, i_addsub_smem, i_addsub_rr, i_addsub_k4, i_addsub_k16, i_mov_k4_dst,
        i_btst, i_sft_tx, i_sft_acc, i_sft1, i_abs, i_neg, i_cmp_rr, i_logic_rr,
        i_logic_smem, i_logic_k8, i_acc_shiftw
    };
    size_t i;
    for (i = 0; i < sizeof low / sizeof low[0]; i++) {
        if (in->fn == low[i]) {
            return !in->mmap;
        }
    }
    return 0;
}

/* The registers a changes in the address phase that b reads as data. */
static u16 early_regs(const Insn *a, const Insn *b)
{
    u16 r = address_phase_regs(a);
    int d;
    for (d = 4; d < 16; d++) {
        if ((r >> d & 1) && addresses_with(b, d)) {
            r &= (u16) ~(1u << d);
        }
    }
    return r;
}

/* A pair's order, when one of the two changes a register in the address
 * phase [ISA]: the other finds the result where it reads the register as
 * data [IMG: the MP3 decoder's ASUB #40h, AR4 || PSH AR3, AR4 at 033A88
 * must push the AR4 after it; the cellular DSP's MOV *AR2+, *AR3 ||
 * MOV AR2, T3 at 845476 must keep the AR2 after it, the place of the next
 * ring buffer in a table]. Memory addresses are made in the same phase,
 * from the registers as they were. */
static void set_pair(Slot *s, Tag *t)
{
    if (!early_regs(&s->a, &s->b) && early_regs(&s->b, &s->a)) {
        Insn a = s->a;
        s->a = s->b;
        s->b = a;
    }
    t->pair = writes_low(&s->a) ? PAIR_LOW : PAIR_BOTH;
    t->early = early_regs(&s->a, &s->b);
}

/* The second instruction of a pair: both read their register operands
 * before either writes [SPRU371F 1.4, the pipeline's read and write
 * phases], so it runs on the registers as they were before the pair (with
 * the one early names already loaded, see set_pair), and
 * then each bit takes the second's value where it changed it, else the
 * first's. Memory is shared: a memory operand the first writes and the
 * second reads is not modelled [HYP: no program does that]. */
NG_ALWAYS_INLINE int run_second(C55x *c, Insn *b, int skip, int early, Regs *before, int words)
{
    Regs after_a;
    u64 v;
    int i, ok;
    save_regs(c, &after_a, words);
    for (i = 4; early >> i; i++) {
        if (early >> i & 1) {
            int r = i < 8 ? C55X_T0 + i - 4 : C55X_AR0 + i - 8;
            memcpy((u8 *)before->mmr + 2 * r, &c->mmr[r], 2);
        }
    }
    for (i = 0; i < words; i++) {
        memcpy(&c->mmr[4 * i], &before->mmr[i], 8);
    }
    memcpy(c->arh, &before->arh, 8);
    c->insn_pc = b->pc;
    ok = run_or_skip(c, b, skip);
    for (i = 0; i < words; i++) {
        memcpy(&v, &c->mmr[4 * i], 8);
        v = merged(after_a.mmr[i], v, before->mmr[i]);
        memcpy(&c->mmr[4 * i], &v, 8);
    }
    memcpy(&v, c->arh, 8);
    v = merged(after_a.arh, v, before->arh);
    memcpy(c->arh, &v, 8);
    return ok; /* pc: the first's, unless the second branched */
}

/* A pair of two that run, in the pipeline's order. */
static NOINLINE int run_pair(C55x *c, Slot *s, int early)
{
    Regs before;
    save_regs(c, &before, REG_WORDS);
    return s->a.fn(c, &s->a) && run_second(c, &s->b, 0, early, &before, REG_WORDS);
}

/* The same when the first writes_low: the others need no keeping. */
static NOINLINE int run_low_pair(C55x *c, Slot *s, int early)
{
    Regs before;
    save_regs(c, &before, LOW_WORDS);
    return s->a.fn(c, &s->a) && run_second(c, &s->b, 0, early, &before, LOW_WORDS);
}

/* The same when one or both are skipped. */
static NOINLINE int run_skipped_pair(C55x *c, Slot *s, int skip, int early)
{
    Regs before;
    save_regs(c, &before, REG_WORDS);
    return run_or_skip(c, &s->a, skip) &&
           run_second(c, &s->b, skip, early, &before, REG_WORDS);
}

static void note_jump(C55x *c, u32 from, u32 to)
{
    c->jump_from[c->jump_n % C55X_JUMPS] = from;
    c->jump_to[c->jump_n % C55X_JUMPS] = to;
    c->jump_n++;
}

/* Decodes the instruction or pair at pc into s and t; a.next is then the
 * address after it. */
static int decode_step(C55x *c, u32 pc, Slot *s, Tag *t)
{
    t->pc = C55X_NO_PC;
    t->pair = PAIR_NONE;
    t->early = 0;
    if (decode_dual(c, pc, &s->a, &s->b)) {
        /* both read memory before either writes it: the one that loads, if
         * one does, goes first */
        if (stores(&s->a) && !stores(&s->b)) {
            Insn a = s->a;
            s->a = s->b;
            s->b = a;
        }
        set_pair(s, t);
        t->pc = pc;
        return 1;
    }
    if (!decode(c, pc, &s->a)) {
        return 0;
    }
    if (quiet_decode(c, s->a.next, &s->b) && pairs_with(&s->a, &s->b)) {
        s->a.next = s->b.next;
        if (s->b.b[0] == 0x9E) {
            t->pair = PAIR_XCC;
        } else if (s->b.fn != i_nop) { /* a NOP in parallel does nothing */
            set_pair(s, t);
        }
    }
    t->pc = pc;
    return 1;
}

/* Decodes the step at pc into s and t, its place in the cache where there
 * is one. */
static NOINLINE int new_step(C55x *c, u32 pc, Slot *s, Tag *t)
{
    if (!decode_step(c, pc, s, t)) {
        return 0;
    }
    if (c->fast && pc < c->ram_words * 2) {
        /* every byte that decided how it decodes */
        u32 a = pc / 2, last = (s->a.next + INSN_BYTES) / 2;
        for (; a <= last && a < c->ram_words; a++) {
            if (c->mark[a] & MARK_OWN) {
                c55x_idle_drop(c); /* a loop must not write code */
            }
            c->mark[a] |= MARK_CODE;
        }
    }
    return 1;
}

/* A step with a pair, a skip or a single repeat. */
static NOINLINE int complex_step(C55x *c, Slot *s, const Tag *tag, u32 start)
{
    Insn *a = &s->a, *b = &s->b;
    int paired = tag->pair == PAIR_BOTH || tag->pair == PAIR_LOW, skip, ok, repeated;
    u32 end = a->next;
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
    if (tag->pair == PAIR_XCC) { /* instruction || XCC: the XCC decides */
        int t = cond(c, b, b->b[1] & 0x7F, &ok);
        if (!ok) {
            c->pc = start;
            return 0;
        }
        if (!skip && !t) {
            skip = (b->b[1] & 0x80) ? 2 : 1;
        }
    }
    if (!paired) {
        ok = run_or_skip(c, a, skip);
    } else if (skip) {
        ok = run_skipped_pair(c, s, skip, tag->early);
    } else {
        ok = tag->pair == PAIR_LOW ? run_low_pair(c, s, tag->early) : run_pair(c, s, tag->early);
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
            return 1;
        }
        c->rpt_state = 0; /* it may be the last one of a block, too */
    }
    block_repeat(c, start, end);
    return 1;
}

/* The step at start, decoded as s and tag. */
NG_ALWAYS_INLINE int run_step(C55x *c, Slot *s, const Tag *tag, u32 start)
{
    u32 end = s->a.next;
    int ok;
    c->insn_pc = start;
    c->pc = end;
    /* [HYP] one cycle an instruction (pair): the pipeline is not modelled
     * (but see run_pair for the order of reads and writes). */
    c->cycles++;
    if ((tag->pair != PAIR_NONE) | c->rpt_state | c->skip) {
        if (tag->pair != PAIR_LOW || (c->rpt_state | c->skip)) {
            return complex_step(c, s, tag, start);
        }
        ok = run_low_pair(c, s, tag->early);
    } else {
        ok = s->a.fn(c, &s->a);
    }
    if (!ok) {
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

static NOINLINE int uncached_step(C55x *c)
{
    Slot s;
    Tag t;
    c->insn_pc = c->pc;
    return new_step(c, c->pc, &s, &t) && run_step(c, &s, &t, c->pc);
}

NG_ALWAYS_INLINE int step(C55x *c)
{
    u32 pc = c->pc, i = slot_index(pc);
    struct C55xFast *f = c->fast;
    if (!f) {
        return uncached_step(c);
    }
    if (f->tag[i].pc != pc) {
        c->insn_pc = pc;
        if (!new_step(c, pc, &f->slot[i], &f->tag[i])) {
            return 0;
        }
    }
    return run_step(c, &f->slot[i], &f->tag[i], pc);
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
    return ((c->mmr[C55X_IFR0] & c->mmr[C55X_IER0] & 0xFFFC) |
            (c->mmr[C55X_IFR1] & c->mmr[C55X_IER1] & 0x7FF)) != 0;
}

/* What there is to do before the next step but to run it: an interrupt, the
 * idle loop. 0 to run the step then, 1 to look again, -1 to end the run. */
static NOINLINE int between_steps(C55x *c, u64 end)
{
    if (c->asleep) {
        if (!c55x_interrupt_waits(c)) {
            c->cycles = end; /* nothing in here wakes it */
            return -1;
        }
        c->asleep = 0;
    }
    if (c55x_interrupt_waits(c)) {
        u32 at;
        if (c->idling) {
            c55x_settle(c);
        } else if (c->recording) {
            c55x_idle_drop(c);
        }
        at = c->pc;
        if (!take_interrupt(c)) {
            return -1;
        }
        if (c->pc != at) {
            note_jump(c, at, c->pc); /* an interrupt */
        }
        return 0;
    }
    if (c->idling) {
        c55x_idle_skip(c, end);
        return -1;
    }
    if (c->pc == c->watch && c55x_idle_resume(c)) {
        return 1;
    }
    if (c->cycles >= c->idle_next) {
        c55x_idle_record(c, end);
        if (c->yield) {
            c->yield = 0;
            return -1;
        }
        return 1;
    }
    return 0;
}

/* The cycle up to which only between_steps' other reasons can stop the
 * steps. */
static u64 steps_end(const C55x *c, u64 end)
{
    return c->idle_next < end ? c->idle_next : end;
}

C55xStop c55x_run(C55x *c, u64 budget)
{
    u64 end = c->cycles + budget, until = steps_end(c, end);
    if (c->stopped) {
        return (C55xStop)c->stopped;
    }
    for (;;) {
        if ((c->cycles >= until) | c55x_interrupt_waits(c) | c->idling | c->asleep | (c->pc == c->watch)) {
            int what;
            if (c->stopped || c->cycles >= end) {
                break;
            }
            what = between_steps(c, end);
            until = steps_end(c, end);
            if (what > 0) {
                continue;
            }
            if (what < 0) {
                break;
            }
        }
        /* a step that stops the core returns 0 */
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
        f->mark = (u8 *)malloc(c->ram_words);
        f->idle = f->mark ? c55x_idle_new(f->mark) : NULL;
        if (!f->idle) {
            free(f->mark);
            free(f);
            return NULL;
        }
    }
    memset(f->mark, 0, c->ram_words);
    c->fast = f;
    c->mark = f->mark;
    for (i = 0; i < SLOTS; i++) {
        f->tag[i].pc = C55X_NO_PC;
    }
    c55x_idle_drop(c);
    c->idle_next = c->cycles;
    return f;
}

void c55x_fast_free(struct C55xFast *f)
{
    if (f) {
        free(f->idle);
        free(f->mark);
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
    const char *bits = op_of(in)->bits;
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
    if (in->smem >= 0 && in->len > op_of(in)->bytes) {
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
    int i, k, n = 0, total = 0, count = 1, dual = decode_dual(c, pc, &in[0], &in[1]);
    if (!dual && !quiet_decode(c, pc, &in[0])) {
        snprintf(out, (size_t)cap, "%06X: ??", (unsigned)pc);
        return 0;
    }
    if (dual || (quiet_decode(c, pc + (u32)in[0].len, &in[1]) && pairs_with(&in[0], &in[1]))) {
        count = 2;
    }
    n += snprintf(out + n, (size_t)(cap - n), "%06X: ", (unsigned)pc);
    for (i = 0; i < count; i++) {
        int len = !dual ? in[i].len : i ? 0
                                        : (int)(in[0].next - pc);
        for (k = 0; k < len && n < cap - 3; k++) {
            u8 v = 0;
            pbyte(c, pc + (u32)(total + k), &v);
            n += snprintf(out + n, (size_t)(cap - n), "%02X", v);
        }
        total += len;
    }
    for (; n < 8 + 24 && n < cap - 1; n++) {
        out[n] = ' ';
    }
    for (i = 0; i < count && n < cap - 1; i++) {
        n += snprintf(out + n, (size_t)(cap - n), "%s%s%s%s", i ? " || " : "", op_of(&in[i])->syn,
                      in[i].mmap ? " (mmap)" : "", in[i].port ? " (port)" : "");
        n += disasm_fields(&in[i], out + n, cap - n);
    }
    return total;
}

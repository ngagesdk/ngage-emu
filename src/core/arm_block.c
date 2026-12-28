/* ngage-emu: the JIT's front half: finds, decodes and times blocks of code.
 *
 * It gives the interpreter's results in the interpreter's cycles; the
 * interpreter (arm915t.c) is the reference, and tests/lockstep.c compares the
 * two. What the JIT saves is looking at things again that cannot have
 * changed:
 *
 * - The code. The phone runs what its I-cache holds, not what memory holds
 *   (arm915t.c, "memory timing"), so compiled code belongs to an I-cache line
 *   and its contents. Every different line (address and 16 bytes) has a
 *   number, its ID, and JitState.live holds the ID of the line in each set
 *   and way. A block compares the ID each time it enters a line. Changed code
 *   needs nothing else: a store does not reach the I-cache, and a line
 *   filled again with other contents gets another ID. The old block stays,
 *   and is right again if the old contents come back.
 *
 * - The fetch's translation. live has the ID only while the I-TLB is known to
 *   translate the line's page for that privilege; what makes the fast paths
 *   forget a page (arm_fast_drop, NgBus.gen) clears it.
 *
 * - The D-cache and the D-TLB. JitState.rd and .wr hold lines known to be in
 *   the D-cache (for .wr: dirty in a write-back page) on a page the D-TLB
 *   translates, with their host address. A load or store found there costs
 *   nothing beyond the instruction and changes nothing else in the
 *   processor. Every other access runs in the interpreter's handler.
 *
 * - Interrupts, a stop, a changed mapping: only accesses outside the D-cache,
 *   coprocessor writes and writes to the CPSR bring them. They are looked at
 *   after a handler has run (arm_jit_step), and PSR and coprocessor
 *   instructions end a block.
 *
 * Cycles: an instruction whose accesses all hit takes a number of cycles that
 * is known when it is compiled, interlocks included (time_block). So a
 * block looks at the slice's end only where it begins and after a handler,
 * and goes on only if its last instruction, too, is sure to start before
 * the end; the instructions right before the end are interpreted.
 *
 * Code outside the I-cache, the debugger, tracing, injected faults and
 * hooks are left to the interpreter. */
#include "alu.h"
#include "arm_jit.h"
#include "timing.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#if NG_JIT_SH4 /* 3 MB in all, for a computer with 16 */
#define LINES     (1u << 13)
#define MORE      (1u << 11)
#define CODE_SIZE (2u << 20)
#define STEPS     (1u << 14)
#else
#define LINES     (1u << 16) /* different lines remembered, no more than 3/4 of it used */
#define MORE      (1u << 14)
#define CODE_SIZE (32u << 20)
#define STEPS     (1u << 18)
#endif
#define MAX_BOUND 300 /* JitOp.bound, but for the last instructions */

/* A block that begins in some line. */
typedef struct Block
{
    u32 what;  /* block_what; 0: none */
    u32 code;  /* 0: its first instruction is the interpreter's */
    u32 bound; /* JitOp.bound of its first instruction */
} Block;

/* A line and the blocks that begin there, 64 bytes; its index in Jit.line is
 * its ID. */
typedef struct Line
{
    u32 tag;  /* MVA | 1, as in ArmMem.itag; 0: free */
    u32 more; /* where in Jit.more there are others, or 0 */
    u8 bytes[16];
    Block block[3];
    u32 pad;
} Line;

typedef struct More
{
    Block block[5];
    u32 more;
} More;

typedef struct Jit
{
    JitState j;             /* first: ArmCpu.jit points to it */
    u32 id[ARM_IC_SETS][2]; /* as JitState.live, whatever the I-TLB holds; 0: not known */
    /* Pages all of whose lines are in live, as far as id has them: 1 + the
     * address, and the mask. */
    struct
    {
        u32 mva, mask;
    } back[2][256];
    u64 gen;          /* NgBus.gen that live, rd and wr go by */
    u32 idle_pc;      /* ArmCpu.idle_pc that the blocks go by */
    u32 watch_pc;     /* and ArmCpu.watch_pc */
    u64 fill_at;      /* the first instruction's fetch filled its line: */
    u32 fill_pc;      /* when that was done, for which instruction, */
    int fill;         /* and what it cost */
    u32 lines, mores; /* how many are used */
    Line *line;
    More more[MORE];
    u8 line_memory[(LINES + 1u) * sizeof(Line)];
} Jit;

static Jit *jit_of(ArmCpu *c) { return (Jit *)(void *)c->jit; }

/* ---- what is known of the caches ---- */

static void table_clear(JitDTable *t)
{
    u32 k;
    for (k = 0; k < JIT_DLINES; k++) {
        t->key[k] = JIT_NO_LINE;
    }
    memset(t->pages, 0, sizeof t->pages);
}

/* A set of pages of 1 KB in 32 bits: no if it is not in there, else maybe. */
static u32 page_bit(u32 mva) { return 1u << (((mva >> 10) * 0x9E3779B1u) >> 27); }

void arm_jit_dlines_clean(ArmCpu *c)
{
    table_clear(&c->jit->wr[0]);
    table_clear(&c->jit->wr[1]);
}

void arm_jit_dlines_gone(ArmCpu *c)
{
    table_clear(&c->jit->rd[0]);
    table_clear(&c->jit->rd[1]);
    arm_jit_dlines_clean(c);
}

/* The process ID does not reach the address bits that choose the entry. */
void arm_jit_dline_clean(ArmCpu *c, u32 mva)
{
    u32 k = (mva >> 4) & (JIT_DLINES - 1u);
    c->jit->wr[0].key[k] = c->jit->wr[1].key[k] = JIT_NO_LINE;
}

void arm_jit_dline_gone(ArmCpu *c, u32 mva)
{
    u32 k = (mva >> 4) & (JIT_DLINES - 1u);
    c->jit->rd[0].key[k] = c->jit->rd[1].key[k] = JIT_NO_LINE;
    arm_jit_dline_clean(c, mva);
}

static void table_set(const ArmCpu *c, JitDTable *t, u32 va, const u8 *host)
{
    u32 k = (va >> 4) & (JIT_DLINES - 1u);
    t->pages[k / 64u] |= page_bit(cp15_mva(c, va));
    t->key[k] = va & ~15u;
    t->host[k] = (uintptr_t)host - va;
}

/* host: va's byte in ArmMem.ddata. Compiled code does an LDM or STM over
 * several lines only if they follow each other there as they do in memory,
 * so ddata has each way in one piece: two lines in the same way do. */
void arm_jit_dline_read(ArmCpu *c, u32 va, int user, const u8 *host) { table_set(c, &c->jit->rd[user != 0], va, host); }

static int icache_has(const ArmMem *m, u32 mva)
{
    const u32 *t = m->itag[(mva >> 4) & (ARM_IC_SETS - 1u)];
    u32 tag = (mva & ~15u) | 1u;
    return t[0] == tag || t[1] == tag;
}

/* Not a line that a store near its own instruction may hit (arm915t.c,
 * prefetch_ahead): such a store goes into this line or the next. */
void arm_jit_dline_dirty(ArmCpu *c, u32 va, int user, const u8 *host)
{
    u32 mva = cp15_mva(c, va);
    if (!icache_has(&c->mem, mva) && !icache_has(&c->mem, mva - 16u)) {
        table_set(c, &c->jit->wr[user != 0], va, host);
    }
}

void arm_jit_line_filled(ArmCpu *c, u32 set, u32 way)
{
    Jit *b = jit_of(c);
    u32 mva = set << 4;
    b->j.live[0][set][way] = b->j.live[1][set][way] = 0;
    b->id[set][way] = 0; /* worked out when a block starts there */
    for (; mva < JIT_DLINES * 16u; mva += ARM_IC_SETS * 16u) {
        arm_jit_dline_clean(c, mva);
        arm_jit_dline_clean(c, mva + 16u);
    }
}

void arm_jit_lines_gone(ArmCpu *c)
{
    Jit *b = jit_of(c);
    memset(b->j.live, 0, sizeof b->j.live);
    memset(b->id, 0, sizeof b->id);
}

/* NgBus.gen has moved on: any address may be somewhere else now. */
static void forget_mapping(ArmCpu *c, Jit *b)
{
    memset(b->j.live, 0, sizeof b->j.live);
    memset(b->back, 0, sizeof b->back);
    arm_jit_dlines_gone(c);
    b->gen = c->bus->gen;
}

static void table_drop(const ArmCpu *c, JitDTable *t, u32 mva, u32 mask)
{
    u32 k, n, i, pid = c->cp15.fcse_pid;
    for (n = 0; n < JIT_DLINES / 64u; n++) {
        u32 left = 0, page = (mva & ~(JIT_DLINES * 16u - 1u)) + n * 0x400u, pages = t->pages[n], any = 0;
        /* the pages that have lines in this part of the table */
        for (i = 0; pages && i <= ~mask / (JIT_DLINES * 16u) && !any; i++, page += JIT_DLINES * 16u) {
            any = page - mva <= ~mask && (pages & page_bit(page));
        }
        if (!any) {
            continue;
        }
        for (k = n * 64u; k < (n + 1u) * 64u; k++) {
            u32 v = t->key[k], m = v < 0x02000000u ? v | pid : v;
            if ((m & mask) == mva) {
                t->key[k] = JIT_NO_LINE;
            } else if (v != JIT_NO_LINE) {
                left |= page_bit(m);
            }
        }
        t->pages[n] = left;
    }
}

static u32 back_index(u32 mva) { return ((mva >> 12) * 0x9E3779B1u) >> 24; }

void arm_jit_page_gone(ArmCpu *c, int fetch, u32 mva, u32 mask)
{
    Jit *b = jit_of(c);
    const u32 *tag = c->mem.itag[0];
    u32 n, *live[2];
    live[0] = b->j.live[0][0];
    live[1] = b->j.live[1][0];
    if (!fetch) {
        table_drop(c, &b->j.rd[0], mva, mask);
        table_drop(c, &b->j.rd[1], mva, mask);
        table_drop(c, &b->j.wr[0], mva, mask);
        table_drop(c, &b->j.wr[1], mva, mask);
        return;
    }
    for (n = 0; n < ARM_IC_SETS * 2u; n++) {
        u32 stays = (tag[n] & mask) == mva ? 0u : ~0u;
        live[0][n] &= stays;
        live[1][n] &= stays;
    }
    b->back[0][back_index(mva)].mva = b->back[1][back_index(mva)].mva = 0;
}

/* mask: of the part of the page that has the same permissions (0: unknown). */
void arm_jit_page_back(ArmCpu *c, u32 va, int user, u32 mask)
{
    Jit *b = jit_of(c);
    u32 mva = cp15_mva(c, va), page = mva & mask, k = back_index(page), n = 0, end = ARM_IC_SETS * 2u;
    const u32 *tag = c->mem.itag[0], *id = b->id[0];
    u32 *live = b->j.live[user != 0][0];
    if (b->gen != c->bus->gen) {
        forget_mapping(c, b);
    }
    if (mask & 0xC00u) { /* less than a way of the cache */
        mask = ~0x3FFu;
        page = mva & mask;
        n = (mva >> 3) & (ARM_IC_SETS * 2u - 128u);
        end = n + 128u;
    } else if (b->back[user != 0][k].mva == (page | 1u) && b->back[user != 0][k].mask == mask) {
        return;
    } else {
        b->back[user != 0][k].mva = page | 1u;
        b->back[user != 0][k].mask = mask;
        if (mask & 0x1000u) { /* half of a way */
            n = (mva >> 3) & (ARM_IC_SETS * 2u - 512u);
            end = n + 512u;
        }
    }
    for (; n < end; n++) {
        live[n] = (tag[n] & mask) == page ? id[n] : live[n];
    }
}

/* ---- lines and blocks ---- */

static void forget_all(Jit *b)
{
    u32 k;
    memset(b->j.live, 0, sizeof b->j.live);
    memset(b->id, 0, sizeof b->id);
    memset(b->line, 0, LINES * sizeof *b->line);
    memset(b->more, 0, sizeof b->more);
    for (k = 0; k < JIT_JUMPS; k++) {
        b->j.jump[0][k].pc = b->j.jump[1][k].pc = JIT_NO_PC;
    }
    b->lines = 0;
    b->mores = 1;   /* 0 means none */
    b->j.used = 16; /* code at 0 means none */
    b->j.nsteps = 0;
    b->j.link = 0;
    arm_jit_writable(1);
    arm_jit_begin(&b->j);
    arm_jit_writable(0);
    arm_jit_flush(b->j.code, b->j.used);
}

/* 0: no room. */
static u32 line_id(Jit *b, u32 tag, const u8 *bytes)
{
    u32 n = (tag * 0x9E3779B1u ^ ng_rd32le(bytes) * 0x85EBCA77u ^ ng_rd32le(bytes + 8)) * 0xC2B2AE3Du >> 16;
    for (;; n++) {
        Line *l;
        n = (n & (LINES - 1u)) ? n & (LINES - 1u) : 1u;
        l = &b->line[n];
        if (l->tag == tag && !memcmp(l->bytes, bytes, 16)) {
            return n;
        }
        if (!l->tag) {
            if (b->lines == LINES / 4u * 3u) {
                return 0;
            }
            b->lines++;
            l->tag = tag;
            memcpy(l->bytes, bytes, 16);
            return n;
        }
    }
}

int arm_set_engine(ArmCpu *c, ArmEngine engine)
{
    Jit *b;
    if (c->jit) {
        b = jit_of(c);
        arm_jit_release(b->j.code, b->j.size);
        free(b->j.steps);
        free(b);
        c->jit = NULL;
    }
    if (engine == ARM_ENGINE_INTERPRETER) {
        return 1;
    }
    b = (Jit *)calloc(1, sizeof *b);
    if (!b) {
        return 0;
    }
    b->j.cpu = c;
    b->j.size = CODE_SIZE;
    b->j.max_steps = STEPS;
    b->j.steps = (JitStep *)malloc(STEPS * sizeof *b->j.steps);
    b->j.code = b->j.steps ? arm_jit_alloc(CODE_SIZE) : NULL;
    if (!b->j.code) {
        free(b->j.steps);
        free(b);
        return 0;
    }
    c->jit = &b->j;
    b->line = (Line *)(void *)(b->line_memory + (64u - (uintptr_t)b->line_memory % 64u));
    forget_all(b);
    arm_jit_dlines_gone(c);
    b->gen = c->bus->gen;
    b->idle_pc = c->idle_pc;
    b->watch_pc = c->watch_pc;
    return 1;
}

/* ---- decoding ---- */

static void op_const(JitOp *o, u32 rd, u32 v)
{
    o->kind = J_ALU;
    o->op = 0xD; /* MOV */
    o->rd = (u8)rd;
    o->rn = JIT_NO_REG;
    o->has_imm = 1;
    o->imm = v;
}

static void op_alu(JitOp *o, u32 op, u32 rd, u32 rn, u32 rm)
{
    o->kind = J_ALU;
    o->op = (u8)op;
    o->rd = (u8)rd;
    o->rn = (u8)rn;
    o->rm = (u8)rm;
}

static void op_mem(JitOp *o, int load, u32 rd, u32 rn, int size, int sgn)
{
    o->kind = load ? J_LOAD : J_STORE;
    o->rd = (u8)rd;
    o->rn = (u8)rn;
    o->size = (u8)size;
    o->sgn = (u8)sgn;
}

static int is_logical(u32 op) { return op < 2u || op == 8u || op == 9u || op >= 12u; }
static int is_test(u32 op) { return (op & 12u) == 8u; }

static void arm_dp(JitOp *o, u32 i)
{
    u32 op = (i >> 21) & 15u, s = (i >> 20) & 1u, rd = (i >> 12) & 15u, rn = (i >> 16) & 15u;
    int carry = 0;
    if (rd == 15u && s && !is_test(op)) {
        return; /* returns from an exception */
    }
    if (i & (1u << 25)) {
        u32 rot = ((i >> 8) & 15u) * 2u;
        op_alu(o, op, rd, rn, 0);
        o->has_imm = 1;
        o->imm = ng_ror32(i & 0xFFu, rot);
        o->amt = (u8)(rot != 0); /* the carry is imm's bit 31 */
        carry = rot != 0;
    } else {
        op_alu(o, op, rd, rn, i & 15u);
        o->sh = (i >> 5) & 3u;
        if (i & 0x10u) {
            o->by_reg = 1;
            o->rs = (i >> 8) & 15u;
            carry = 1;
            if (o->rs == 15u || o->rm == 15u) {
                o->kind = J_NONE;
                return;
            }
        } else {
            o->amt = (i >> 7) & 31u;
            carry = o->sh || o->amt;
            if (o->rm == 15u && o->sh == SH_ROR && !o->amt) {
                o->kind = J_NONE; /* the carry goes into r15's value: nothing does that */
                return;
            }
        }
    }
    if (s) {
        o->sets = is_logical(op) ? (u8)(JF_N | JF_Z | (carry ? JF_C : 0)) : JF_ALL;
    }
    if (is_test(op)) {
        o->rd = JIT_NO_REG;
    }
    /* MOV and MVN keep their rn: the interpreter waits for it, unused or not. */
}

static void arm_block_transfer(JitOp *o, u32 i)
{
    u32 p = (i >> 24) & 1u, u = (i >> 23) & 1u, w = (i >> 21) & 1u, load = (i >> 20) & 1u;
    u32 rn = (i >> 16) & 15u, list = i & 0xFFFFu;
    int n = ng_popcount16(list);
    if ((i & (1u << 22)) || !n || rn == 15u || (!load && (list & 0x8000u)) || (load && w && (list & (1u << rn)))) {
        return;
    }
    o->kind = load ? J_LDM : J_STM;
    o->rn = (u8)rn;
    o->list = (u16)list;
    o->imm = u ? (p ? 4u : 0u) : 0u - 4u * (u32)n + (p ? 0u : 4u);
    o->step = w ? (u ? 4 * n : -4 * n) : 0;
}

static void decode_arm(JitOp *o, u32 i, u32 pc)
{
    u32 rd = (i >> 12) & 15u, rn = (i >> 16) & 15u, rm = i & 15u, p = (i >> 24) & 1u, w = (i >> 21) & 1u;
    o->cond = (u8)(i >> 28);
    if (o->cond == 15u) {
        o->kind = J_NEVER;
        return;
    }
    switch ((i >> 25) & 7u) {
    case 0:
        if ((i & 0x0FFFFFF0u) == 0x012FFF10u) {
            o->kind = rm == 15u ? J_NONE : J_BX;
            o->rm = (u8)rm;
        } else if ((i & 0x0FC000F0u) == 0x00000090u) {
            /* MUL has its registers elsewhere: rd 19-16, ra 15-12 */
            if (rn == 15u || rd == 15u || rm == 15u || ((i >> 8) & 15u) == 15u) {
                return;
            }
            o->kind = J_MUL;
            o->rd = (u8)rn;
            o->rm = (u8)rm;
            o->rs = (i >> 8) & 15u;
            o->ra = (i & (1u << 21)) ? (u8)rd : JIT_NO_REG;
            o->sets = (i & (1u << 20)) ? JF_N | JF_Z : 0;
        } else if ((i & 0x0F8000F0u) == 0x00800090u) {
            if (rn == 15u || rd == 15u || rm == 15u || ((i >> 8) & 15u) == 15u || (i & (1u << 20))) {
                return;
            }
            o->kind = J_MULL;
            o->rd = (u8)rd;
            o->ra = (u8)rn;
            o->rm = (u8)rm;
            o->rs = (i >> 8) & 15u;
            o->op = (i >> 21) & 1u; /* accumulate */
            o->sgn = (i >> 22) & 1u;
        } else if ((i & 0x0E000090u) == 0x00000090u) {
            u32 sh = (i >> 5) & 3u, load = (i >> 20) & 1u;
            if (!sh || (!load && sh != 1u) || (!p && w) || rd == 15u || rn == 15u) {
                return;
            }
            op_mem(o, (int)load, rd, rn, sh == 2u ? 1 : 2, sh != 1u);
            o->has_imm = (i >> 22) & 1u;
            o->imm = ((i >> 4) & 0xF0u) | (i & 0xFu);
            o->rm = (u8)rm;
            o->sub = !((i >> 23) & 1u);
            o->post = !p;
            o->wback = !p || w;
            if (!o->has_imm && rm == 15u) {
                o->kind = J_NONE;
            }
        } else if ((i & 0x01900000u) != 0x01000000u) {
            arm_dp(o, i);
        }
        return;
    case 1:
        if ((i & 0x01900000u) != 0x01000000u) {
            arm_dp(o, i);
        }
        return;
    case 3:
        if (i & 0x10u) {
            return;
        }
        /* fall through */
    case 2:
    {
        u32 load = (i >> 20) & 1u, byte = (i >> 22) & 1u;
        if ((!p && w) || (!load && rd == 15u)) {
            return;
        }
        op_mem(o, (int)load, rd, rn, byte ? 1 : 4, 0);
        o->sub = !((i >> 23) & 1u);
        o->post = !p;
        o->wback = !p || w;
        if (i & (1u << 25)) {
            o->rm = (u8)rm;
            o->sh = (i >> 5) & 3u;
            o->amt = (i >> 7) & 31u;
            if (rm == 15u || rn == 15u) {
                o->kind = J_NONE;
            }
        } else {
            o->has_imm = 1;
            o->imm = i & 0xFFFu;
            if (rn == 15u) {
                if (o->wback || !load) {
                    o->kind = J_NONE;
                }
                o->rn = JIT_NO_REG;
                o->imm = o->sub ? pc + 8u - o->imm : pc + 8u + o->imm;
                o->sub = 0;
            }
        }
        return;
    }
    case 4:
        arm_block_transfer(o, i);
        return;
    case 5:
    {
        u32 off = (i & 0x00FFFFFFu) << 2;
        if (off & 0x02000000u) {
            off |= 0xFC000000u;
        }
        o->kind = J_BRANCH;
        o->imm = pc + 8u + off;
        o->link = (i & (1u << 24)) ? pc + 4u : 0u;
        return;
    }
    default:
        return;
    }
}

static void thumb_alu(JitOp *o, u32 i)
{
    static const u8 as_arm[16] = { 0x0, 0x1, 0xD, 0xD, 0xD, 0x5, 0x6, 0xD, 0x8, 0x3, 0xA, 0xB, 0xC, 0x0, 0xE, 0xF };
    u32 op = (i >> 6) & 15u, rs = (i >> 3) & 7u, rd = i & 7u;
    if (op == 0xDu) {
        o->kind = J_MUL;
        o->rd = (u8)rd;
        o->rm = (u8)rs;
        o->rs = (u8)rd;
        o->sets = JF_N | JF_Z;
        return;
    }
    op_alu(o, as_arm[op], rd, rd, rs);
    o->also = (u8)rd;
    o->sets = is_logical(o->op) ? JF_N | JF_Z : JF_ALL;
    if (o->op == 0xDu) { /* a shift by rs */
        o->by_reg = 1;
        o->rm = (u8)rd;
        o->rs = (u8)rs;
        o->sh = op == 2u ? SH_LSL : op == 3u ? SH_LSR
                                : op == 4u   ? SH_ASR
                                             : SH_ROR;
        o->sets |= JF_C;
    }
    if (op == 9u) { /* NEG: 0 - rs */
        o->rn = (u8)rs;
        o->has_imm = 1;
        o->imm = 0;
    }
    if (o->op == 0xDu || o->op == 0xFu) {
        o->rn = JIT_NO_REG;
    }
    if (is_test(o->op)) {
        o->rd = JIT_NO_REG;
    }
}

static void decode_thumb(JitOp *o, u32 i, u32 pc, const JitOp *before)
{
    u32 rd = i & 7u, rs = (i >> 3) & 7u, rn = (i >> 6) & 7u;
    switch (i >> 13) {
    case 0:
        if (((i >> 11) & 3u) != 3u) {
            op_alu(o, 0xD, rd, JIT_NO_REG, rs);
            o->sh = (i >> 11) & 3u;
            o->amt = (i >> 6) & 31u;
            o->sets = (u8)(JF_N | JF_Z | ((o->sh || o->amt) ? JF_C : 0));
        } else {
            op_alu(o, (i & 0x200u) ? 0x2 : 0x4, rd, rs, rn);
            o->has_imm = (i & 0x400u) != 0;
            o->imm = rn;
            o->sets = JF_ALL;
        }
        return;
    case 1:
    {
        static const u8 as_arm[4] = { 0xD, 0xA, 0x4, 0x2 };
        u32 op = as_arm[(i >> 11) & 3u];
        rd = (i >> 8) & 7u;
        op_alu(o, op, op == 0xAu ? JIT_NO_REG : rd, op == 0xDu ? JIT_NO_REG : rd, 0);
        o->has_imm = 1;
        o->imm = i & 0xFFu;
        o->sets = op == 0xDu ? JF_N | JF_Z : JF_ALL;
        return;
    }
    case 2:
        if ((i & 0xFC00u) == 0x4000u) {
            thumb_alu(o, i);
        } else if ((i & 0xFC00u) == 0x4400u) {
            u32 op = (i >> 8) & 3u;
            rs = (i >> 3) & 15u;
            rd |= (i >> 4) & 8u;
            if (!(i & 0xC0u) && op != 3u) {
                return;
            }
            if (op == 3u) {
                if (i & 0x80u) {
                    return;
                }
                o->kind = J_BX;
                o->rm = (u8)rs;
                if (rs == 15u) {
                    o->kind = J_BRANCH;
                    o->imm = (pc + 4u) & ~3u;
                }
                return;
            }
            if (rs == 15u || (rd == 15u && op != 2u)) {
                return;
            }
            op_alu(o, op == 0u ? 0x4 : op == 1u ? 0xA
                                                : 0xD,
                   op == 1u ? JIT_NO_REG : rd, op == 2u ? JIT_NO_REG : rd, rs);
            o->sets = op == 1u ? JF_ALL : 0;
        } else if ((i & 0xF800u) == 0x4800u) {
            op_mem(o, 1, (i >> 8) & 7u, JIT_NO_REG, 4, 0);
            o->has_imm = 1;
            o->imm = ((pc + 4u) & ~3u) + ((i & 0xFFu) << 2);
        } else {
            static const u8 size[8] = { 4, 2, 1, 1, 4, 2, 1, 2 };
            u32 op = (i >> 9) & 7u;
            op_mem(o, op >= 3u, rd, rs, size[op], op == 3u || op == 7u);
            o->rm = (u8)rn;
        }
        return;
    case 3:
        op_mem(o, (i >> 11) & 1, rd, rs, (i & 0x1000u) ? 1 : 4, 0);
        o->has_imm = 1;
        o->imm = ((i >> 6) & 31u) << ((i & 0x1000u) ? 0 : 2);
        return;
    case 4:
        o->has_imm = 1;
        if (!(i & 0x1000u)) {
            op_mem(o, (i >> 11) & 1, rd, rs, 2, 0);
            o->imm = ((i >> 6) & 31u) << 1;
        } else {
            op_mem(o, (i >> 11) & 1, (i >> 8) & 7u, 13, 4, 0);
            o->imm = (i & 0xFFu) << 2;
        }
        return;
    case 5:
        if (!(i & 0x1000u)) {
            rd = (i >> 8) & 7u;
            if (i & 0x800u) {
                op_alu(o, 0x4, rd, 13, 0);
                o->has_imm = 1;
                o->imm = (i & 0xFFu) << 2;
            } else {
                op_const(o, rd, ((pc + 4u) & ~3u) + ((i & 0xFFu) << 2));
            }
        } else if ((i & 0xFF00u) == 0xB000u) {
            op_alu(o, (i & 0x80u) ? 0x2 : 0x4, 13, 13, 0);
            o->has_imm = 1;
            o->imm = (i & 0x7Fu) << 2;
        } else if ((i & 0xF600u) == 0xB400u) {
            u32 load = (i >> 11) & 1u, extra = (i >> 8) & 1u;
            u32 list = (i & 0xFFu) | (extra ? (load ? 0x8000u : 0x4000u) : 0u);
            int n = ng_popcount16(list);
            if (n) {
                o->kind = load ? J_LDM : J_STM;
                o->rn = 13;
                o->list = (u16)list;
                o->step = load ? 4 * n : -4 * n;
                o->imm = load ? 0u : 0u - 4u * (u32)n;
            }
        }
        return;
    case 6:
        if (!(i & 0x1000u)) {
            u32 load = (i >> 11) & 1u, list = i & 0xFFu, rb = (i >> 8) & 7u;
            if (list) {
                o->kind = load ? J_LDM : J_STM;
                o->rn = (u8)rb;
                o->list = (u16)list;
                o->step = load && (list & (1u << rb)) ? 0 : 4 * ng_popcount16(list);
            }
        } else if ((i & 0xFE00u) != 0xDE00u) {
            u32 off = (i & 0xFFu) << 1;
            if (off & 0x100u) {
                off |= 0xFFFFFE00u;
            }
            o->kind = J_BRANCH;
            o->cond = (i >> 8) & 15u;
            o->imm = (pc + 4u + off) | 1u;
        }
        return;
    default:
    {
        u32 off = i & 0x7FFu;
        switch ((i >> 11) & 3u) {
        case 0:
            o->kind = J_BRANCH;
            o->imm = (pc + 4u + (off << 1) - ((off & 0x400u) ? 0x1000u : 0u)) | 1u;
            break;
        case 2: /* BL's first half */
            op_const(o, 14, pc + 4u + (off << 12) - ((off & 0x400u) ? 0x800000u : 0u));
            break;
        case 3: /* and its second, which needs what the first put into r14 */
            if (before && (before->insn >> 11) == 0x1Eu) {
                o->kind = J_BRANCH;
                o->imm = (before->imm + (off << 1)) | 1u;
                o->link = (pc + 2u) | 1u;
            }
            break;
        default:
            break;
        }
        return;
    }
    }
}

static int is_memory(const JitOp *o) { return o->kind >= J_LOAD && o->kind <= J_STM; }

/* Whether an instruction, when it runs, goes elsewhere. */
static int leaves(const JitOp *o)
{
    return o->kind == J_BRANCH || o->kind == J_BX || ((o->kind == J_ALU || o->kind == J_LOAD) && o->rd == 15u) ||
           (o->kind == J_LDM && (o->list & 0x8000u));
}

/* ---- cycles ----
 *
 * As the handlers in arm_exec.c and thumb_exec.c charge them, with every
 * access a hit in the D-cache. */

/* What an instruction leaves behind for the next: loads whose result is
 * still pending (for how many cycles after it), and whether it stored. */
typedef struct After
{
    u8 wait[16];
    u8 stored;
} After;

static int still(const After *a)
{
    int r, most = 0;
    for (r = 0; r < 16; r++) {
        most = a->wait[r] > most ? a->wait[r] : most;
    }
    return most;
}

static void use(const After *a, u32 reg, int *at)
{
    if (reg < 15u && a->wait[reg] > *at) {
        *at = a->wait[reg];
    }
}

/* The wait for the registers o reads, and its other cycles before the
 * last of them is read; *at is counted from its start. */
static void read_registers(const JitOp *o, const After *a, int *at)
{
    switch (o->kind) {
    case J_ALU:
        use(a, o->also, at);
        if (o->by_reg) {
            use(a, o->rs, at);
        }
        if (!o->has_imm) {
            use(a, o->rm, at);
        }
        if (o->by_reg) {
            *at += T_DP_REGSHIFT;
        }
        use(a, o->rn, at);
        break;
    case J_MUL:
        use(a, o->rs, at);
        use(a, o->rm, at);
        use(a, o->ra, at);
        break;
    case J_MULL:
        use(a, o->rs, at);
        use(a, o->rm, at);
        if (o->op) {
            use(a, o->ra, at);
            use(a, o->rd, at);
        }
        break;
    case J_LOAD:
    case J_STORE:
        if (!o->has_imm) {
            use(a, o->rm, at);
        }
        use(a, o->rn, at);
        if (o->kind == J_STORE) {
            *at += o->thumb ? T_STR : 0;
            use(a, o->rd, at);
            *at += o->thumb ? 0 : T_STR;
        }
        break;
    case J_LDM:
    case J_STM:
        use(a, o->rn, at);
        break;
    case J_BX:
        use(a, o->rm, at);
        break;
    default:
        break;
    }
}

/* The cycles o takes after a, which it turns into what comes after o. */
static int run_time(const JitOp *o, After *a)
{
    int t = 0, n, r;
    After next;
    memset(&next, 0, sizeof next);
    read_registers(o, a, &t);
    switch (o->kind) {
    case J_ALU:
        t += T_DP + (o->rd == 15u ? T_PC_WRITE : 0);
        break;
    case J_MUL:
        t += T_MUL_BASE + 1;
        break;
    case J_MULL:
        t += T_MULL_BASE + 1;
        break;
    case J_LOAD:
        t += (o->rd == 15u ? T_LDR_PC : T_LDR) + a->stored;
        if (o->rd != 15u) {
            next.wait[o->rd] = o->size == 4 ? T_LOAD_LAT : T_LOAD_LAT_SUB;
        }
        break;
    case J_STORE:
        next.stored = 1;
        break;
    case J_LDM:
        n = ng_popcount16(o->list);
        if (o->list & 0x8000u) {
            t += n + T_LDM_PC;
        } else {
            t += n < T_LDM_MIN ? T_LDM_MIN : n;
            if (n >= 2) {
                for (r = 14; !(o->list & (1u << r)); r--) {
                }
                next.wait[r] = T_LOAD_LAT;
            }
        }
        t += a->stored;
        break;
    case J_STM:
        n = ng_popcount16(o->list);
        t += n < T_LDM_MIN ? T_LDM_MIN : n;
        next.stored = n != 1;
        break;
    case J_BRANCH:
    case J_BX:
        t += T_BRANCH;
        break;
    default:
        t += 1;
        break;
    }
    for (r = 0; r < 16; r++) {
        /* A result loaded anew has the new load's latency, even while the
         * old one is pending. */
        if (!next.wait[r] && a->wait[r] > t) {
            next.wait[r] = (u8)(a->wait[r] - t);
        }
    }
    *a = next;
    return t;
}

static int reads_pending(const JitOp *o, const After *a)
{
    int t = 0, plain = 0;
    static const After none = { 0 };
    read_registers(o, a, &t);
    read_registers(o, &none, &plain);
    return t - plain;
}

/* Whether o runs or not as its condition says, and code goes on after it. */
static int has_condition(const JitOp *o) { return o->cond != 14u && o->kind != J_BRANCH && o->kind != J_NEVER; }

/* Whether the instructions from o on (up to end) run the same after `a` as
 * after nothing, and nothing in between needs to know of it. */
static int harmless(const JitOp *o, const JitOp *end, const After *a)
{
    After now = *a;
    while (still(&now) || now.stored) {
        if (o == end || o->new_line || has_condition(o) || reads_pending(o, &now) ||
            (now.stored && (o->kind == J_LOAD || o->kind == J_LDM)) || ((is_memory(o) || o->kind == J_BRANCH) && still(&now) > 1)) {
            return 0;
        }
        (void)run_time(o, &now);
        if (is_memory(o)) {
            return 1; /* what is pending now is its own */
        }
        o++;
    }
    return 1;
}

static void tell(const After *a, const JitOp *o, int next, JitEnd *e)
{
    int r, n = 0;
    e->pc = (o->pc + (next ? (o->thumb ? 2u : 4u) : 0u)) | o->thumb;
    e->sync = a->stored ? JS_STORE : 0;
    for (r = 0; r < 16 && n < 2; r++) {
        if (a->wait[r]) {
            e->ready_reg[n] = (u8)r;
            e->ready_for[n++] = a->wait[r];
            e->sync |= JS_READY;
        }
    }
}

/* Times o after a. Something still pending from before a load or store is
 * pending for less long if that misses the cache: the block then ends there. */
static void time_op(JitOp *o, After *a)
{
    const After was = *a;
    int r;
    tell(a, o, 0, &o->at);
    o->cycles = run_time(o, a);
    for (r = 0; r < 16 && is_memory(o); r++) {
        o->part |= was.wait[r] > o->cycles;
    }
}

/* The most cycles from o's start to the next one's. */
static int most_cycles(const JitOp *o)
{
    return o->cycles + o->early + (o->kind == J_MUL || o->kind == J_MULL ? 3 : 0);
}

/* Works out every instruction's cycles. Instructions with a condition, one
 * after the other, share its test if it is the same one, nothing among
 * them sets the flags and they are in one line; after them, code goes on the
 * same way whether they ran or not. Where what they leave behind (a pending
 * load, a store) would matter to what follows, the block is left once they
 * have run (cut), and goes on otherwise. Returns how many instructions the
 * block has. */
static int time_block(JitOp *ops, int n, u32 state, JitEnd *end)
{
    After a;
    int i, k, total = 0;
    memset(&a, 0, sizeof a);
    a.stored = state & 1u;
    for (state >>= 1; state; state >>= 6) {
        a.wait[(state >> 2) & 15u] = state & 3u;
    }
    for (i = 0; i < n; i = k) {
        After ran = a, skip = a;
        int first = i, last;
        if (total > MAX_BOUND) {
            n = i;
            break;
        }
        if (!has_condition(&ops[i])) {
            k = i + 1;
            time_op(&ops[i], &a);
            if (ops[i].kind == J_BRANCH && ops[i].cond != 14u) {
                JitOp untaken = ops[i];
                untaken.kind = J_NEVER;
                (void)run_time(&untaken, &skip);
                a = skip;
            }
            total += most_cycles(&ops[i]);
            continue;
        }
        for (k = i + 1; k < n && ops[k].cond == ops[i].cond && !ops[k].new_line && !ops[k - 1].sets &&
                        !leaves(&ops[k - 1]) && ops[k].kind != J_BRANCH;
             k++) {
        }
        last = k - 1;
        ops[first].opens = 1;
        ops[last].closes = 1;
        for (; i < k; i++) {
            JitOp skipped = ops[i];
            time_op(&ops[i], &ran);
            total += most_cycles(&ops[i]);
            skipped.kind = J_NEVER;
            (void)run_time(&skipped, &skip);
        }
        if (!leaves(&ops[last]) && memcmp(&ran, &skip, sizeof ran) != 0) {
            const JitOp *next = &ops[k], *stop = &ops[n];
            if (!harmless(next, stop, &skip)) {
                n = first; /* rare: a pending load from before them */
                ops[first].opens = ops[last].closes = 0;
                break;
            }
            if (!harmless(next, stop, &ran)) {
                if (next < stop && !next->new_line && next->cond == 14u && !is_memory(next) && !ran.stored &&
                    next->kind <= J_MULL && reads_pending(next, &ran) == still(&ran)) {
                    ops[last].early = still(&ran);
                } else {
                    ops[last].cut = 1;
                    tell(&ran, &ops[last], 1, &ops[last].out);
                }
            }
            memset(&skip, 0, sizeof skip);
        }
        a = skip;
    }
    if (n) {
        tell(&a, &ops[n - 1], 1, end);
        ops[n - 1].bound = 0;
    }
    for (i = n - 2; i >= 0; i--) {
        int t = most_cycles(&ops[i]);
        ops[i].bound = ops[i + 1].bound + (t > 1 ? t : 1);
    }
    return n;
}

/* ---- flags ---- */

static u8 flags_read(const JitOp *o)
{
    static const u8 by_cond[16] = { JF_Z, JF_Z, JF_C, JF_C, JF_N, JF_N, JF_V, JF_V, JF_C | JF_Z, JF_C | JF_Z, JF_N | JF_V,
                                    JF_N | JF_V, JF_N | JF_V | JF_Z, JF_N | JF_V | JF_Z, 0, 0 };
    u8 f = by_cond[o->cond];
    if (o->kind == J_ALU && ((o->op >= 5u && o->op <= 7u) || (o->by_reg && (o->sets & JF_C)))) {
        f |= JF_C;
    }
    if (o->kind <= J_STORE && !o->has_imm && !o->by_reg && o->sh == SH_ROR && !o->amt) {
        f |= JF_C; /* RRX */
    }
    return f;
}

/* Which of the flags each instruction sets are ever looked at. */
static void find_live_flags(JitOp *ops, int n)
{
    u8 live = JF_ALL;
    int i;
    for (i = n - 1; i >= 0; i--) {
        JitOp *o = &ops[i];
        if (o->cut || leaves(o)) {
            live = JF_ALL;
        }
        o->live = o->sets & live;
        if (o->cond == 14u) {
            live &= (u8)~o->sets;
        }
        live |= flags_read(o);
        if (o->new_line || is_memory(o)) {
            live = JF_ALL;
        }
    }
}

/* ---- making blocks ---- */

/* What tells the blocks of a line apart: where in it they start, as Thumb or
 * ARM, for which mode and state, and whether through an address that the
 * process ID changes. */
static u32 block_what(const Line *l, u32 pc, u32 thumb, u32 user, u32 state)
{
    return 1u << 31 | state << 8 | ((pc ^ l->tag) > 15u ? 1u << 5 : 0u) | user << 4 | (pc & 15u) | thumb;
}

/* Decodes a block of at most `most` instructions that begins at pc, in the
 * line with the given ID. The lines after it are taken as they are in memory:
 * if the I-cache turns out to hold something else, the block is left there.
 * Returns how many instructions it has. */
static int decode_block(ArmCpu *c, const ArmFastPage *e, u32 pc, u32 thumb, u32 id, JitOp *ops, int most)
{
    Jit *b = jit_of(c);
    u32 step = thumb ? 2u : 4u, at = pc, line = id;
    const u8 *bytes = b->line[id].bytes;
    int n;
    for (n = 0; n < most; n++, at += step) {
        JitOp *o = &ops[n];
        memset(o, 0, sizeof *o);
        if ((at == c->idle_pc) | (at == c->watch_pc)) {
            break;
        }
        if (n && !(at & 15u)) {
            if (!(at & 0x3FFu)) {
                break; /* another page */
            }
            line = line_id(b, (cp15_mva(c, at) & ~15u) | 1u, e->host.rd + (at & 0x3F0u));
            if (!line) {
                break;
            }
            bytes = b->line[line].bytes;
            o->new_line = 1;
        }
        o->line = line;
        o->pc = at;
        o->thumb = (u8)thumb;
        o->cond = 14;
        o->ra = o->also = JIT_NO_REG;
        if (thumb) {
            o->insn = (u32)bytes[at & 15u] | (u32)bytes[(at & 15u) + 1u] << 8;
            o->fn = arm_thumb_handler_of(o->insn);
            decode_thumb(o, o->insn, at, n ? o - 1 : NULL);
        } else {
            o->insn = ng_rd32le(bytes + (at & 15u));
            o->fn = arm_handler_of(o->insn);
            decode_arm(o, o->insn, at);
        }
        if (o->kind == J_NONE) {
            break;
        }
        if (o->cond == 14u && leaves(o)) {
            n++;
            break;
        }
    }
    return n;
}

/* Makes the block at pc, whose line in the I-cache has the given ID. Returns
 * 0 if there is no room. */
static int make(ArmCpu *c, const ArmFastPage *e, u32 pc, u32 thumb, u32 user, u32 state, u32 id, Block *k)
{
    Jit *b = jit_of(c);
    JitOp ops[JIT_OPS];
    JitEnd end;
    int n, most = JIT_OPS;
    do {
        memset(&end, 0, sizeof end);
        n = time_block(ops, decode_block(c, e, pc, thumb, id, ops, most), state, &end);
        k->code = 0;
        k->bound = 0;
        if (n) {
            find_live_flags(ops, n);
            k->bound = (u32)ops[0].bound;

            arm_jit_writable(1);
            k->code = arm_jit_make(&b->j, ops, n, &end, id, (int)user, b->j.live[user][(pc >> 4) & (ARM_IC_SETS - 1u)][1] == id);
            arm_jit_writable(0);
            if (!k->code) {
                return 0;
            }
        }
        most /= 2;
    } while (k->code == JIT_TOO_LONG);
    if (k->code) {
        arm_jit_flush(b->j.code + k->code, b->j.used - k->code);
    }
    k->what = block_what(&b->line[id], pc, thumb, user, state);
    return 1;
}

/* The block at pc, whose line was the last one fetched from. */
static Block *find(ArmCpu *c, const ArmFastPage *e, u32 pc, u32 thumb, u32 user, u32 state)
{
    Jit *b = jit_of(c);
    const ArmMem *m = &c->mem;
    for (;;) {
        u32 id = b->id[m->iset][m->iway], what, *more;
        if (!id) {
            id = line_id(b, m->iline, m->idata[m->iset][m->iway]);
            b->id[m->iset][m->iway] = id;
        }
        if (id) {
            Block *k = b->line[id].block, *end = k + 3;
            b->j.live[user][m->iset][m->iway] = id;
            what = block_what(&b->line[id], pc, thumb, user, state);
            more = &b->line[id].more;
            for (;;) {
                for (; k < end && k->what; k++) {
                    if (k->what == what) {
                        return k;
                    }
                }
                if (k == end) {
                    if (!*more && b->mores < MORE) {
                        *more = b->mores++;
                    }
                    if (*more) {
                        k = b->more[*more].block;
                        end = k + 5;
                        more = &b->more[*more].more;
                        continue;
                    }
                } else if (make(c, e, pc, thumb, user, state, id, k)) {
                    return k;
                }
                break;
            }
        }
        forget_all(b); /* full: start over */
    }
}

/* ---- running ---- */

static void flags_out(ArmCpu *c, const JitState *j)
{
    c->cpsr = (c->cpsr & 0x0FFFFFFFu) | (u32)j->n << 31 | (u32)j->z << 30 | (u32)j->c << 29 | (u32)j->v << 28;
}

static void flags_in(const ArmCpu *c, JitState *j)
{
    j->n = (u8)(c->cpsr >> 31);
    j->z = (u8)((c->cpsr >> 30) & 1u);
    j->c = (u8)((c->cpsr >> 29) & 1u);
    j->v = (u8)((c->cpsr >> 28) & 1u);
}

/* Whether arm_run has something to do before the next instruction. */
static int attention(const ArmCpu *c)
{
    return c->stop || c->wfi || (c->irq_line && !(c->cpsr & PSR_I)) || (c->fiq_line && !(c->cpsr & PSR_F));
}

/* What the instructions before left pending for the one that starts now, as a
 * number: bit 0, a store right before it; then, 6 bits each, for how many
 * cycles (2 bits) which register's load result is pending. NOT_A_STATE:
 * more than that. */
#define NOT_A_STATE 0x10000u

static u32 state_of(const ArmCpu *c, u32 stored)
{
    u64 now = c->cycles + (u64)c->insn_cycles;
    u32 state = stored, at = 1, r;
    if (c->ready_max <= now) {
        return state;
    }
    for (r = 0; r < 15; r++) {
        if (c->reg_ready[r] > now) {
            if (c->reg_ready[r] - now > 3u || at > 7u) {
                return NOT_A_STATE;
            }
            state |= ((u32)(c->reg_ready[r] - now) | r << 2) << at;
            at += 6u;
        }
    }
    return state;
}

static void before(ArmCpu *c, u32 pc, u32 step)
{
    c->pc = pc;
    c->next_pc = pc + step;
    c->r[15] = pc + 2u * step;
    c->branched = 0;
    c->abort = 0;
}

static void after(ArmCpu *c)
{
    c->cycles += (u64)(c->insn_cycles > 0 ? c->insn_cycles : 1);
    c->insn_cycles = 0;
}

int arm_jit_step(JitState *j, u32 step)
{
    ArmCpu *c = j->cpu;
    Jit *b = jit_of(c);
    const JitStep *s = &j->steps[step];
    c->cycles = j->end + (u64)j->left;
    c->insn_cycles = 0;
    if (c->cycles == b->fill_at && s->pc == b->fill_pc) {
        c->cycles -= (u64)b->fill;
        c->insn_cycles = b->fill;
        c->st_end = c->st_end > c->cycles ? c->cycles : c->st_end;
    }
    flags_out(c, j);
    c->cpsr = (c->cpsr & ~PSR_T) | (s->thumb ? PSR_T : 0u); /* a jump between blocks may have changed it */
    before(c, s->pc, s->thumb ? 2u : 4u);
    s->fn(c, s->insn);
    after(c);
    j->left = (JitLeft)(c->cycles - j->end);
    /* Flags are as they were: no load or store sets them. */
    return j->left >= -(s64)s->bound || c->branched || c->bus->gen != b->gen || attention(c);
}

/* Runs one instruction the way arm_run does, from the I-cache line the last
 * fetch used; insn_cycles has what that fetch cost. */
static void run_one(ArmCpu *c, u32 pc, u32 thumb)
{
    const u8 *p = c->mem.idata[c->mem.iset][c->mem.iway] + (pc & 15u);
    before(c, pc, thumb ? 2u : 4u);
    if (thumb) {
        arm_exec_thumb(c, (u32)p[0] | (u32)p[1] << 8);
    } else {
        arm_exec_arm(c, ng_rd32le(p));
    }
    after(c);
}

int arm_jit_run(ArmCpu *c, u64 end)
{
    Jit *b = jit_of(c);
    JitState *j = &b->j;
    u64 link = 0;
    int ran = 0, near = 0;
    if (c->dbg | c->dbg_step | c->trace | c->dbg_app_wait | c->block_a1 | (c->fw_hook != NULL) |
        (c->fault.count != 0) | (c->fault.load_rate != 0) | (c->fault.once != 0)) {
        return 0;
    }
    if ((b->idle_pc != c->idle_pc) | (b->watch_pc != c->watch_pc)) {
        b->idle_pc = c->idle_pc;
        b->watch_pc = c->watch_pc;
        forget_all(b);
    }
    if (sizeof j->left < sizeof end && end - c->cycles > 1u << 30) {
        end = c->cycles + (1u << 30); /* arm_run comes back for the rest */
    }
    j->end = end;
    c->insn_cycles = 0;
    while (c->cycles < end) {
        u32 pc = c->next_pc, thumb = (c->cpsr & PSR_T) ? 1u : 0u, user = (c->cpsr & 0x1Fu) == ARM_MODE_USR;
        const u32 *live;
        JitJump *to = &j->jump[user][(pc >> 1) & (JIT_JUMPS - 1u)];
        u32 code, stored;
        JitLeft left;
        if (b->gen != c->bus->gen) {
            forget_mapping(c, b);
        }
        if ((pc == c->idle_pc) | (pc == c->watch_pc)) {
            return ran;
        }
        live = j->live[user][(pc >> 4) & (ARM_IC_SETS - 1u)];
        stored = pc - c->st_pc == (thumb ? 2u : 4u) && c->cycles - c->st_end <= 8u ? 1u : 0u;
        if (to->pc == (pc | thumb) && (live[0] == to->id || live[1] == to->id) && !stored &&
            c->ready_max <= c->cycles && !near) {
            code = (u32)(to->code - (u64)(uintptr_t)j->code);
        } else {
            const ArmFastPage *e = arm_fetch_page(c, pc, (int)user);
            Block *k;
            u32 state;
            if (!e) {
                return ran;
            }
            arm_fetch_line(c, e, pc);
            if (c->insn_cycles && c->ready_max > c->cycles) {
                link = 0; /* not what the block before left pending */
            }
            state = state_of(c, stored);
            k = state == NOT_A_STATE ? NULL : find(c, e, pc, thumb, user, state);
            if (!k || !k->code ||
                c->cycles + (u64)c->insn_cycles + k->bound >= end) {
                run_one(c, pc, thumb);
                ran = 1;
                link = 0;
                if (attention(c)) {
                    return 1;
                }
                continue;
            }
            code = k->code;
            if (!state) {
                to->pc = pc | thumb;
                to->id = b->id[c->mem.iset][c->mem.iway];
                to->code = (u64)(uintptr_t)(j->code + code);
            }
            if (c->insn_cycles) {
                b->fill = c->insn_cycles;
                b->fill_at = c->cycles + (u64)c->insn_cycles;
                b->fill_pc = pc;
                c->cycles += (u64)c->insn_cycles;
                c->insn_cycles = 0;
            }
        }
        if (link && j->link == link) {
            arm_jit_writable(1);
            arm_jit_link(j, link, code);
            arm_jit_writable(0);
        }
        j->left = (JitLeft)(c->cycles - end);
        left = j->left;
        j->link = 0;
        j->stored = 0;
        j->synced = 0;
        flags_in(c, j);
        arm_jit_enter(j, code);
        ran = 1;
        near = j->left == left; /* it found too little time left for all of it */
        link = j->link;
        c->cycles = end + (u64)j->left;
        flags_out(c, j);
        c->bus->effects += j->stored;
        if (j->synced) {
            if (attention(c)) {
                return 1;
            }
            link = 0;
        } else {
            c->next_pc = j->next & ~1u;
            c->cpsr = (c->cpsr & ~PSR_T) | ((j->next & 1u) ? PSR_T : 0u);
        }
    }
    return ran;
}

/* ngage-emu: the JIT's back half for AArch64: Linux, macOS and Windows.
 *
 * Registers while compiled code runs: r0-r14 of the phone's processor are in
 * host registers (host_reg); x19 points to ArmCpu, x28 to the JitState, and
 * x15 is JitState.left, not counting the cycles since the block (or a
 * handler) began, which are known when the code is made (Make.done) and added
 * on the way out. w0-w7, x16 and x17 are free for every instruction; x17 is
 * what the encoding helpers use for a constant that does not fit. The upper
 * halves of the phone's registers are always 0. The flags are a byte each in
 * JitState; right after the instruction that set them the host's own are used
 * (Make.held), which mean the same as the phone's, the carry of a subtraction
 * included. */
#include "alu.h"
#include "arm_jit_emit.h"

#include <string.h>

#if NG_JIT && (defined(__aarch64__) || defined(_M_ARM64))

#define CPU  19
#define ST   28
#define LEFT 15
#define TMP  17
#define SP   31
#define ZR   31

static const u8 host_reg[15] = { 20, 21, 22, 23, 24, 25, 26, 27, 8, 9, 10, 11, 12, 13, 14 };

/* The conditions, numbered as the phone's. */
enum
{
    CC_EQ = 0,
    CC_NE = 1,
    CC_HI = 8,
    CC_GE = 10
};

/* What the code below takes for granted about the tables. */
typedef char jumps_fit[JIT_JUMPS == 1u << 14 && sizeof(JitJump) == 16 ? 1 : -1];
typedef char lines_fit[JIT_DLINES == 1u << 10 && offsetof(JitDTable, host) == 4096 ? 1 : -1];

#define WIDE 0x80000000u /* 64 bits instead of 32 */

/* With a shifted register, and with a constant. */
enum
{
    A_ADD = 0x0B000000,
    A_SUB = 0x4B000000,
    A_AND = 0x0A000000,
    A_BIC = 0x0A200000,
    A_ORR = 0x2A000000,
    A_ORN = 0x2A200000,
    A_EOR = 0x4A000000,
    A_ADC = 0x1A000000,
    A_SBC = 0x5A000000,
    A_FLAGS = 0x20000000, /* add, sub, adc, sbc: set the flags */
    A_ANDS = 0x6A000000,
    A_BICS = 0x6A200000
};

/* Loads and stores: [base, scaled offset]. */
#define M_STRB  0x39000000u
#define M_LDRB  0x39400000u
#define M_LDRSB 0x39C00000u
#define M_STRH  0x79000000u
#define M_LDRH  0x79400000u
#define M_LDRSH 0x79C00000u
#define M_STR   0xB9000000u
#define M_LDR   0xB9400000u
#define M_STRX  0xF9000000u
#define M_LDRX  0xF9400000u

/* ---- encoding ---- */

static void put(Make *m, u32 insn)
{
    ng_wr32le(m->p, insn);
    m->p += 4;
}

static void mov_ri(Make *m, int to, u64 v)
{
    u32 k, first = 1;
    if (!(~(u32)v >> 16) && !(v >> 32)) { /* movn */
        put(m, 0x12800000u | (~(u32)v & 0xFFFFu) << 5 | (u32)to);
        return;
    }
    for (k = 0; k < 4u; k++) {
        u32 part = (u32)(v >> (16u * k)) & 0xFFFFu;
        if (part || (k == 3u && first)) {
            put(m, (first ? 0xD2800000u : 0xF2800000u) | (part ? k : 0u) << 21 | part << 5 | (u32)to);
            first = 0;
        }
    }
}

/* op to, a, b shifted (0 LSL, 1 LSR, 2 ASR, 3 ROR) by amt */
static void rrr(Make *m, u32 op, int to, int a, int b, u32 sh, u32 amt)
{
    put(m, op | sh << 22 | (u32)b << 16 | amt << 10 | (u32)a << 5 | (u32)to);
}

static void mov_rr(Make *m, int to, int from)
{
    if (to != from) {
        rrr(m, A_ORR, to, ZR, from, 0, 0);
    }
}

/* add or sub (with A_FLAGS too) to, a, v */
static void add_ri(Make *m, u32 op, int to, int a, u32 v)
{
    u32 insn = (op & (WIDE | 0x40000000u | A_FLAGS)) | 0x11000000u | (u32)a << 5 | (u32)to;
    if (v < 0x1000u) {
        put(m, insn | v << 10);
    } else if (!(v & 0xFFFu) && v < 0x1000000u) {
        put(m, insn | 1u << 22 | (v >> 12) << 10);
    } else {
        mov_ri(m, TMP, v);
        rrr(m, op, to, a, TMP, 0, 0);
    }
}

/* to = a + v, no flags */
static void lea(Make *m, int to, int a, s32 v, u32 wide)
{
    if (v < 0) {
        add_ri(m, A_SUB | wide, to, a, 0u - (u32)v);
    } else if (v || to != a) {
        add_ri(m, A_ADD | wide, to, a, (u32)v);
    }
}

/* The encoding of a 32-bit constant of AND, ORR, EOR and ANDS: a run of ones,
 * rotated, repeated every 2, 4, 8, 16 or 32 bits. 0: it is none. */
static u32 mask_code(u32 v)
{
    u32 size = 32, ones = 0, turn, all, k;
    if (v == 0 || v == 0xFFFFFFFFu) {
        return 0;
    }
    while (size > 2u) {
        u32 half = size / 2u, low = (1u << half) - 1u;
        if ((v & low) != ((v >> half) & low)) {
            break;
        }
        size = half;
    }
    all = size == 32u ? 0xFFFFFFFFu : (1u << size) - 1u;
    v &= all;
    for (k = v; k; k &= k - 1u) {
        ones++;
    }
    for (turn = 0; turn < size; turn++) {
        u32 run = (1u << ones) - 1u;
        if (v == ((turn ? run >> turn | run << (size - turn) : run) & all)) {
            return turn << 16 | (((0u - 2u * size) & 0x3Fu) | (ones - 1u)) << 10;
        }
    }
    return 0;
}

/* A_AND, A_ORR, A_EOR or A_ANDS to, a, v */
static void logic_ri(Make *m, u32 op, int to, int a, u32 v)
{
    u32 code = mask_code(v);
    if (code) {
        put(m, (op ^ 0x18000000u) | code | (u32)a << 5 | (u32)to);
    } else {
        mov_ri(m, TMP, v);
        rrr(m, op, to, a, TMP, 0, 0);
    }
}

/* to = the bits of from, from bit at on */
static void bits(Make *m, int to, int from, u32 at, u32 count)
{
    put(m, 0x53000000u | at << 16 | (at + count - 1u) << 10 | (u32)from << 5 | (u32)to);
}

/* lslv, lsrv, asrv, rorv: sh as above */
static void shift_rr(Make *m, u32 sh, int to, int a, int by, u32 wide)
{
    put(m, 0x1AC02000u | wide | (u32)by << 16 | sh << 10 | (u32)a << 5 | (u32)to);
}

/* M_* reg, [base + off] */
static void ls(Make *m, u32 op, int reg, int base, size_t off)
{
    u32 size = op >> 30;
    if (!(off & ((1u << size) - 1u)) && (off >> size) < 0x1000u) {
        put(m, op | (u32)(off >> size) << 10 | (u32)base << 5 | (u32)reg);
    } else {
        mov_ri(m, TMP, off);
        put(m, (op ^ 0x01000000u) | 0x00206800u | TMP << 16 | (u32)base << 5 | (u32)reg);
    }
}

/* M_* reg, [base + index], the index a 32-bit address */
static void ls_x(Make *m, u32 op, int reg, int base, int index)
{
    put(m, (op ^ 0x01000000u) | 0x00204800u | (u32)index << 16 | (u32)base << 5 | (u32)reg);
}

#define STATE(m, op, reg, field)  ls(m, op, reg, ST, offsetof(JitState, field))
#define CPU_AT(m, op, reg, field) ls(m, op, reg, CPU, offsetof(ArmCpu, field))

void emit_set(Make *m, int g, u32 v) { mov_ri(m, host_reg[g], v); }

/* A jump whose target is not known yet: returns where it is. */
u32 emit_jump_if(Make *m, int cc)
{
    put(m, 0x54000000u | (u32)cc);
    return emit_here(m) - 4u;
}

static u32 jump_if_zero(Make *m, int reg, int zero)
{
    put(m, (zero ? 0x34000000u : 0x35000000u) | (u32)reg);
    return emit_here(m) - 4u;
}

static u32 jump(Make *m, u32 op) /* B or BL */
{
    put(m, op);
    return emit_here(m) - 4u;
}

static void aim_code(u8 *code, u32 at, u32 target)
{
    u32 insn = ng_rd32le(code + at), words = (target - at) >> 2;
    if ((insn & 0x7C000000u) == 0x14000000u) {
        insn = (insn & 0xFC000000u) | (words & 0x03FFFFFFu);
    } else {
        insn = (insn & 0xFF00001Fu) | (words & 0x7FFFFu) << 5;
    }
    ng_wr32le(code + at, insn);
}

void emit_aim(const Make *m, u32 at, u32 target) { aim_code(m->j->code, at, target); }

void emit_jump(Make *m, u32 target) { emit_aim(m, jump(m, 0x14000000u), target); }

/* ---- the common parts ---- */

/* ArmCpu.r[0..14] to the host's registers, or back, two at a time. */
static void all_registers(Make *m, int load)
{
    const size_t r = offsetof(ArmCpu, r);
    int g;
    lea(m, TMP, CPU, (s32)r, WIDE);
    for (g = 0; g < 14; g += 2) {
        put(m, (load ? 0x29400000u : 0x29000000u) | (u32)g << 15 | (u32)host_reg[g + 1] << 10 | TMP << 5 | (u32)host_reg[g]);
    }
    ls(m, load ? M_LDR : M_STR, host_reg[14], CPU, r + 4u * 14u);
}

/* Saves or restores x19-x30 in 96 bytes of the stack. */
static void kept_registers(Make *m, int load)
{
    u32 k;
    if (!load) {
        put(m, 0xA9BA7BFDu); /* stp x29, x30, [sp, -96]! */
        put(m, 0x910003FDu); /* mov x29, sp */
    }
    for (k = 0; k < 5u; k++) {
        put(m, (load ? 0xA9400000u : 0xA9000000u) | (2u + 2u * k) << 15 | (20u + 2u * k) << 10 | SP << 5 | (19u + 2u * k));
    }
    if (load) {
        put(m, 0xA8C67BFDu); /* ldp x29, x30, [sp], 96 */
    }
}

void arm_jit_begin(JitState *j)
{
    Make m;
    u32 out;
    m.j = j;
    m.p = j->code + j->used;
    /* enter(JitState *, code) */
    j->enter = emit_here(&m);
    kept_registers(&m, 0);
    rrr(&m, A_ORR | WIDE, ST, ZR, 0, 0, 0);
    STATE(&m, M_LDRX, CPU, cpu);
    STATE(&m, M_LDRX, LEFT, left);
    all_registers(&m, 1);
    put(&m, 0xD61F0020u); /* br x1 */
    /* the same as below where no store came right before */
    j->leave = emit_here(&m);
    mov_ri(&m, 1, 1);
    CPU_AT(&m, M_STR, 1, st_pc);
    /* leave, to go on at w0: ArmCpu.st_pc is set already */
    j->leave_told = emit_here(&m);
    STATE(&m, M_STR, 0, next);
    STATE(&m, M_STRX, LEFT, left);
    all_registers(&m, 0);
    j->leave_synced = emit_here(&m); /* with everything in ArmCpu */
    kept_registers(&m, 1);
    put(&m, 0xD65F03C0u); /* ret */
    /* step: w0 its number, LEFT up to date; comes back if the block goes on */
    j->step = emit_here(&m);
    STATE(&m, M_STRX, LEFT, left);
    all_registers(&m, 0);
    put(&m, 0xA9BF7BFDu); /* stp x29, x30, [sp, -16]! */
    mov_rr(&m, 1, 0);
    rrr(&m, A_ORR | WIDE, 0, ZR, ST, 0, 0);
    mov_ri(&m, 16, (u64)(uintptr_t)arm_jit_step);
    put(&m, 0xD63F0200u); /* blr x16 */
    put(&m, 0xA8C17BFDu); /* ldp x29, x30, [sp], 16 */
    out = jump_if_zero(&m, 0, 0);
    STATE(&m, M_LDRX, LEFT, left);
    all_registers(&m, 1);
    put(&m, 0xD65F03C0u);
    emit_aim(&m, out, emit_here(&m));
    mov_ri(&m, 1, 1); /* not back */
    STATE(&m, M_STR, 1, synced);
    emit_jump(&m, j->leave_synced);
    j->used = emit_here(&m);
}

typedef void (*EnterFn)(JitState *j, const u8 *code);

void arm_jit_enter(JitState *j, u32 code)
{
    union
    {
        const u8 *data;
        EnterFn fn;
    } f;
    f.data = j->code + j->enter;
    f.fn(j, j->code + code);
}

void arm_jit_link(JitState *j, u64 link, u32 code)
{
    u32 at = (u32)(link - (u64)(uintptr_t)j->code);
    aim_code(j->code, at, code);
    arm_jit_flush(j->code + at, 4);
}

/* ---- leaving ---- */

/* Tells ArmCpu what the interpreter must know at e; LEFT is up to date. */
static void sync_state(Make *m, const JitEnd *e)
{
    int k;
    if (e->sync) {
        STATE(m, M_LDRX, 1, end);
        rrr(m, A_ADD | WIDE, 1, 1, LEFT, 0, 0); /* the cycle */
    }
    for (k = 0; k < 2 && (e->sync & JS_READY); k++) {
        if (e->ready_for[k]) {
            lea(m, 2, 1, e->ready_for[k], WIDE);
            ls(m, M_STRX, 2, CPU, offsetof(ArmCpu, reg_ready) + 8u * e->ready_reg[k]);
            if (k == 0 || e->ready_for[k] > e->ready_for[0]) {
                CPU_AT(m, M_STRX, 2, ready_max);
            }
        }
    }
    if (e->sync & JS_STORE) {
        CPU_AT(m, M_STRX, 1, st_end);
        mov_ri(m, 1, (e->pc & ~1u) - ((e->pc & 1u) ? 2u : 4u));
    } else {
        mov_ri(m, 1, 1);
    }
    CPU_AT(m, M_STR, 1, st_pc);
}

void emit_leave(Make *m, const JitEnd *e, int done, int link)
{
    lea(m, LEFT, LEFT, done, WIDE);
    if (link) {
        u32 at = jump(m, 0x14000000u);
        emit_aim(m, at, emit_here(m));
        put(m, 0x10000000u | (0x7FFFFu << 5) | 1u); /* adr x1, at: 4 bytes back */
        STATE(m, M_STRX, 1, link);
    }
    if (e->sync) {
        sync_state(m, e);
    }
    mov_ri(m, 0, e->pc);
    emit_jump(m, e->sync ? m->j->leave_told : m->j->leave);
}

/* x to = ST + off */
static void state_address(Make *m, int to, size_t off)
{
    u32 high = (u32)off & ~0xFFFu, low = (u32)off & 0xFFFu;
    int from = ST;
    if (high) {
        add_ri(m, A_ADD | WIDE, to, from, high);
        from = to;
    }
    lea(m, to, from, (s32)low, WIDE);
}

/* Leaves to the address in w0 (| 1 for Thumb). */
void emit_leave_to(Make *m, int done)
{
    u32 no;
    lea(m, LEFT, LEFT, done, WIDE);
    bits(m, 1, 0, 1, 14);
    state_address(m, 2, offsetof(JitState, jump) + (m->user ? sizeof(JitJump) * JIT_JUMPS : 0u));
    rrr(m, A_ADD | WIDE, 2, 2, 1, 0, 4);
    ls(m, M_LDR, 3, 2, offsetof(JitJump, pc));
    rrr(m, A_SUB | A_FLAGS, ZR, 3, 0, 0, 0);
    no = emit_jump_if(m, CC_NE);
    ls(m, M_LDRX, 3, 2, offsetof(JitJump, code));
    put(m, 0xD61F0060u); /* br x3 */
    emit_aim(m, no, emit_here(m));
    emit_jump(m, m->j->leave);
}

/* ---- operands ---- */

/* The second operand: a register, shifted as rrr shifts. */
typedef struct Second
{
    int reg;
    u32 sh, amt;
} Second;

/* rm shifted as an immediate shift says, without flags. */
static Second shifted(Make *m, const JitOp *o)
{
    Second s = { ZR, 0, 0 };
    if (o->amt) {
        s.sh = o->sh;
        s.amt = o->amt;
    } else if (o->sh == SH_LSR) {
        return s; /* by 32 */
    } else if (o->sh == SH_ASR) {
        s.sh = SH_ASR;
        s.amt = 31;
    } else if (o->sh == SH_ROR) { /* RRX: extr w1, c, rm, 1 */
        STATE(m, M_LDRB, 1, c);
        put(m, 0x13800000u | (u32)host_reg[o->rm] << 16 | 1u << 10 | 1u << 5 | 1u);
        s.reg = 1;
        return s;
    }
    s.reg = host_reg[o->rm];
    return s;
}

/* The plain register for a second operand (w1 if it takes one). */
static int plain(Make *m, Second s)
{
    if (!s.amt) {
        return s.reg;
    }
    rrr(m, A_ORR, 1, ZR, s.reg, s.sh, s.amt);
    return 1;
}

static void add_second(Make *m, u32 op, int to, int a, Second s)
{
    if (s.sh == SH_ROR && s.amt) { /* additions do not rotate */
        s.reg = plain(m, s);
        s.sh = s.amt = 0;
    }
    rrr(m, op, to, a, s.reg, s.sh, s.amt);
}

/* ---- memory ---- */

/* x3 = the host's address less the phone's of the line that the address in
 * reg is in. */
static void find_line(Make *m, Far *f, const JitDTable *t, int reg, int size)
{
    size_t table = (size_t)((const u8 *)t - (const u8 *)m->j);
    bits(m, 3, reg, 4, 10);
    state_address(m, 4, table);
    put(m, 0xB8607800u | 3u << 16 | 4u << 5 | 5u); /* ldr w5, [x4, x3, lsl 2] */
    logic_ri(m, A_AND, 6, reg, 0xFFFFFFF0u | (u32)(size - 1));
    rrr(m, A_SUB | A_FLAGS, ZR, 5, 6, 0, 0);
    far_from(f, emit_jump_if(m, CC_NE));
    add_ri(m, A_ADD | WIDE, 4, 4, 4096);
    put(m, 0xF8607800u | 3u << 16 | 4u << 5 | 3u); /* ldr x3, [x4, x3, lsl 3] */
}

/* The register with the address: w0, or rn's own where that does not change. */
static int address(Make *m, const JitOp *o)
{
    if (o->rn == JIT_NO_REG) {
        mov_ri(m, 0, o->imm);
        return 0;
    }
    if (o->post) {
        mov_rr(m, 0, host_reg[o->rn]);
    } else if (o->has_imm) {
        if (!o->imm) {
            return host_reg[o->rn];
        }
        lea(m, 0, host_reg[o->rn], o->sub ? -(s32)o->imm : (s32)o->imm, 0);
    } else {
        add_second(m, o->sub ? A_SUB : A_ADD, 0, host_reg[o->rn], shifted(m, o));
    }
    return 0;
}

static void write_back(Make *m, const JitOp *o, int at)
{
    int rn;
    if (!o->wback) {
        return;
    }
    rn = host_reg[o->rn];
    if (!o->post) {
        mov_rr(m, rn, at);
    } else if (o->has_imm) {
        lea(m, rn, rn, o->sub ? -(s32)o->imm : (s32)o->imm, 0);
    } else {
        add_second(m, o->sub ? A_SUB : A_ADD, rn, rn, shifted(m, o));
    }
}

static void load(Make *m, const JitOp *o, Far *f)
{
    int to = o->rd == 15u ? 0 : host_reg[o->rd], at = address(m, o);
    u32 op = o->size == 4 ? M_LDR : o->size == 2 ? (o->sgn ? M_LDRSH : M_LDRH)
                                                 : (o->sgn ? M_LDRSB : M_LDRB);
    find_line(m, f, &m->j->rd[m->user], at, o->size);
    write_back(m, o, at);
    ls_x(m, op, to, 3, at);
    if (o->rd == 15u) {
        logic_ri(m, A_AND, 0, 0, ~3u);
    }
}

static void stored(Make *m)
{
    mov_ri(m, 1, 1);
    STATE(m, M_STRB, 1, stored);
}

static void store(Make *m, const JitOp *o, Far *f)
{
    int at = address(m, o);
    find_line(m, f, &m->j->wr[m->user], at, o->size);
    ls_x(m, o->size == 4 ? M_STR : o->size == 2 ? M_STRH
                                                : M_STRB,
         host_reg[o->rd], 3, at);
    write_back(m, o, at);
    stored(m);
}

/* LDM and STM: every line it touches is looked up; the lines have to follow
 * each other in the host's memory too (they do within a page). */
static void block_transfer(Make *m, const JitOp *o, Far *f)
{
    int is_load = o->kind == J_LDM, n = ng_popcount16(o->list), rn = host_reg[o->rn], g, k = 0, one = -1;
    const JitDTable *t = is_load ? &m->j->rd[m->user] : &m->j->wr[m->user];
    s32 last = 4 * (n - 1), off;
    lea(m, 0, rn, (s32)o->imm, 0);
    for (off = last; off > 0; off = off > 16 ? (off - 1) / 16 * 16 : 0) {
        lea(m, 1, 0, off, 0);
        find_line(m, f, t, 1, 4);
        if (off == last) {
            rrr(m, A_ORR | WIDE, 7, ZR, 3, 0, 0);
        } else {
            rrr(m, A_SUB | A_FLAGS | WIDE, ZR, 3, 7, 0, 0);
            far_from(f, emit_jump_if(m, CC_NE));
        }
    }
    find_line(m, f, t, 0, 4);
    if (n > 1) {
        rrr(m, A_SUB | A_FLAGS | WIDE, ZR, 3, 7, 0, 0);
        far_from(f, emit_jump_if(m, CC_NE));
    }
    rrr(m, A_ADD | WIDE, 3, 3, 0, 0, 0);
    if (is_load) {
        lea(m, rn, rn, o->step, 0); /* the base is not in the list then */
    }
    for (g = 0; g < 16; g++) { /* two at a time */
        int reg = g == 15 ? 0 : host_reg[g];
        if (!(o->list & (1u << g))) {
            continue;
        }
        if (one < 0) {
            one = reg;
            continue;
        }
        put(m, (is_load ? 0x29400000u : 0x29000000u) | (u32)k << 15 | (u32)reg << 10 | 3u << 5 | (u32)one);
        k += 2;
        one = -1;
    }
    if (one >= 0) {
        ls(m, is_load ? M_LDR : M_STR, one, 3, 4u * (u32)k);
    }
    if (!is_load) {
        lea(m, rn, rn, o->step, 0);
        stored(m);
    } else if (o->list & 0x8000u) {
        logic_ri(m, o->thumb ? A_ORR : A_AND, 0, 0, o->thumb ? 1u : ~3u);
    }
}

/* ---- data processing ---- */

static void set_flag(Make *m, int cc, size_t off)
{
    put(m, 0x1A9F07E0u | ((u32)cc ^ 1u) << 12 | 1u); /* cset w1, cc */
    ls(m, M_STRB, 1, ST, off);
}

/* Keeps those of the flags the host has that are looked at later. */
static void keep_flags(Make *m, const JitOp *o, int held)
{
    if (o->live & JF_N) {
        set_flag(m, 4, offsetof(JitState, n));
    }
    if (o->live & JF_Z) {
        set_flag(m, 0, offsetof(JitState, z));
    }
    if (held == HELD_ALL && (o->live & JF_C)) {
        set_flag(m, 2, offsetof(JitState, c));
    }
    if (held == HELD_ALL && (o->live & JF_V)) {
        set_flag(m, 6, offsetof(JitState, v));
    }
    m->held = held;
}

/* rm shifted by rs, in w1; the carry too if it is wanted. */
static void shift_by_register(Make *m, const JitOp *o, int carry)
{
    int from = host_reg[o->rm];
    u32 none = 0;
    bits(m, 2, host_reg[o->rs], 0, 8);
    if (o->sh != SH_ROR) { /* 63 gives what every larger one does */
        mov_ri(m, 3, 63);
        rrr(m, A_SUB | A_FLAGS, ZR, 2, 3, 0, 0);
        put(m, 0x1A800000u | 3u << 16 | 9u << 12 | 2u << 5 | 2u); /* csel w2, w2, w3, ls */
    }
    if (o->sh == SH_ASR) {
        put(m, 0x93407C00u | (u32)from << 5 | 1u); /* sxtw x1, rm */
        from = 1;
    }
    if (carry) {
        none = jump_if_zero(m, 2, 1);
        if (o->sh == SH_LSR || o->sh == SH_ASR) {
            rrr(m, A_ADD | WIDE, 4, from, from, 0, 0);
            shift_rr(m, o->sh, 4, 4, 2, WIDE);
            logic_ri(m, A_AND, 4, 4, 1);
        } else if (o->sh == SH_LSL) {
            shift_rr(m, SH_LSL, 4, from, 2, WIDE);
            put(m, 0xD3608084u); /* ubfx x4, x4, 32, 1 */
        } else {
            shift_rr(m, SH_ROR, 4, from, 2, 0);
            bits(m, 4, 4, 31, 1);
        }
        STATE(m, M_STRB, 4, c);
        emit_aim(m, none, emit_here(m));
    }
    shift_rr(m, o->sh, 1, from, 2, o->sh == SH_ROR ? 0u : WIDE);
    rrr(m, A_ORR, 1, ZR, 1, 0, 0); /* the upper half has to go */
}

static void set_carry(Make *m, u32 v)
{
    mov_ri(m, 2, v);
    STATE(m, M_STRB, 2, c);
}

/* rm shifted by an immediate, and the carry that gives. */
static Second shift_with_carry(Make *m, const JitOp *o)
{
    u32 bit = o->amt ? (o->sh == SH_LSL ? 32u - o->amt : o->amt - 1u) : o->sh == SH_ROR ? 0u
                                                                                        : 31u;
    Second s = shifted(m, o); /* RRX: with the old carry */
    bits(m, 2, host_reg[o->rm], bit, 1);
    STATE(m, M_STRB, 2, c);
    return s;
}

static void data_processing(Make *m, const JitOp *o)
{
    int logic = o->op < 2u || o->op == 8u || o->op == 9u || o->op >= 12u;
    int carry = (o->live & JF_C) && (o->sets & JF_C) && logic;
    int to = o->rd < 15u ? host_reg[o->rd] : o->rd == 15u ? 0
                                                          : ZR;
    int a = ZR, tested = 0;
    u32 imm = o->imm, flags = o->sets ? A_FLAGS : 0u, op;
    Second s = { ZR, 0, 0 };
    if (o->has_imm) {
        if (carry) {
            set_carry(m, imm >> 31);
        }
    } else if (o->by_reg) {
        shift_by_register(m, o, carry);
        s.reg = 1;
    } else if (o->rm == 15u) {
        int c = 0;
        mov_ri(m, 1, alu_shift_imm(o->sh, o->pc + 8u, o->amt, 0, &c));
        s.reg = 1;
        if (carry && (o->sh || o->amt)) {
            set_carry(m, (u32)c);
        }
    } else if (carry && (o->sh || o->amt)) {
        s = shift_with_carry(m, o);
    } else {
        s = shifted(m, o);
    }
    if (o->op != 0xDu && o->op != 0xFu) {
        if (o->rn == 15u) {
            a = 7;
            mov_ri(m, a, o->pc + (o->by_reg ? 12u : 8u));
        } else {
            a = host_reg[o->rn];
        }
    }
    switch (o->op) {
    case 0x0: /* AND */
    case 0x8: /* TST */
    case 0xE: /* BIC */
        tested = o->sets != 0;
        op = tested ? A_ANDS : A_AND;
        if (o->has_imm) {
            logic_ri(m, op, to, a, o->op == 0xEu ? ~imm : imm);
        } else {
            rrr(m, op | (o->op == 0xEu ? (u32)(A_BIC ^ A_AND) : 0u), to, a, s.reg, s.sh, s.amt);
        }
        break;
    case 0x1: /* EOR */
    case 0x9: /* TEQ */
    case 0xC: /* ORR */
        if (to == ZR) {
            to = 0;
        }
        op = o->op == 0xCu ? A_ORR : A_EOR;
        if (o->has_imm) {
            logic_ri(m, op, to, a, imm);
        } else {
            rrr(m, op, to, a, s.reg, s.sh, s.amt);
        }
        break;
    case 0xD: /* MOV */
    case 0xF: /* MVN */
        if (o->has_imm) {
            mov_ri(m, to, o->op == 0xDu ? imm : ~imm);
        } else {
            rrr(m, o->op == 0xDu ? A_ORR : A_ORN, to, ZR, s.reg, s.sh, s.amt);
        }
        break;
    case 0x2: /* SUB */
    case 0xA: /* CMP */
    case 0x4: /* ADD */
    case 0xB: /* CMN */
        op = (o->op == 2u || o->op == 0xAu ? A_SUB : A_ADD) | flags;
        if (o->has_imm) {
            add_ri(m, op, to, a, imm);
        } else {
            add_second(m, op, to, a, s);
        }
        break;
    default: /* RSB, ADC, SBC, RSC */
    {
        int b;
        if (o->has_imm) {
            mov_ri(m, 1, imm);
            s.reg = 1;
        }
        b = plain(m, s);
        if (o->op != 3u) {
            STATE(m, M_LDRB, 2, c);
            add_ri(m, A_SUB | A_FLAGS, ZR, 2, 1); /* the host's carry is the phone's then */
        }
        op = (o->op == 3u ? A_SUB : o->op == 5u ? A_ADC
                                                : A_SBC) |
             flags;
        if (o->op == 3u || o->op == 7u) {
            rrr(m, op, to, b, a, 0, 0);
        } else {
            rrr(m, op, to, a, b, 0, 0);
        }
        break;
    }
    }
    if (o->sets) {
        if (logic && !tested) {
            rrr(m, A_ANDS, ZR, to, to, 0, 0);
        }
        keep_flags(m, o, logic ? HELD_NZ : HELD_ALL);
    }
    if (o->rd == 15u) {
        logic_ri(m, o->thumb ? A_ORR : A_AND, 0, 0, o->thumb ? 1u : ~3u);
    }
}

static void multiply(Make *m, const JitOp *o)
{
    int rs = host_reg[o->rs], rm = host_reg[o->rm], rd = host_reg[o->rd];
    /* The multiplier's early-termination steps beyond the first (0-3) are
     * added to LEFT: how many bytes of rs matter. */
    if (o->kind == J_MUL || o->sgn) {
        rrr(m, A_EOR, 1, rs, rs, SH_ASR, 31);
        rs = 1;
    }
    logic_ri(m, A_ORR, 1, rs, 1);
    put(m, 0x5AC01021u); /* clz w1, w1 */
    logic_ri(m, A_EOR, 1, 1, 31);
    rrr(m, A_ADD | WIDE, LEFT, LEFT, 1, SH_LSR, 3);
    rs = host_reg[o->rs];
    if (o->kind == J_MUL) { /* madd */
        int ra = o->ra == JIT_NO_REG ? ZR : host_reg[o->ra];
        put(m, 0x1B000000u | (u32)rs << 16 | (u32)ra << 10 | (u32)rm << 5 | (u32)rd);
        if (o->sets) {
            rrr(m, A_ANDS, ZR, rd, rd, 0, 0);
            keep_flags(m, o, HELD_NZ);
        }
        return;
    }
    if (o->op) {
        rrr(m, A_ORR | WIDE, 1, rd, host_reg[o->ra], SH_LSL, 32);
    }
    put(m, (o->sgn ? 0x9B200000u : 0x9BA00000u) | (u32)rs << 16 | (o->op ? 1u : (u32)ZR) << 10 | (u32)rm << 5); /* smaddl x0 */
    mov_rr(m, rd, 0);
    put(m, 0xD360FC00u | (u32)host_reg[o->ra]); /* lsr ra, x0, 32 */
}

/* ---- the rest ---- */

int emit_test(Make *m, u32 cond)
{
    static const u8 flag[4] = { offsetof(JitState, z), offsetof(JitState, c), offsetof(JitState, n), offsetof(JitState, v) };
    if (m->held == HELD_ALL || (m->held == HELD_NZ && (cond < 2u || cond == 4u || cond == 5u))) {
        return (int)cond;
    }
    m->held = HELD_NONE;
    if (cond < 8u) {
        ls(m, M_LDRB, 0, ST, flag[cond >> 1]);
        add_ri(m, A_SUB | A_FLAGS, ZR, 0, 0);
        return (cond & 1u) ? CC_EQ : CC_NE;
    }
    if (cond < 10u) { /* HI: C and not Z */
        STATE(m, M_LDRB, 0, c);
        STATE(m, M_LDRB, 1, z);
        rrr(m, A_SUB | A_FLAGS, ZR, 0, 1, 0, 0);
        return (int)cond;
    }
    STATE(m, M_LDRB, 0, n);
    STATE(m, M_LDRB, 1, v);
    rrr(m, A_EOR, 0, 0, 1, 0, 0);
    if (cond >= 12u) {
        STATE(m, M_LDRB, 1, z);
        rrr(m, A_ORR, 0, 0, 1, 0, 0);
    }
    add_ri(m, A_SUB | A_FLAGS, ZR, 0, 0);
    return (cond & 1u) ? CC_NE : CC_EQ;
}

u32 emit_jump_if_late(Make *m, int bound)
{
    add_ri(m, A_ADD | A_FLAGS | WIDE, ZR, LEFT, (u32)bound);
    return emit_jump_if(m, CC_GE);
}

void emit_check_line(Make *m, u32 pc, u32 id, u32 way, Far *f)
{
    u32 set = (pc >> 4) & (ARM_IC_SETS - 1u), hit;
    size_t at = offsetof(JitState, live) + 4u * (2u * (ARM_IC_SETS * (u32)m->user + set));
    mov_ri(m, 1, id);
    ls(m, M_LDR, 0, ST, at + 4u * way);
    rrr(m, A_SUB | A_FLAGS, ZR, 0, 1, 0, 0);
    hit = emit_jump_if(m, CC_EQ);
    ls(m, M_LDR, 0, ST, at + 4u * (way ^ 1u));
    rrr(m, A_SUB | A_FLAGS, ZR, 0, 1, 0, 0);
    far_from(f, emit_jump_if(m, CC_NE));
    emit_aim(m, hit, emit_here(m));
}

void emit_add_left(Make *m, int cycles) { lea(m, LEFT, LEFT, cycles, WIDE); }

void emit_step(Make *m, const JitOp *o, u32 step)
{
    sync_state(m, &o->at);
    mov_ri(m, 0, step);
    emit_aim(m, jump(m, 0x94000000u), m->j->step);
}

void emit_op(Make *m, const JitOp *o, Far *f)
{
    m->held = HELD_NONE;
    switch (o->kind) {
    case J_ALU:
        data_processing(m, o);
        break;
    case J_MUL:
    case J_MULL:
        multiply(m, o);
        break;
    case J_LOAD:
        load(m, o, f);
        break;
    case J_STORE:
        store(m, o, f);
        break;
    case J_LDM:
    case J_STM:
        block_transfer(m, o, f);
        break;
    default: /* J_BX: bit 0 is kept, without it bit 1 goes too */
    {
        int rm = host_reg[o->rm];
        logic_ri(m, A_AND, 1, rm, ~3u);
        logic_ri(m, A_ANDS, ZR, rm, 1);
        put(m, 0x1A800000u | 1u << 16 | (u32)CC_NE << 12 | (u32)rm << 5); /* csel w0, rm, w1, ne */
        break;
    }
    }
}

#endif

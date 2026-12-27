/* ngage-emu: the JIT's back half for the Hitachi SH-4, little-endian (the
 * Sega Dreamcast's processor, and Linux on SH-4).
 *
 * Registers while compiled code runs: r0-r7 and r13 of the phone's processor
 * are in host registers (host_reg), the others stay in ArmCpu, which r13
 * points to; r14 points to the JitState. r0-r3 are free for every instruction;
 * r0 is the only one that some addressing modes and constants work with. The
 * flags are a byte each in JitState; right after a comparison its operands
 * are still in registers and are compared again (Make.held).
 *
 * JitState.left stays in memory, where its low half is all that is used
 * (arm_jit_run keeps slices short enough); a block begins with it in r1. It
 * does not count the cycles since the block (or a handler) began, which are
 * known when the code is made (Make.done) and added on the way out.
 *
 * Constants that no short instruction makes are loaded from behind the code
 * near them (literals). Conditional jumps reach 256 bytes and others 4 KB: a
 * block that turns out longer is made again with fewer instructions
 * (JIT_TOO_LONG), and jumps between blocks take their target from a literal,
 * which is also what arm_jit_link changes. */
#include "alu.h"
#include "arm_jit_emit.h"

#include <string.h>

#if NG_JIT && NG_JIT_SH4

#define NEXT 2 /* where the block goes on */
#define CPU  13
#define ST   14
#define SP   15

static const s8 host_reg[15] = { 4, 5, 6, 7, 8, 9, 10, 11, -1, -1, -1, -1, -1, 12, -1 };

#define ST_OFF(field)  ((u32)offsetof(JitState, field))
#define CPU_OFF(field) ((u32)offsetof(ArmCpu, field))

/* What the code below takes for granted: short offsets reach these, and
 * the D-cache's words are aligned. */
typedef char state_fits[offsetof(JitState, host_first) <= 60 && offsetof(JitState, cpu) <= 60 && offsetof(JitState, left) % 4 == 0 &&
                                offsetof(JitState, link) % 4 == 0 && offsetof(JitState, end) % 4 == 0
                            ? 1
                            : -1];
typedef char registers_fit[offsetof(ArmCpu, r) == 0 ? 1 : -1];
typedef char jumps_fit[sizeof(JitJump) == 16 && offsetof(JitJump, pc) < 16 ? 1 : -1];
typedef char lines_fit[sizeof(((JitDTable *)0)->host[0]) == 4 && JIT_DLINES * 4u <= 0x4000u ? 1 : -1];
typedef char data_fits[(offsetof(ArmCpu, mem) + offsetof(ArmMem, ddata)) % 4 == 0 ? 1 : -1];

/* Instructions with two registers: op | to << 8 | from << 4. */
enum
{
    S_MOV = 0x6003,
    S_ADD = 0x300C,
    S_ADDC = 0x300E,
    S_ADDV = 0x300F,
    S_SUB = 0x3008,
    S_SUBC = 0x300A,
    S_SUBV = 0x300B,
    S_AND = 0x2009,
    S_OR = 0x200B,
    S_XOR = 0x200A,
    S_TST = 0x2008,
    S_NOT = 0x6007,
    S_NEG = 0x600B,
    S_SWAPW = 0x6009,
    S_EXTUB = 0x600C,
    S_EXTUW = 0x600D,
    S_SHAD = 0x400C,
    S_SHLD = 0x400D,
    S_MUL = 0x0007,
    S_DMULS = 0x300D,
    S_DMULU = 0x3005,
    /* T = to ? from */
    S_EQ = 0x3000,
    S_HS = 0x3002,
    S_GE = 0x3003,
    S_HI = 0x3006,
    S_GT = 0x3007,
    /* memory: to and from as in the assembler's order */
    S_LDL = 0x6002, /* @from */
    S_LDW = 0x6001,
    S_LDB = 0x6000,
    S_LDL_R0 = 0x000E, /* @(r0, from) */
    S_LDW_R0 = 0x000D,
    S_LDB_R0 = 0x000C,
    S_STL_R0 = 0x0006, /* @(r0, to) */
    S_STW_R0 = 0x0005,
    S_STB_R0 = 0x0004,
    S_PUSH = 0x2006, /* @-to */
    S_POP = 0x6006   /* @from+ */
};

/* With one: op | reg << 8. */
enum
{
    S_MOVT = 0x0029,
    S_PZ = 0x4011, /* T = reg >= 0 */
    S_PL = 0x4015, /* T = reg > 0 */
    S_SHLL = 0x4000,
    S_SHLR = 0x4001,
    S_SHAR = 0x4021,
    S_ROTCR = 0x4025,
    S_SHLL2 = 0x4008,
    S_SHLR2 = 0x4009,
    S_SHLL8 = 0x4018,
    S_SHLR8 = 0x4019,
    S_SHLL16 = 0x4028,
    S_SHLR16 = 0x4029,
    S_JMP = 0x402B,
    S_JSR = 0x400B,
    S_PUSH_PR = 0x4022,
    S_POP_PR = 0x4026,
    S_MACH = 0x000A,
    S_MACL = 0x001A
};

#define S_NOP  0x0009u
#define S_CLRT 0x0008u
#define S_RTS  0x000Bu
#define S_BT   0x8900u
#define S_BF   0x8B00u
#define S_BRA  0xA000u

/* ---- encoding ---- */

static void put(Make *m, u32 insn)
{
    m->p[0] = (u8)insn;
    m->p[1] = (u8)(insn >> 8);
    m->p += 2;
}

static void patch(const Make *m, u32 at, u32 insn)
{
    m->j->code[at] = (u8)insn;
    m->j->code[at + 1u] = (u8)(insn >> 8);
}

static void put_word(Make *m, u32 v)
{
    ng_wr32le(m->p, v);
    m->p += 4;
}

static u32 address_of(const void *p) { return (u32)(uintptr_t)p; }

static void rr(Make *m, u32 op, int to, int from) { put(m, op | (u32)to << 8 | (u32)from << 4); }
static void r1(Make *m, u32 op, int reg) { put(m, op | (u32)reg << 8); }

static void mov_rr(Make *m, int to, int from)
{
    if (to != from) {
        rr(m, S_MOV, to, from);
    }
}

static int is_small(u32 v) { return v + 128u < 256u; }

static void mov_small(Make *m, int to, u32 v) { put(m, 0xE000u | (u32)to << 8 | (v & 0xFFu)); }

/* mov.l @(at, pc), to: the instruction at `insn` gets its literal at `at`. */
static void aim_literal(Make *m, u32 insn, u32 at)
{
    u32 words = (at - ((insn + 4u) & ~3u)) >> 2;
    if (words > 255u) {
        m->too_long = 1;
        return;
    }
    patch(m, insn, ((u32)m->j->code[insn + 1u] << 8) | words);
}

/* Writes the constants that the code so far loads. Nothing may run into them. */
static void put_literals(Make *m)
{
    u32 where[MAKE_LITERALS];
    int i, k;
    if (m->nliterals && (emit_here(m) & 2u)) {
        put(m, S_NOP);
    }
    for (i = 0; i < m->nliterals; i++) {
        for (k = 0; k < i && m->literal[k].v != m->literal[i].v; k++) {
        }
        where[i] = where[k];
        if (k == i) {
            where[i] = emit_here(m);
            put_word(m, m->literal[i].v);
        }
        aim_literal(m, m->literal[i].at, where[i]);
    }
    m->nliterals = 0;
}

/* Before the code of an instruction or of a part like it, none of which is
 * longer than 400 bytes: the constants go here if they would get too far away. */
static void room(Make *m)
{
    if (m->nliterals && (m->nliterals > MAKE_LITERALS / 2 || emit_here(m) - m->literal[0].at > 300u)) {
        u32 over = emit_here(m);
        put(m, S_BRA);
        put(m, S_NOP);
        put_literals(m);
        patch(m, over, S_BRA | (emit_here(m) - over - 4u) >> 1);
    }
}

/* to = v; T stays. */
static void mov_ri(Make *m, int to, u32 v)
{
    s32 s = (s32)v;
    if (is_small(v)) {
        mov_small(m, to, v);
    } else if (v < 256u) {
        mov_small(m, to, v);
        rr(m, S_EXTUB, to, to);
    } else if (!(v & 3u) && is_small((u32)(s / 4))) {
        mov_small(m, to, (u32)(s / 4));
        r1(m, S_SHLL2, to);
    } else if (!(v & 0xFFu) && is_small((u32)(s / 256))) {
        mov_small(m, to, (u32)(s / 256));
        r1(m, S_SHLL8, to);
    } else if (!(v & 0xFFFFu) && is_small((u32)(s / 65536))) {
        mov_small(m, to, (u32)(s / 65536));
        r1(m, S_SHLL16, to);
    } else if (m->nliterals == MAKE_LITERALS) {
        m->too_long = 1;
    } else {
        m->literal[m->nliterals].at = emit_here(m);
        m->literal[m->nliterals++].v = v;
        put(m, 0xD000u | (u32)to << 8);
    }
}

/* reg += v; T stays; tmp may change. */
static void add_ri(Make *m, int reg, u32 v, int tmp)
{
    if (is_small(v)) {
        if (v) {
            put(m, 0x7000u | (u32)reg << 8 | (v & 0xFFu));
        }
    } else {
        mov_ri(m, tmp, v);
        rr(m, S_ADD, reg, tmp);
    }
}

/* mov.l @(off, base), to and mov.l from, @(off, base); off <= 60 */
static void ldl(Make *m, int to, int base, u32 off) { put(m, 0x5000u | (u32)to << 8 | (u32)base << 4 | off >> 2); }
static void stl(Make *m, int from, int base, u32 off) { put(m, 0x1000u | (u32)base << 8 | (u32)from << 4 | off >> 2); }

/* r0 = a flag; a flag = r0 or T (which stays) */
static void load_flag(Make *m, u32 off) { put(m, 0x8400u | ST << 4 | off); }
static void store_byte(Make *m, u32 off) { put(m, 0x8000u | ST << 4 | off); }

static void store_t(Make *m, u32 off)
{
    r1(m, S_MOVT, 0);
    store_byte(m, off);
}

/* The register that has the phone's register g: tmp, loaded, if it is in
 * memory. T stays. */
static int get(Make *m, int g, int tmp)
{
    if (host_reg[g] >= 0) {
        return host_reg[g];
    }
    ldl(m, tmp, CPU, 4u * (u32)g);
    return tmp;
}

static void load_g(Make *m, int to, int g) { mov_rr(m, to, get(m, g, to)); }

static void store_g(Make *m, int g, int from)
{
    if (host_reg[g] >= 0) {
        mov_rr(m, host_reg[g], from);
    } else {
        stl(m, from, CPU, 4u * (u32)g);
    }
}

void emit_set(Make *m, int g, u32 v)
{
    int to = host_reg[g] >= 0 ? host_reg[g] : 3;
    room(m);
    mov_ri(m, to, v);
    store_g(m, g, to);
}

/* ---- jumps ---- */

/* A short jump over a few instructions if T is t; returns where it is. */
static u32 skip_if(Make *m, int t)
{
    put(m, t ? S_BT : S_BF);
    return emit_here(m) - 2u;
}

static void skip_to_here(Make *m, u32 at) { patch(m, at, ((u32)m->j->code[at + 1u] << 8) | (((emit_here(m) - at - 4u) >> 1) & 0xFFu)); }

/* cc: what T has to be. Written as the opposite jump over a BRA; emit_aim
 * puts a plain jump there if that reaches. */
u32 emit_jump_if(Make *m, int cc)
{
    put(m, (cc ? S_BF : S_BT) | 1u);
    put(m, S_BRA);
    put(m, S_NOP);
    return emit_here(m) - 6u;
}

void emit_aim(Make *m, u32 at, u32 target)
{
    s32 off = (s32)(target - (at + 4u)) / 2;
    u32 opposite = (u32)m->j->code[at + 1u] << 8;
    if (off >= -128 && off <= 127) {
        patch(m, at, (opposite ^ S_BT ^ S_BF) | ((u32)off & 0xFFu));
        patch(m, at + 2u, S_NOP);
        return;
    }
    off--;
    if (off < -2048 || off > 2047) {
        m->too_long = 1;
        return;
    }
    patch(m, at + 2u, S_BRA | ((u32)off & 0xFFFu));
}

/* Changes r0 only. */
void emit_jump(Make *m, u32 target)
{
    s32 off = (s32)(target - (emit_here(m) + 4u)) / 2;
    if (off >= -2048 && off <= 2047) {
        put(m, S_BRA | ((u32)off & 0xFFFu));
    } else {
        mov_ri(m, 0, address_of(m->j->code + target));
        r1(m, S_JMP, 0);
    }
    put(m, S_NOP);
    put_literals(m);
}

/* ---- the common parts ---- */

static void all_registers(Make *m, int load)
{
    int g;
    for (g = 0; g < 15; g++) {
        if (host_reg[g] >= 0 && load) {
            ldl(m, host_reg[g], CPU, 4u * (u32)g);
        } else if (host_reg[g] >= 0) {
            stl(m, host_reg[g], CPU, 4u * (u32)g);
        }
    }
}

/* *(ArmCpu + off) = r1; changes r0. T stays. */
static void store_cpu(Make *m, u32 off)
{
    mov_ri(m, 0, off);
    rr(m, S_STL_R0, CPU, 1);
}

void arm_jit_begin(JitState *j)
{
    Make m;
    int k;
    u32 out;
    m.j = j;
    m.p = j->code + j->used;
    m.nliterals = 0;
    m.too_long = 0;
    /* enter(JitState *, code) */
    j->enter = emit_here(&m);
    for (k = 8; k <= 14; k++) {
        rr(&m, S_PUSH, SP, k);
    }
    r1(&m, S_PUSH_PR, SP);
    mov_rr(&m, ST, 4);
    mov_rr(&m, 0, 5);
    ldl(&m, CPU, ST, ST_OFF(cpu));
    ldl(&m, 1, ST, ST_OFF(left));
    all_registers(&m, 1);
    r1(&m, S_JMP, 0);
    put(&m, S_NOP);
    /* the same as below where no store came right before */
    j->leave = emit_here(&m);
    mov_ri(&m, 1, 1);
    store_cpu(&m, CPU_OFF(st_pc));
    /* leave, to go on at NEXT: ArmCpu.st_pc is set already */
    j->leave_told = emit_here(&m);
    stl(&m, NEXT, ST, ST_OFF(next));
    all_registers(&m, 0);
    j->leave_synced = emit_here(&m); /* with everything in ArmCpu */
    r1(&m, S_POP_PR, SP);
    for (k = 14; k > 8; k--) {
        rr(&m, S_POP, k, SP);
    }
    put(&m, S_RTS);
    rr(&m, S_POP, 8, SP);
    put_literals(&m);
    /* step: NEXT its number, left up to date; comes back if the block goes on */
    j->step = emit_here(&m);
    r1(&m, S_PUSH_PR, SP);
    all_registers(&m, 0);
    mov_rr(&m, 4, ST);
    mov_ri(&m, 0, (u32)(uintptr_t)arm_jit_step);
    r1(&m, S_JSR, 0);
    rr(&m, S_MOV, 5, NEXT);
    r1(&m, S_POP_PR, SP);
    rr(&m, S_TST, 0, 0);
    out = skip_if(&m, 0);
    all_registers(&m, 1);
    put(&m, S_RTS);
    put(&m, S_NOP);
    skip_to_here(&m, out);
    mov_ri(&m, 1, 1); /* not back */
    stl(&m, 1, ST, ST_OFF(synced));
    emit_jump(&m, j->leave_synced);
    j->used = emit_here(&m);
}

#if defined(__sh__)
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
#else
void arm_jit_enter(JitState *j, u32 code) { sh4_sim_call(j->code + j->enter, address_of(j), address_of(j->code + code)); }
#endif

/* link is the literal that the jump takes its target from: data, so the
 * instruction cache does not matter. */
void arm_jit_link(JitState *j, u64 link, u32 code)
{
    ng_wr32le(j->code + (u32)(link - (u64)(uintptr_t)j->code), address_of(j->code + code));
}

/* ---- leaving ---- */

/* r1 = left + cycles, there and in JitState; changes r0. */
static void add_left(Make *m, int cycles)
{
    ldl(m, 1, ST, ST_OFF(left));
    if (cycles) {
        add_ri(m, 1, (u32)cycles, 0);
        stl(m, 1, ST, ST_OFF(left));
    }
}

/* ArmCpu's 64-bit value at off = the cycle in r3:r2 + n; changes r0, r1. */
static void store_cycle(Make *m, u32 off, u32 n)
{
    mov_small(m, 1, n);
    put(m, S_CLRT);
    rr(m, S_ADDC, 1, 2);
    store_cpu(m, off);
    mov_small(m, 1, 0);
    rr(m, S_ADDC, 1, 3);
    put(m, 0x7004u); /* add #4, r0 */
    rr(m, S_STL_R0, CPU, 1);
}

/* Tells ArmCpu what the interpreter must know at e; left is up to date. */
static void sync_state(Make *m, const JitEnd *e)
{
    u32 st_pc = 1;
    int k;
    if (e->sync) { /* r3:r2 = end + left */
        ldl(m, 1, ST, ST_OFF(left));
        ldl(m, 2, ST, ST_OFF(end));
        ldl(m, 3, ST, ST_OFF(end) + 4u);
        mov_rr(m, 0, 1);
        r1(m, S_SHLL, 0);
        rr(m, S_SUBC, 0, 0); /* its upper half */
        put(m, S_CLRT);
        rr(m, S_ADDC, 2, 1);
        rr(m, S_ADDC, 3, 0);
    }
    for (k = 0; k < 2 && (e->sync & JS_READY); k++) {
        if (e->ready_for[k]) {
            store_cycle(m, CPU_OFF(reg_ready) + 8u * e->ready_reg[k], e->ready_for[k]);
            if (k == 0 || e->ready_for[k] > e->ready_for[0]) {
                store_cycle(m, CPU_OFF(ready_max), e->ready_for[k]);
            }
        }
    }
    if (e->sync & JS_STORE) {
        store_cycle(m, CPU_OFF(st_end), 0);
        st_pc = (e->pc & ~1u) - ((e->pc & 1u) ? 2u : 4u);
    }
    mov_ri(m, 1, st_pc);
    store_cpu(m, CPU_OFF(st_pc));
}

void emit_leave(Make *m, const JitEnd *e, int done, int link)
{
    room(m);
    if (link) {
        u32 load, at;
        ldl(m, 1, ST, ST_OFF(left));
        load = emit_here(m);
        put(m, 0xD000u); /* mov.l @(at, pc), r0 */
        add_ri(m, 1, (u32)done, 2);
        r1(m, S_JMP, 0);
        stl(m, 1, ST, ST_OFF(left));
        if (emit_here(m) & 2u) {
            put(m, S_NOP);
        }
        at = emit_here(m);
        aim_literal(m, load, at);
        put_word(m, 0);
        put_literals(m);
        ng_wr32le(m->j->code + at, address_of(m->p)); /* until it is linked */
        mov_ri(m, 0, address_of(m->j->code + at));
        stl(m, 0, ST, ST_OFF(link));
    } else if (done) {
        add_left(m, done);
    }
    if (e->sync) {
        sync_state(m, e);
    }
    mov_ri(m, NEXT, e->pc);
    emit_jump(m, e->sync ? m->j->leave_told : m->j->leave);
}

/* Leaves to the address in NEXT (| 1 for Thumb). */
void emit_leave_to(Make *m, int done)
{
    u32 no;
    room(m);
    add_left(m, done);
    mov_rr(m, 3, NEXT);
    r1(m, S_SHLL2, 3);
    r1(m, S_SHLL, 3); /* bit 1 on, times sizeof(JitJump) */
    mov_ri(m, 0, (JIT_JUMPS - 1u) << 4);
    rr(m, S_AND, 3, 0);
    mov_ri(m, 0, address_of(m->j->jump[m->user]));
    rr(m, S_ADD, 3, 0);
    ldl(m, 0, 3, (u32)offsetof(JitJump, pc));
    rr(m, S_EQ, 0, NEXT);
    no = skip_if(m, 0);
    ldl(m, 0, 3, (u32)offsetof(JitJump, code));
    r1(m, S_JMP, 0);
    put(m, S_NOP);
    skip_to_here(m, no);
    emit_jump(m, m->j->leave);
}

/* ---- operands ---- */

/* reg shifted by n (left if positive, 1 to 31 either way); changes r0, T. */
static void shift_ri(Make *m, int reg, int n, int is_signed)
{
    u32 op = 0;
    switch (n) {
    case 1:
        op = S_SHLL;
        break;
    case 2:
        op = S_SHLL2;
        break;
    case 8:
        op = S_SHLL8;
        break;
    case 16:
        op = S_SHLL16;
        break;
    case -1:
        op = is_signed ? S_SHAR : S_SHLR;
        break;
    case -2:
        op = is_signed ? 0 : S_SHLR2;
        break;
    case -8:
        op = is_signed ? 0 : S_SHLR8;
        break;
    case -16:
        op = is_signed ? 0 : S_SHLR16;
        break;
    default:
        break;
    }
    if (op) {
        r1(m, op, reg);
    } else if (n) {
        mov_small(m, 0, (u32)n);
        rr(m, is_signed ? S_SHAD : S_SHLD, reg, 0);
    }
}

/* reg rotated right by r0, 0 to 31 (kept: no); changes r3. */
static void rotate_by_r0(Make *m, int reg)
{
    mov_rr(m, 3, reg);
    rr(m, S_NEG, 0, 0);
    rr(m, S_SHLD, reg, 0);
    put(m, 0x7020u); /* add #32, r0 */
    rr(m, S_SHLD, 3, 0);
    rr(m, S_OR, reg, 3);
}

/* rm shifted by an immediate, in the register returned: rm's own if there is
 * nothing to shift, or tmp (not r0 or r3, which change). carry: JitState.c too. */
static int shifted(Make *m, const JitOp *o, int tmp, int carry)
{
    int left = o->sh == SH_LSL, amt = o->amt;
    if (left && !amt) {
        return get(m, o->rm, tmp);
    }
    if (o->sh == SH_ROR && !amt) { /* RRX */
        load_flag(m, ST_OFF(c));
        load_g(m, tmp, o->rm);
        r1(m, S_PL, 0);
        r1(m, S_ROTCR, tmp);
        if (carry) {
            store_t(m, ST_OFF(c));
        }
        return tmp;
    }
    load_g(m, tmp, o->rm);
    if (o->sh == SH_ROR) {
        if (amt == 16) {
            rr(m, S_SWAPW, tmp, tmp);
        } else {
            mov_small(m, 0, (u32)amt);
            rotate_by_r0(m, tmp);
        }
        if (carry) { /* its last bit */
            mov_rr(m, 0, tmp);
            r1(m, S_SHLL, 0);
            store_t(m, ST_OFF(c));
        }
        return tmp;
    }
    amt = amt ? amt : 32;
    if (carry || amt == 32) { /* the last bit by itself: it goes to T */
        shift_ri(m, tmp, left ? amt - 1 : 1 - amt, o->sh == SH_ASR);
        r1(m, left ? S_SHLL : o->sh == SH_ASR ? S_SHAR
                                              : S_SHLR,
           tmp);
        if (carry) {
            store_t(m, ST_OFF(c));
        }
    } else {
        shift_ri(m, tmp, left ? amt : -amt, o->sh == SH_ASR);
    }
    return tmp;
}

/* r2 = rm shifted by rs; the carry too if it is wanted. Changes r0, r3. */
static void shift_by_register(Make *m, const JitOp *o, int carry)
{
    u32 none = 0, few;
    rr(m, S_EXTUB, 0, get(m, o->rs, 0));
    load_g(m, 2, o->rm);
    if (carry) { /* by one less, then by one into T */
        rr(m, S_TST, 0, 0);
        none = skip_if(m, 1);
        if (o->sh != SH_ROR) {
            put(m, 0x70FFu); /* add #-1, r0 */
        }
    }
    if (o->sh == SH_ROR) {
        put(m, 0xC91Fu); /* and #31, r0 */
        rotate_by_r0(m, 2);
    } else {
        mov_small(m, 3, 32);
        rr(m, S_HS, 0, 3);
        few = skip_if(m, 0);
        if (o->sh == SH_LSL) {
            mov_small(m, 2, 0);
        } else {
            mov_rr(m, 0, 3);
        }
        skip_to_here(m, few);
        if (o->sh != SH_LSL) {
            rr(m, S_NEG, 0, 0);
        }
        rr(m, o->sh == SH_ASR ? S_SHAD : S_SHLD, 2, 0);
    }
    if (carry) {
        static const u16 last[4] = { S_SHLL, S_SHLR, S_SHAR, S_SHLL };
        if (o->sh == SH_ROR) { /* the result's last bit */
            mov_rr(m, 0, 2);
        }
        r1(m, last[o->sh], o->sh == SH_ROR ? 0 : 2);
        store_t(m, ST_OFF(c));
        skip_to_here(m, none);
    }
}

/* ---- memory ---- */

/* r0 = the host's address less the phone's of the line that the address in
 * reg (not r0, r2 or r3, which change) is in. */
static void find_line(Make *m, Far *f, const JitDTable *t, int reg, int size)
{
    mov_rr(m, 2, reg);
    r1(m, S_SHLR2, 2);
    mov_ri(m, 0, (JIT_DLINES - 1u) << 2);
    rr(m, S_AND, 2, 0);
    mov_ri(m, 0, address_of(t->key));
    rr(m, S_LDL_R0, 3, 2);
    mov_small(m, 0, 0xF0u | (u32)(size - 1));
    rr(m, S_AND, 0, reg);
    rr(m, S_EQ, 3, 0);
    far_from(f, emit_jump_if(m, 0));
    mov_ri(m, 0, address_of(t->host));
    rr(m, S_LDL_R0, 0, 2);
}

/* The register with the address: r1, or rn's own where that does not change. */
static int address(Make *m, const JitOp *o)
{
    if (o->rn == JIT_NO_REG) {
        mov_ri(m, 1, o->imm);
    } else if (o->post) {
        load_g(m, 1, o->rn);
    } else if (o->has_imm) {
        if (!o->imm) {
            return get(m, o->rn, 1);
        }
        load_g(m, 1, o->rn);
        add_ri(m, 1, o->sub ? 0u - o->imm : o->imm, 0);
    } else {
        int by = shifted(m, o, 2, 0);
        load_g(m, 1, o->rn);
        rr(m, o->sub ? S_SUB : S_ADD, 1, by);
    }
    return 1;
}

/* Changes r0, r2 and r3 where the offset is added after the access. */
static void write_back(Make *m, const JitOp *o, int at)
{
    int rn;
    if (!o->wback) {
        return;
    }
    if (!o->post) {
        store_g(m, o->rn, at);
        return;
    }
    if (o->has_imm) {
        rn = get(m, o->rn, 2);
        add_ri(m, rn, o->sub ? 0u - o->imm : o->imm, 0);
    } else {
        int by = shifted(m, o, 2, 0);
        rn = get(m, o->rn, 3);
        rr(m, o->sub ? S_SUB : S_ADD, rn, by);
    }
    store_g(m, o->rn, rn);
}

/* NEXT as LDR, LDM and data processing leave it in r15. */
static void align_next(Make *m, int thumb)
{
    if (thumb) {
        mov_small(m, 0, 1);
        rr(m, S_OR, NEXT, 0);
    } else {
        mov_small(m, 0, 0xFCu);
        rr(m, S_AND, NEXT, 0);
    }
}

static void load(Make *m, const JitOp *o, Far *f)
{
    int to = o->rd == 15u ? NEXT : host_reg[o->rd] >= 0 ? host_reg[o->rd]
                                                        : 3;
    int at = address(m, o);
    find_line(m, f, &m->j->rd[m->user], at, o->size);
    if (o->wback) { /* the loaded value wins over it */
        if (!o->post) {
            write_back(m, o, at);
        }
        if (at != 1) {
            mov_rr(m, 1, at);
        }
        rr(m, S_ADD, 1, 0);
        if (o->post) {
            write_back(m, o, at);
        }
        rr(m, o->size == 4 ? S_LDL : o->size == 2 ? S_LDW
                                                  : S_LDB,
           to, 1);
    } else {
        rr(m, o->size == 4 ? S_LDL_R0 : o->size == 2 ? S_LDW_R0
                                                     : S_LDB_R0,
           to, at);
    }
    if (o->size != 4 && !o->sgn) {
        rr(m, o->size == 2 ? S_EXTUW : S_EXTUB, to, to);
    }
    if (o->rd == 15u) {
        align_next(m, 0);
    } else {
        store_g(m, o->rd, to);
    }
}

static void stored(Make *m)
{
    mov_small(m, 0, 1);
    store_byte(m, ST_OFF(stored));
}

static void store(Make *m, const JitOp *o, Far *f)
{
    int at = address(m, o);
    find_line(m, f, &m->j->wr[m->user], at, o->size);
    rr(m, o->size == 4 ? S_STL_R0 : o->size == 2 ? S_STW_R0
                                                 : S_STB_R0,
       at, get(m, o->rd, 2));
    write_back(m, o, at);
    stored(m);
}

/* LDM and STM: every line it touches is looked up; the lines have to follow
 * each other in the host's memory too (they do within a page). */
static void block_transfer(Make *m, const JitOp *o, Far *f)
{
    int is_load = o->kind == J_LDM, n = ng_popcount16(o->list), g;
    const JitDTable *t = is_load ? &m->j->rd[m->user] : &m->j->wr[m->user];
    s32 last = 4 * (n - 1), off;
    u32 k = 0;
    load_g(m, 1, o->rn);
    add_ri(m, 1, o->imm, 0);
    for (off = last; off >= 0; off = off > 16 ? (off - 1) / 16 * 16 : off ? 0
                                                                          : -1) {
        add_ri(m, 1, (u32)off, 0);
        find_line(m, f, t, 1, 4);
        add_ri(m, 1, 0u - (u32)off, 0);
        if (off == last && n > 1) {
            stl(m, 0, ST, ST_OFF(host_first));
        } else if (off != last) {
            ldl(m, 3, ST, ST_OFF(host_first));
            rr(m, S_EQ, 3, 0);
            far_from(f, emit_jump_if(m, 0));
        }
    }
    rr(m, S_ADD, 1, 0);
    if (is_load && o->step) { /* the base is not in the list then */
        int rn = get(m, o->rn, 3);
        add_ri(m, rn, (u32)o->step, 0);
        store_g(m, o->rn, rn);
    }
    for (g = 0; g < 16; g++) {
        if (!(o->list & (1u << g))) {
            continue;
        }
        if (is_load) {
            int to = g == 15 ? NEXT : host_reg[g] >= 0 ? host_reg[g]
                                                       : 3;
            ldl(m, to, 1, 4u * k);
            if (g < 15) {
                store_g(m, g, to);
            }
        } else {
            stl(m, get(m, g, 3), 1, 4u * k);
        }
        k++;
    }
    if (!is_load) {
        if (o->step) {
            int rn = get(m, o->rn, 3);
            add_ri(m, rn, (u32)o->step, 0);
            store_g(m, o->rn, rn);
        }
        stored(m);
    } else if (o->list & 0x8000u) {
        align_next(m, o->thumb);
    }
}

/* ---- data processing ---- */

/* N and Z of the value in reg, those that are looked at later; changes r0. */
static void keep_nz(Make *m, const JitOp *o, int reg)
{
    if (o->live & JF_Z) {
        rr(m, S_TST, reg, reg);
        store_t(m, ST_OFF(z));
    }
    if (o->live & JF_N) {
        mov_rr(m, 0, reg);
        r1(m, S_SHLL, 0);
        store_t(m, ST_OFF(n));
    }
    m->held = HELD_NZ;
    m->held_result = reg;
}

static void set_carry(Make *m, u32 v)
{
    mov_small(m, 0, v);
    store_byte(m, ST_OFF(c));
}

/* to = a op b, for an op where the order does not matter; to may be a or b. */
static void either_way(Make *m, u32 op, int to, int a, int b)
{
    if (to == b) {
        b = a;
    } else {
        mov_rr(m, to, a);
    }
    rr(m, op, to, b);
}

/* ADC and SBC (RSC: with its operands the other way round), in r3. a and b
 * change if they are r1 and r2. */
static void with_carry(Make *m, const JitOp *o, int a, int b)
{
    int add = o->op == 5u;
    load_flag(m, ST_OFF(c));
    mov_rr(m, 3, a);
    if (add) {
        r1(m, S_PL, 0);
    } else {
        rr(m, S_TST, 0, 0);
    }
    rr(m, add ? S_ADDC : S_SUBC, 3, b);
    if (o->live & JF_C) {
        r1(m, S_MOVT, 0);
        if (!add) {
            put(m, 0xCA01u); /* xor #1, r0 */
        }
        store_byte(m, ST_OFF(c));
    }
    if (o->live & JF_V) {
        /* (a ^ result) & (b ^ result), or & (a ^ b) */
        mov_rr(m, 0, b);
        rr(m, S_XOR, 0, add ? 3 : a);
        mov_rr(m, 2, a);
        rr(m, S_XOR, 2, 3);
        rr(m, S_AND, 0, 2);
        r1(m, S_SHLL, 0);
        store_t(m, ST_OFF(v));
    }
}

static void data_processing(Make *m, const JitOp *o)
{
    int logic = o->op < 2u || o->op == 8u || o->op == 9u || o->op >= 12u, moves = o->op == 0xDu || o->op == 0xFu;
    int carry = (o->live & JF_C) && (o->sets & JF_C) && logic;
    int to = o->rd < 15u && host_reg[o->rd] >= 0 ? host_reg[o->rd] : 3; /* where the result ends up */
    int a = 1, b = 2, r;
    u32 imm = o->op == 0xEu || o->op == 0xFu ? ~o->imm : o->imm, op = o->op;
    if (o->has_imm && carry) {
        set_carry(m, o->imm >> 31);
    }
    if (o->has_imm) {
        if (moves) {
            mov_ri(m, to, imm);
            b = to;
        } else if (!o->sets && (op == 2u || op == 4u) && o->rn != 15u) {
            /* the plain additions, addresses mostly */
            mov_rr(m, to, get(m, o->rn, to));
            add_ri(m, to, op == 2u ? 0u - imm : imm, 0);
            if (o->rd == 15u) {
                mov_rr(m, NEXT, to);
                align_next(m, o->thumb);
            } else {
                store_g(m, o->rd, to);
            }
            return;
        } else {
            mov_ri(m, b, imm);
        }
    } else if (o->by_reg) {
        shift_by_register(m, o, carry);
    } else if (o->rm == 15u) {
        int c = 0;
        mov_ri(m, b, alu_shift_imm(o->sh, o->pc + 8u, o->amt, 0, &c));
        if (carry && (o->sh || o->amt)) {
            set_carry(m, (u32)c);
        }
    } else {
        if (op == 0xDu && to != 3) {
            b = to; /* shifted in place */
        }
        b = shifted(m, o, b, carry && (o->sh || o->amt));
    }
    if (!moves) {
        if (o->rn == 15u) {
            mov_ri(m, a, o->pc + (o->by_reg ? 12u : 8u));
        } else {
            a = get(m, o->rn, a);
        }
    }
    if (op == 3u || op == 7u) { /* RSB, RSC */
        int swap = a;
        a = b;
        b = swap;
        op = op == 3u ? 2u : 6u;
    }
    /* Straight into rd's register, unless the flags still need what it has. */
    r = to != a && to != b ? to : (o->sets && !logic) ? 3
                                                      : to;
    if (o->rd == JIT_NO_REG) {
        r = 3;
    }
    switch (op) {
    case 0x0: /* AND */
    case 0x8: /* TST */
        either_way(m, S_AND, r, a, b);
        break;
    case 0x1: /* EOR */
    case 0x9: /* TEQ */
        either_way(m, S_XOR, r, a, b);
        break;
    case 0xC: /* ORR */
        either_way(m, S_OR, r, a, b);
        break;
    case 0xE: /* BIC */
        if (!o->has_imm) {
            rr(m, S_NOT, 2, b);
            b = 2;
        }
        either_way(m, S_AND, r, a, b);
        break;
    case 0xD: /* MOV */
        if (host_reg[o->rd < 15u ? o->rd : 14u] < 0) {
            r = b; /* it only has to be stored */
        } else {
            mov_rr(m, r, b);
        }
        break;
    case 0xF: /* MVN */
        if (!o->has_imm) {
            rr(m, S_NOT, r, b);
        }
        break;
    case 0x4: /* ADD */
    case 0xB: /* CMN */
        either_way(m, S_ADD, r, a, b);
        if (o->live & JF_C) {
            rr(m, S_HI, b, r);
            store_t(m, ST_OFF(c));
        }
        if (o->live & JF_V) {
            mov_rr(m, 0, a);
            rr(m, S_ADDV, 0, b);
            store_t(m, ST_OFF(v));
        }
        break;
    case 0x2: /* SUB */
    case 0xA: /* CMP */
        if (r == b && r != a) {
            rr(m, S_NEG, r, b);
            rr(m, S_ADD, r, a);
        } else {
            mov_rr(m, r, a);
            rr(m, S_SUB, r, b);
        }
        if (o->live & JF_C) {
            rr(m, S_HS, a, b);
            store_t(m, ST_OFF(c));
        }
        if (o->live & JF_V) {
            mov_rr(m, 0, a);
            rr(m, S_SUBV, 0, b);
            store_t(m, ST_OFF(v));
        }
        break;
    default: /* ADC, SBC and RSC */
        with_carry(m, o, a, b);
        r = 3;
        break;
    }
    if (o->sets) {
        keep_nz(m, o, r);
        if (op == 0xAu) {
            m->held = HELD_SUB;
            m->held_a = a;
            m->held_b = b;
        }
    }
    if (o->rd == 15u) {
        mov_rr(m, NEXT, r);
        align_next(m, o->thumb);
    } else if (o->rd != JIT_NO_REG) {
        store_g(m, o->rd, r);
    }
}

/* Adds the multiplier's early-termination steps beyond the first (0-3) to
 * left: how many bytes of rs matter. */
static void multiplier_steps(Make *m, int rs, int is_signed)
{
    ldl(m, 1, ST, ST_OFF(left));
    load_g(m, 2, rs);
    if (is_signed) {
        mov_rr(m, 3, 2);
        r1(m, S_SHLL, 3);
        rr(m, S_SUBC, 3, 3);
        rr(m, S_XOR, 2, 3);
    }
    mov_small(m, 0, 0);
    mov_small(m, 3, 0xFFu);
    rr(m, S_EXTUB, 3, 3);
    rr(m, S_HI, 2, 3);
    rr(m, S_ADDC, 1, 0);
    mov_small(m, 3, 0xFFu);
    rr(m, S_EXTUW, 3, 3);
    rr(m, S_HI, 2, 3);
    rr(m, S_ADDC, 1, 0);
    mov_small(m, 3, 0xFFu);
    r1(m, S_SHLR8, 3);
    rr(m, S_HI, 2, 3);
    rr(m, S_ADDC, 1, 0);
    stl(m, 1, ST, ST_OFF(left));
}

static void multiply(Make *m, const JitOp *o)
{
    int rm, rs;
    multiplier_steps(m, o->rs, o->kind == J_MUL || o->sgn);
    rm = get(m, o->rm, 1);
    rs = get(m, o->rs, 2);
    if (o->kind == J_MUL) {
        rr(m, S_MUL, rm, rs);
        r1(m, S_MACL, 3);
        if (o->ra != JIT_NO_REG) {
            rr(m, S_ADD, 3, get(m, o->ra, 1));
        }
        if (o->sets) {
            keep_nz(m, o, 3);
        }
        store_g(m, o->rd, 3);
        return;
    }
    rr(m, o->sgn ? S_DMULS : S_DMULU, rm, rs);
    r1(m, S_MACL, 2);
    r1(m, S_MACH, 3);
    if (o->op) {
        put(m, S_CLRT);
        rr(m, S_ADDC, 2, get(m, o->rd, 1));
        rr(m, S_ADDC, 3, get(m, o->ra, 1));
    }
    store_g(m, o->rd, 2);
    store_g(m, o->ra, 3);
}

/* ---- the rest ---- */

int emit_test(Make *m, u32 cond)
{
    static const u8 flag[4] = { offsetof(JitState, z), offsetof(JitState, c), offsetof(JitState, n), offsetof(JitState, v) };
    static const u16 compare[7] = { S_EQ, S_HS, 0, 0, S_HI, S_GE, S_GT };
    int no = (int)(cond & 1u);
    room(m);
    if (m->held == HELD_SUB && compare[cond >> 1]) {
        rr(m, compare[cond >> 1], m->held_a, m->held_b);
        return !no;
    }
    if (m->held != HELD_NONE && cond < 2u) {
        rr(m, S_TST, m->held_result, m->held_result);
        return !no;
    }
    if (m->held != HELD_NONE && cond >> 1 == 2u) {
        r1(m, S_PZ, m->held_result);
        return no;
    }
    m->held = HELD_NONE;
    if (cond < 8u) {
        load_flag(m, flag[cond >> 1]);
        rr(m, S_TST, 0, 0);
        return no;
    }
    if (cond < 10u) { /* HI: C and not Z */
        load_flag(m, ST_OFF(c));
        mov_rr(m, 3, 0);
        load_flag(m, ST_OFF(z));
        rr(m, S_HI, 3, 0);
        return !no;
    }
    load_flag(m, ST_OFF(n));
    mov_rr(m, 3, 0);
    load_flag(m, ST_OFF(v));
    rr(m, S_XOR, 0, 3);
    if (cond >= 12u) {
        mov_rr(m, 3, 0);
        load_flag(m, ST_OFF(z));
        rr(m, S_OR, 0, 3);
    }
    rr(m, S_TST, 0, 0);
    return !no;
}

/* A block's first instructions: left is in r1. */
u32 emit_jump_if_late(Make *m, int bound)
{
    add_ri(m, 1, (u32)bound, 0);
    r1(m, S_PZ, 1);
    return emit_jump_if(m, 1);
}

void emit_check_line(Make *m, u32 pc, u32 id, u32 way, Far *f)
{
    u32 set = (pc >> 4) & (ARM_IC_SETS - 1u), hit;
    room(m);
    mov_ri(m, 0, address_of(m->j->live[m->user][set]));
    mov_ri(m, 3, id);
    ldl(m, 2, 0, 4u * way);
    rr(m, S_EQ, 2, 3);
    hit = skip_if(m, 1);
    ldl(m, 2, 0, 4u * (way ^ 1u));
    rr(m, S_EQ, 2, 3);
    far_from(f, emit_jump_if(m, 0));
    skip_to_here(m, hit);
}

void emit_add_left(Make *m, int cycles)
{
    room(m);
    if (cycles) {
        add_left(m, cycles);
    }
}

void emit_step(Make *m, const JitOp *o, u32 step)
{
    room(m);
    sync_state(m, &o->at);
    mov_ri(m, 0, address_of(m->j->code + m->j->step));
    mov_ri(m, NEXT, step);
    r1(m, S_JSR, 0);
    put(m, S_NOP);
}

void emit_op(Make *m, const JitOp *o, Far *f)
{
    room(m);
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
        u32 thumb;
        load_g(m, 0, o->rm);
        mov_rr(m, NEXT, 0);
        put(m, 0xC801u); /* tst #1, r0 */
        thumb = skip_if(m, 0);
        align_next(m, 0);
        skip_to_here(m, thumb);
        break;
    }
    }
}

#endif

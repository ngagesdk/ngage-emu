/* ngage-emu: the JIT's back half for x86-64, System V and Windows.
 *
 * Registers while compiled code runs: r0-r7 and r13 of the phone's processor
 * are in host registers (host_reg), the others stay in ArmCpu, which rbp
 * points to; r14 points to the JitState and r15 is JitState.left, not counting
 * the cycles since the block (or a handler) began, which are known when the
 * code is made (Make.done) and added on the way out. rax, rcx and rdx are
 * free for every instruction. The flags are a byte each in JitState; right after
 * the instruction that set them the host's own are used (Make.held). */
#include "alu.h"
#include "arm_jit_emit.h"

#include <string.h>

#if defined(__x86_64__) || defined(_M_X64)

enum
{
    RAX,
    RCX,
    RDX,
    RBX,
    RSP,
    RBP,
    RSI,
    RDI,
    R8,
    R9,
    R10,
    R11,
    R12,
    R13,
    R14,
    R15
};

#define CPU  RBP
#define ST   R14
#define LEFT R15

static const s8 host_reg[17] = { RBX, RSI, RDI, R8, R9, R10, R11, R12, -1, -1, -1, -1, -1, R13, -1, -1, -1 };

/* x86's condition codes. */
enum
{
    CC_O,
    CC_NO,
    CC_B,
    CC_AE,
    CC_E,
    CC_NE,
    CC_BE,
    CC_A,
    CC_S,
    CC_NS,
    CC_L = 12,
    CC_GE,
    CC_LE,
    CC_G
};

/* ALU operations as x86 numbers them. */
enum
{
    X_ADD,
    X_OR,
    X_ADC,
    X_SBB,
    X_AND,
    X_SUB,
    X_XOR,
    X_CMP
};

/* ---- encoding ---- */

static void b1(Make *m, u32 v) { *m->p++ = (u8)v; }

static void b4(Make *m, u32 v)
{
    ng_wr32le(m->p, v);
    m->p += 4;
}

static void b8(Make *m, u64 v)
{
    b4(m, (u32)v);
    b4(m, (u32)(v >> 32));
}

/* A prefix if it needs one; byte: reg or rm names a byte register, which for
 * RSI and RDI takes a prefix. */
static void rex(Make *m, int w, int reg, int index, int rm, int byte)
{
    u32 r = 0x40u | (u32)w << 3 | (u32)(reg >> 3) << 2 | (u32)(index >> 3) << 1 | (u32)(rm >> 3);
    if (r != 0x40u || byte) {
        b1(m, r);
    }
}

static void opcode(Make *m, u32 op)
{
    if (op > 0xFFu) {
        b1(m, 0x0F);
    }
    b1(m, op & 0xFFu);
}

/* op reg, rm (op above FFh: 0F and its low byte) */
static void rr(Make *m, u32 op, int reg, int rm, int w)
{
    rex(m, w, reg, 0, rm, 0);
    opcode(m, op);
    b1(m, 0xC0u | (u32)(reg & 7) << 3 | (u32)(rm & 7));
}

static void mem_operand(Make *m, int reg, int base, s32 disp)
{
    u32 mod = disp >= -128 && disp < 128 ? 0x40u : 0x80u;
    b1(m, mod | (u32)(reg & 7) << 3 | (u32)(base & 7));
    if ((base & 7) == RSP) {
        b1(m, 0x24);
    }
    if (mod == 0x40u) {
        b1(m, (u32)disp & 0xFFu);
    } else {
        b4(m, (u32)disp);
    }
}

/* op reg, [base + disp] */
static void rm(Make *m, u32 op, int reg, int base, s32 disp, int w, int byte)
{
    rex(m, w, reg, 0, base, byte);
    opcode(m, op);
    mem_operand(m, reg, base, disp);
}

/* op reg, [base + index * (1 << scale) + disp] */
static void rx(Make *m, u32 op, int reg, int base, int index, int scale, s32 disp, int w, int byte)
{
    rex(m, w, reg, index, base, byte);
    opcode(m, op);
    b1(m, 0x84u | (u32)(reg & 7) << 3);
    b1(m, (u32)scale << 6 | (u32)(index & 7) << 3 | (u32)(base & 7));
    b4(m, (u32)disp);
}

static s32 cpu_off(int g) { return (s32)offsetof(ArmCpu, r) + 4 * g; }
#define ST_OFF(field) ((s32)offsetof(JitState, field))

/* op reg, the phone's register g */
static void rg(Make *m, u32 op, int reg, int g)
{
    if (host_reg[g] >= 0) {
        rr(m, op, reg, host_reg[g], 0);
    } else {
        rm(m, op, reg, CPU, cpu_off(g), 0, 0);
    }
}

static void mov_rr(Make *m, int to, int from)
{
    if (to != from) {
        rr(m, 0x8B, to, from, 0);
    }
}

static void mov_ri(Make *m, int to, u32 v)
{
    rex(m, 0, 0, 0, to, 0);
    b1(m, 0xB8u + (u32)(to & 7));
    b4(m, v);
}

static void load_g(Make *m, int to, int g)
{
    if (host_reg[g] != to) {
        rg(m, 0x8B, to, g);
    }
}

static void store_g(Make *m, int g, int from)
{
    if (host_reg[g] != from) {
        rg(m, 0x89, from, g);
    }
}

void emit_set(Make *m, int g, u32 v)
{
    if (host_reg[g] >= 0) {
        mov_ri(m, host_reg[g], v);
    } else {
        rm(m, 0xC7, 0, CPU, cpu_off(g), 0, 0);
        b4(m, v);
    }
}

/* x reg, v; w: 64 bits, v extended with its sign */
static void alu_ri(Make *m, int x, int reg, u32 v, int w)
{
    int small = (s32)v >= -128 && (s32)v < 128;
    rex(m, w, 0, 0, reg, 0);
    b1(m, small ? 0x83 : 0x81);
    b1(m, 0xC0u | (u32)x << 3 | (u32)(reg & 7));
    if (small) {
        b1(m, v & 0xFFu);
    } else {
        b4(m, v);
    }
}

static void alu_rr(Make *m, int x, int to, int from) { rr(m, (u32)x * 8u + 3u, to, from, 0); }

/* shift: 0 rol, 1 ror, 3 rcr, 4 shl, 5 shr, 7 sar */
static void shift_ri(Make *m, int shift, int reg, u32 n, int w)
{
    rex(m, w, 0, 0, reg, 0);
    b1(m, 0xC1);
    b1(m, 0xC0u | (u32)shift << 3 | (u32)(reg & 7));
    b1(m, n);
}

static void shift_rcl(Make *m, int shift, int reg, int w)
{
    rex(m, w, 0, 0, reg, 0);
    b1(m, 0xD3);
    b1(m, 0xC0u | (u32)shift << 3 | (u32)(reg & 7));
}

/* lea to, [from + v], 32 or 64 bits */
static void lea(Make *m, int to, int from, s32 v, int w)
{
    if (v || to != from) {
        rm(m, 0x8D, to, from, v, w, 0);
    }
}

static void set_flag(Make *m, int cc, s32 off)
{
    rm(m, 0x190u + (u32)cc, 0, ST, off, 0, 0);
}

/* cmp byte [JitState + off], v */
static void cmp_flag(Make *m, s32 off, u32 v)
{
    rm(m, 0x80, 7, ST, off, 0, 0);
    b1(m, v);
}

/* A jump whose target is not known yet: returns where its offset is. */
u32 emit_jump_if(Make *m, int cc)
{
    b1(m, 0x0F);
    b1(m, 0x80u + (u32)cc);
    b4(m, 0);
    return emit_here(m) - 4u;
}

static u32 jmp(Make *m)
{
    b1(m, 0xE9);
    b4(m, 0);
    return emit_here(m) - 4u;
}

void emit_aim(const Make *m, u32 at, u32 target) { ng_wr32le(m->j->code + at, target - (at + 4u)); }

void emit_jump(Make *m, u32 target) { emit_aim(m, jmp(m), target); }

static void call_to(Make *m, u32 target)
{
    b1(m, 0xE8);
    b4(m, 0);
    emit_aim(m, emit_here(m) - 4u, target);
}

/* ---- the common parts ---- */

static const u8 kept[8] = { RBX, RBP, RSI, RDI, R12, R13, R14, R15 };

static void push(Make *m, int reg)
{
    rex(m, 0, 0, 0, reg, 0);
    b1(m, 0x50u + (u32)(reg & 7));
}

static void pop(Make *m, int reg)
{
    rex(m, 0, 0, 0, reg, 0);
    b1(m, 0x58u + (u32)(reg & 7));
}

static void all_registers(Make *m, u32 op)
{
    int g;
    for (g = 0; g < 15; g++) {
        if (host_reg[g] >= 0) {
            rm(m, op, host_reg[g], CPU, cpu_off(g), 0, 0);
        }
    }
}

void arm_jit_begin(JitState *j)
{
    Make m;
    int k;
    m.j = j;
    m.p = j->code + j->used;
    /* enter(JitState *, code) */
    j->enter = emit_here(&m);
    for (k = 0; k < 8; k++) {
        push(&m, kept[k]);
    }
    alu_ri(&m, X_SUB, RSP, 40, 1); /* aligned to 16, and Windows' 32 bytes for a callee */
#ifdef _WIN32
    rr(&m, 0x8B, ST, RCX, 1);
    rr(&m, 0x8B, RAX, RDX, 1);
#else
    rr(&m, 0x8B, ST, RDI, 1);
    rr(&m, 0x8B, RAX, RSI, 1);
#endif
    rm(&m, 0x8B, CPU, ST, ST_OFF(cpu), 1, 0);
    rm(&m, 0x8B, LEFT, ST, ST_OFF(left), 1, 0);
    all_registers(&m, 0x8B);
    b1(&m, 0xFF); /* jmp rax */
    b1(&m, 0xE0);
    /* leave, to go on at eax: ArmCpu.st_pc is set already */
    j->leave_told = emit_here(&m);
    rm(&m, 0x89, RAX, ST, ST_OFF(next), 0, 0);
    rm(&m, 0x89, LEFT, ST, ST_OFF(left), 1, 0);
    all_registers(&m, 0x89);
    j->leave_synced = emit_here(&m); /* with everything in ArmCpu */
    alu_ri(&m, X_ADD, RSP, 40, 1);
    for (k = 7; k >= 0; k--) {
        pop(&m, kept[k]);
    }
    b1(&m, 0xC3);
    /* the same where no store came right before */
    j->leave = emit_here(&m);
    rm(&m, 0xC7, 0, CPU, (s32)offsetof(ArmCpu, st_pc), 0, 0);
    b4(&m, 1);
    emit_jump(&m, j->leave_told);
    /* step: eax its number, LEFT up to date; comes back if the block goes on */
    j->step = emit_here(&m);
    rm(&m, 0x89, LEFT, ST, ST_OFF(left), 1, 0);
    all_registers(&m, 0x89);
    alu_ri(&m, X_SUB, RSP, 40, 1);
#ifdef _WIN32
    rr(&m, 0x8B, RCX, ST, 1);
    mov_rr(&m, RDX, RAX);
#else
    rr(&m, 0x8B, RDI, ST, 1);
    mov_rr(&m, RSI, RAX);
#endif
    rex(&m, 1, 0, 0, RAX, 0); /* mov rax, imm64; call rax */
    b1(&m, 0xB8);
    b8(&m, (u64)(uintptr_t)arm_jit_step);
    b1(&m, 0xFF);
    b1(&m, 0xD0);
    alu_ri(&m, X_ADD, RSP, 40, 1);
    rr(&m, 0x85, RAX, RAX, 0);
    k = (int)emit_jump_if(&m, CC_NE);
    rm(&m, 0x8B, LEFT, ST, ST_OFF(left), 1, 0);
    all_registers(&m, 0x8B);
    b1(&m, 0xC3);
    emit_aim(&m, (u32)k, emit_here(&m));
    alu_ri(&m, X_ADD, RSP, 8, 1); /* not back */
    rm(&m, 0xC7, 0, ST, ST_OFF(synced), 0, 0);
    b4(&m, 1);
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
    ng_wr32le(j->code + at, code - (at + 4u));
}

/* ---- leaving ---- */

/* Tells ArmCpu what the interpreter must know at e; LEFT is up to date. */
static void sync_state(Make *m, const JitEnd *e)
{
    int k;
    for (k = 0; k < 2 && (e->sync & JS_READY); k++) {
        if (e->ready_for[k]) {
            rm(m, 0x8B, RCX, ST, ST_OFF(end), 1, 0);
            rx(m, 0x8D, RCX, RCX, LEFT, 0, e->ready_for[k], 1, 0);
            rm(m, 0x89, RCX, CPU, (s32)offsetof(ArmCpu, reg_ready) + 8 * e->ready_reg[k], 1, 0);
            if (k == 0 || e->ready_for[k] > e->ready_for[0]) {
                rm(m, 0x89, RCX, CPU, (s32)offsetof(ArmCpu, ready_max), 1, 0);
            }
        }
    }
    rm(m, 0xC7, 0, CPU, (s32)offsetof(ArmCpu, st_pc), 0, 0);
    if (e->sync & JS_STORE) {
        b4(m, (e->pc & ~1u) - ((e->pc & 1u) ? 2u : 4u));
        rm(m, 0x8B, RCX, ST, ST_OFF(end), 1, 0);
        rr(m, 0x03, RCX, LEFT, 1);
        rm(m, 0x89, RCX, CPU, (s32)offsetof(ArmCpu, st_end), 1, 0);
    } else {
        b4(m, 1);
    }
}

/* Leaves at e, `done` cycles after LEFT; link: this very jump may later go
 * straight to the code there. */
void emit_leave(Make *m, const JitEnd *e, int done, int link)
{
    lea(m, LEFT, LEFT, done, 1);
    if (link) {
        u32 at = jmp(m);
        emit_aim(m, at, emit_here(m));
        b1(m, 0x48); /* lea rcx, [rip + at] */
        b1(m, 0x8D);
        b1(m, 0x0D);
        b4(m, at - (emit_here(m) + 4u));
        rm(m, 0x89, RCX, ST, ST_OFF(link), 1, 0);
    }
    if (e->sync) {
        sync_state(m, e);
    }
    mov_ri(m, RAX, e->pc);
    emit_jump(m, e->sync ? m->j->leave_told : m->j->leave);
}

/* Leaves to the address in eax (| 1 for Thumb). */
void emit_leave_to(Make *m, int done)
{
    s32 table = (s32)(offsetof(JitState, jump) + (m->user ? sizeof(JitJump) * JIT_JUMPS : 0u));
    u32 no;
    lea(m, LEFT, LEFT, done, 1);
    mov_rr(m, RCX, RAX);
    shift_ri(m, 5, RCX, 1, 0);
    alu_ri(m, X_AND, RCX, JIT_JUMPS - 1u, 0);
    shift_ri(m, 4, RCX, 4, 0); /* sizeof(JitJump) */
    rx(m, 0x3B, RAX, ST, RCX, 0, table + (s32)offsetof(JitJump, pc), 0, 0);
    no = emit_jump_if(m, CC_NE);
    rx(m, 0xFF, 4, ST, RCX, 0, table + (s32)offsetof(JitJump, code), 0, 0); /* jmp [] */
    emit_aim(m, no, emit_here(m));
    emit_jump(m, m->j->leave);
}

/* ---- memory ---- */

/* The host's address for a line: looks up the line of the address in reg
 * (kept; not rcx or rdx), leaves its host in rcx. */
static void find_line(Make *m, Far *f, const JitDTable *t, int reg, int size)
{
    s32 table = (s32)((const u8 *)t - (const u8 *)m->j);
    mov_rr(m, RCX, reg);
    mov_rr(m, RDX, reg);
    alu_ri(m, X_AND, RCX, 0xFFFFFFF0u | (u32)(size - 1), 0);
    shift_ri(m, 5, RDX, 4, 0);
    alu_ri(m, X_AND, RDX, JIT_DLINES - 1u, 0);
    rx(m, 0x3B, RCX, ST, RDX, 2, table + (s32)offsetof(JitDTable, key), 0, 0);
    far_from(f, emit_jump_if(m, CC_NE));
    rx(m, 0x8B, RCX, ST, RDX, 3, table + (s32)offsetof(JitDTable, host), 1, 0);
}

/* eax = rm shifted as an immediate shift says, without flags. */
static void shifted(Make *m, const JitOp *o, int reg)
{
    if (!o->amt && o->sh == SH_LSR) {
        alu_rr(m, X_XOR, reg, reg);
        return;
    }
    load_g(m, reg, o->rm);
    if (o->amt) {
        static const u8 shifts[4] = { 4, 5, 7, 1 };
        shift_ri(m, shifts[o->sh], reg, o->amt, 0);
    } else if (o->sh == SH_ASR) {
        shift_ri(m, 7, reg, 31, 0);
    } else if (o->sh == SH_ROR) { /* RRX */
        rex(m, 0, 0, 0, ST, 0);   /* bt dword [c], 0 */
        b1(m, 0x0F);
        b1(m, 0xBA);
        mem_operand(m, 4, ST, ST_OFF(c));
        b1(m, 0);
        shift_ri(m, 3, reg, 1, 0);
    }
}

/* eax = the address; returns the register that then has rn +- offset for the
 * write-back, which may be eax. */
static void address(Make *m, const JitOp *o)
{
    if (o->rn == JIT_NO_REG) {
        mov_ri(m, RAX, o->imm);
    } else if (o->post) {
        load_g(m, RAX, o->rn);
    } else if (o->has_imm) {
        s32 off = o->sub ? -(s32)o->imm : (s32)o->imm;
        if (host_reg[o->rn] >= 0) {
            lea(m, RAX, host_reg[o->rn], off, 0);
        } else {
            load_g(m, RAX, o->rn);
            if (off) {
                alu_ri(m, X_ADD, RAX, (u32)off, 0);
            }
        }
    } else if (o->sub) {
        shifted(m, o, RCX);
        load_g(m, RAX, o->rn);
        alu_rr(m, X_SUB, RAX, RCX);
    } else {
        shifted(m, o, RAX);
        rg(m, 0x03, RAX, o->rn);
    }
}

static void write_back(Make *m, const JitOp *o)
{
    if (!o->wback) {
        return;
    }
    if (!o->post) {
        store_g(m, o->rn, RAX);
    } else if (o->has_imm) {
        u32 v = o->sub ? 0u - o->imm : o->imm;
        if (v && host_reg[o->rn] >= 0) {
            alu_ri(m, X_ADD, host_reg[o->rn], v, 0);
        } else if (v) {
            rm(m, 0x81, 0, CPU, cpu_off(o->rn), 0, 0);
            b4(m, v);
        }
    } else {
        shifted(m, o, RDX);
        if (o->sub) {
            rex(m, 0, 0, 0, RDX, 0); /* neg edx */
            b1(m, 0xF7);
            b1(m, 0xD8u | RDX);
        }
        rg(m, 0x03, RDX, o->rn);
        store_g(m, o->rn, RDX);
    }
}

static void load(Make *m, const JitOp *o, Far *f)
{
    int to = o->rd < 15u && host_reg[o->rd] >= 0 ? host_reg[o->rd] : RCX;
    u32 op = o->size == 4 ? 0x8Bu : (o->size == 2 ? 0x1B7u : 0x1B6u) + (o->sgn ? 8u : 0u);
    address(m, o);
    find_line(m, f, &m->j->rd[m->user], RAX, o->size);
    if (o->wback && !o->post) {
        /* rax is both the address and the new base */
        write_back(m, o);
        rx(m, op, to, RCX, RAX, 0, 0, 0, 0);
    } else if (o->wback) {
        lea(m, RCX, RCX, 0, 1);
        rx(m, 0x8D, RAX, RCX, RAX, 0, 0, 1, 0);
        write_back(m, o); /* uses rdx */
        rm(m, op, to, RAX, 0, 0, 0);
    } else {
        rx(m, op, to, RCX, RAX, 0, 0, 0, 0);
    }
    if (o->rd == 15u) {
        mov_rr(m, RAX, to);
        alu_ri(m, X_AND, RAX, ~3u, 0);
    } else {
        store_g(m, o->rd, to);
    }
}

static void stored(Make *m) /* mov byte [stored], 1 */
{
    rm(m, 0xC6, 0, ST, ST_OFF(stored), 0, 0);
    b1(m, 1);
}

static void store(Make *m, const JitOp *o, Far *f)
{
    int from = host_reg[o->rd];
    address(m, o);
    find_line(m, f, &m->j->wr[m->user], RAX, o->size);
    if (from < 0) {
        from = RDX;
        load_g(m, RDX, o->rd);
    }
    if (o->size == 2) {
        b1(m, 0x66);
    }
    rx(m, o->size == 1 ? 0x88 : 0x89, from, RCX, RAX, 0, 0, 0, o->size == 1);
    write_back(m, o);
    stored(m);
}

/* LDM and STM: every line it touches is looked up; the lines have to follow
 * each other in the host's memory too (they do within a page). */
static void block_transfer(Make *m, const JitOp *o, Far *f)
{
    int is_load = o->kind == J_LDM, n = ng_popcount16(o->list), g, k = 0;
    const JitDTable *t = is_load ? &m->j->rd[m->user] : &m->j->wr[m->user];
    s32 last = 4 * (n - 1), off;
    if (host_reg[o->rn] >= 0) {
        lea(m, RAX, host_reg[o->rn], (s32)o->imm, 0);
    } else {
        load_g(m, RAX, o->rn);
        if (o->imm) {
            alu_ri(m, X_ADD, RAX, o->imm, 0);
        }
    }
    if (n > 1) {
        /* the last line first: the first one's host is what stays in rcx */
        for (off = last; off > 0; off = off > 16 ? (off - 1) / 16 * 16 : 0) {
            lea(m, RAX, RAX, off, 0);
            find_line(m, f, t, RAX, 4);
            lea(m, RAX, RAX, -off, 0);
            if (off == last) {
                rm(m, 0x89, RCX, ST, ST_OFF(host_first), 1, 0);
            } else {
                rm(m, 0x3B, RCX, ST, ST_OFF(host_first), 1, 0);
                far_from(f, emit_jump_if(m, CC_NE));
            }
        }
    }
    find_line(m, f, t, RAX, 4);
    if (n > 1) {
        rm(m, 0x3B, RCX, ST, ST_OFF(host_first), 1, 0);
        far_from(f, emit_jump_if(m, CC_NE));
    }
    rr(m, 0x03, RAX, RCX, 1);
    if (is_load && o->step) { /* the base is not in the list then */
        if (host_reg[o->rn] >= 0) {
            alu_ri(m, X_ADD, host_reg[o->rn], (u32)o->step, 0);
        } else {
            rm(m, 0x81, 0, CPU, cpu_off(o->rn), 0, 0);
            b4(m, (u32)o->step);
        }
    }
    for (g = 0; g < 16; g++) {
        int reg = host_reg[g] >= 0 ? host_reg[g] : RCX;
        if (!(o->list & (1u << g))) {
            continue;
        }
        if (is_load) {
            rm(m, 0x8B, reg, RAX, 4 * k++, 0, 0);
            if (g < 15) {
                store_g(m, g, reg);
            }
        } else {
            load_g(m, reg, g);
            rm(m, 0x89, reg, RAX, 4 * k++, 0, 0);
        }
    }
    if (!is_load) {
        if (o->step && host_reg[o->rn] >= 0) {
            alu_ri(m, X_ADD, host_reg[o->rn], (u32)o->step, 0);
        } else if (o->step) {
            rm(m, 0x81, 0, CPU, cpu_off(o->rn), 0, 0);
            b4(m, (u32)o->step);
        }
        stored(m);
    } else if (o->list & 0x8000u) {
        mov_rr(m, RAX, RCX);
        if (o->thumb) {
            alu_ri(m, X_OR, RAX, 1, 0);
        } else {
            alu_ri(m, X_AND, RAX, ~3u, 0);
        }
    }
}

/* ---- data processing ---- */

/* Keeps those of the flags the host has that are looked at later. */
static void keep_flags(Make *m, const JitOp *o, int held)
{
    if (o->live & JF_N) {
        set_flag(m, CC_S, ST_OFF(n));
    }
    if (o->live & JF_Z) {
        set_flag(m, CC_E, ST_OFF(z));
    }
    if (held != HELD_NZ && (o->live & JF_C)) {
        set_flag(m, held == HELD_ADD ? CC_B : CC_AE, ST_OFF(c));
    }
    if (held != HELD_NZ && (o->live & JF_V)) {
        set_flag(m, CC_O, ST_OFF(v));
    }
    m->held = held;
}

static void set_carry(Make *m, u32 v)
{
    rm(m, 0xC6, 0, ST, ST_OFF(c), 0, 0);
    b1(m, v);
}

/* ecx = rm shifted by rs; the carry too if it is wanted. */
static void shift_by_register(Make *m, const JitOp *o, int carry)
{
    u32 none = 0;
    if (host_reg[o->rs] >= 0) { /* movzx ecx, its low byte */
        rex(m, 0, RCX, 0, host_reg[o->rs], 1);
        opcode(m, 0x1B6);
        b1(m, 0xC0u | RCX << 3 | (u32)(host_reg[o->rs] & 7));
    } else {
        rm(m, 0x1B6, RCX, CPU, cpu_off(o->rs), 0, 0);
    }
    load_g(m, RAX, o->rm);
    if (o->sh != SH_ROR) {
        mov_ri(m, RDX, 63);
        alu_rr(m, X_CMP, RCX, RDX);
        rr(m, 0x147, RCX, RDX, 0); /* cmova */
    }
    if (o->sh == SH_ASR) {
        rr(m, 0x63, RAX, RAX, 1); /* movsxd */
    }
    if (carry) {
        rr(m, 0x85, RCX, RCX, 0);
        none = emit_jump_if(m, CC_E);
        if (o->sh == SH_LSR || o->sh == SH_ASR) {
            rx(m, 0x8D, RDX, RAX, RAX, 0, 0, 1, 0);
            shift_rcl(m, o->sh == SH_LSR ? 5 : 7, RDX, 1);
            alu_ri(m, X_AND, RDX, 1, 0);
            rm(m, 0x88, RDX, ST, ST_OFF(c), 0, 0);
        }
    }
    switch (o->sh) {
    case SH_LSL:
        shift_rcl(m, 4, RAX, 1);
        break;
    case SH_LSR:
        shift_rcl(m, 5, RAX, 1);
        break;
    case SH_ASR:
        shift_rcl(m, 7, RAX, 1);
        break;
    default:
        shift_rcl(m, 1, RAX, 0);
        break;
    }
    if (carry) {
        if (o->sh == SH_LSL || o->sh == SH_ROR) {
            rex(m, 1, 0, 0, RAX, 0); /* bt rax, 32 or 31 */
            b1(m, 0x0F);
            b1(m, 0xBA);
            b1(m, 0xE0);
            b1(m, o->sh == SH_LSL ? 32 : 31);
            set_flag(m, CC_B, ST_OFF(c));
        }
        emit_aim(m, none, emit_here(m));
    }
    mov_rr(m, RCX, RAX);
}

/* ecx = rm shifted by an immediate, and the carry that gives. */
static void shift_with_carry(Make *m, const JitOp *o)
{
    static const u8 shifts[4] = { 4, 5, 7, 1 };
    if (o->amt) {
        load_g(m, RCX, o->rm);
        shift_ri(m, shifts[o->sh], RCX, o->amt, 0);
        set_flag(m, CC_B, ST_OFF(c));
        return;
    }
    if (o->sh == SH_ROR) { /* RRX */
        shifted(m, o, RCX);
        set_flag(m, CC_B, ST_OFF(c));
        return;
    }
    load_g(m, RCX, o->rm); /* LSR or ASR by 32 */
    shift_ri(m, 7, RCX, 31, 0);
    mov_rr(m, RDX, RCX);
    alu_ri(m, X_AND, RDX, 1, 0);
    rm(m, 0x88, RDX, ST, ST_OFF(c), 0, 0);
    if (o->sh == SH_LSR) {
        alu_rr(m, X_XOR, RCX, RCX);
    }
}

/* x to, the second operand: an immediate, ecx, or the register rm */
static void alu_second(Make *m, int x, int to, const JitOp *o, int in_ecx, u32 imm)
{
    if (o->has_imm) {
        alu_ri(m, x, to, imm, 0);
    } else if (in_ecx) {
        alu_rr(m, x, to, RCX);
    } else {
        rg(m, (u32)x * 8u + 3u, to, o->rm);
    }
}

static void first_operand(Make *m, int to, const JitOp *o)
{
    if (o->rn == 15u) {
        mov_ri(m, to, o->pc + (o->by_reg ? 12u : 8u));
    } else {
        load_g(m, to, o->rn);
    }
}

static void data_processing(Make *m, const JitOp *o)
{
    int shift = !o->has_imm && (o->by_reg || o->sh || o->amt || o->rm == 15u);
    int carry = (o->live & JF_C) && (o->sets & JF_C) && (o->op < 2u || o->op == 8u || o->op == 9u || o->op >= 12u);
    int to = RAX, x = X_ADD, held = HELD_NZ, writes = o->rd != JIT_NO_REG;
    u32 imm = o->imm;
    if (!o->sets && o->has_imm && writes && o->rd != 15u) { /* constants and copies first */
        if (o->op == 0xDu || o->op == 0xFu) {
            emit_set(m, o->rd, o->op == 0xDu ? imm : ~imm);
            return;
        }
        if (o->rn == 15u && (o->op == 2u || o->op == 4u)) {
            emit_set(m, o->rd, o->op == 4u ? o->pc + 8u + imm : o->pc + 8u - imm);
            return;
        }
        if (o->rn != 15u && host_reg[o->rn] >= 0 && host_reg[o->rd] >= 0 && o->rn != o->rd &&
            (o->op == 2u || o->op == 4u)) {
            lea(m, host_reg[o->rd], host_reg[o->rn], (s32)(o->op == 4u ? imm : 0u - imm), 0);
            return;
        }
    }
    if (shift) {
        if (o->by_reg) {
            shift_by_register(m, o, carry);
        } else if (o->rm == 15u) {
            /* only the plain register and shifts without a carry: see make */
            JitOp r = *o;
            u32 v = o->pc + 8u;
            int c = 0;
            v = alu_shift_imm(r.sh, v, r.amt, 0, &c);
            mov_ri(m, RCX, v);
            if (carry && (o->sh || o->amt)) {
                set_carry(m, (u32)c);
            }
        } else if (carry) {
            shift_with_carry(m, o);
        } else {
            shifted(m, o, RCX);
        }
    } else if (carry) {
        set_carry(m, imm >> 31);
    }
    /* Straight into rd's register where the second operand is not in it. */
    if (writes && o->rd != 15u && host_reg[o->rd] >= 0 && (o->has_imm || shift || o->rm != o->rd || o->rn == o->rd)) {
        to = host_reg[o->rd];
    }
    switch (o->op) {
    case 0x0: /* AND */
    case 0x1: /* EOR */
    case 0xC: /* ORR */
        x = o->op == 0u ? X_AND : o->op == 1u ? X_XOR
                                              : X_OR;
        first_operand(m, to, o);
        alu_second(m, x, to, o, shift, imm);
        break;
    case 0xE: /* BIC */
        if (!o->has_imm) {
            if (!shift) {
                load_g(m, RCX, o->rm);
            }
            rex(m, 0, 0, 0, RCX, 0); /* not ecx */
            b1(m, 0xF7);
            b1(m, 0xD0u | RCX);
            shift = 1;
        }
        first_operand(m, to, o);
        alu_second(m, X_AND, to, o, shift, ~imm);
        break;
    case 0x8: /* TST */
    case 0x9: /* TEQ */
        first_operand(m, RAX, o);
        alu_second(m, o->op == 8u ? X_AND : X_XOR, RAX, o, shift, imm);
        break;
    case 0xD: /* MOV */
    case 0xF: /* MVN */
        if (o->has_imm) {
            mov_ri(m, to, o->op == 0xDu ? imm : ~imm);
        } else {
            if (shift) {
                mov_rr(m, to, RCX);
            } else {
                load_g(m, to, o->rm);
            }
            if (o->op == 0xFu) {
                rex(m, 0, 0, 0, to, 0);
                b1(m, 0xF7);
                b1(m, 0xD0u | (u32)(to & 7));
            }
        }
        if (o->sets) {
            rr(m, 0x85, to, to, 0);
        }
        break;
    case 0x2: /* SUB */
    case 0xA: /* CMP */
        held = HELD_SUB;
        if (o->op == 0xAu && o->rn != 15u && host_reg[o->rn] >= 0) {
            alu_second(m, X_CMP, host_reg[o->rn], o, shift, imm);
            break;
        }
        first_operand(m, to, o);
        alu_second(m, o->op == 2u ? X_SUB : X_CMP, to, o, shift, imm);
        break;
    case 0x4: /* ADD */
    case 0xB: /* CMN */
        held = HELD_ADD;
        first_operand(m, to, o);
        alu_second(m, X_ADD, to, o, shift, imm);
        break;
    case 0x3: /* RSB */
    case 0x7: /* RSC */
        held = HELD_SUB;
        to = RAX;
        if (o->has_imm) {
            mov_ri(m, RAX, imm);
        } else if (shift) {
            mov_rr(m, RAX, RCX);
        } else {
            load_g(m, RAX, o->rm);
        }
        if (o->op == 7u) {
            cmp_flag(m, ST_OFF(c), 1); /* x86's carry: the opposite */
        }
        x = o->op == 3u ? X_SUB : X_SBB;
        if (o->rn == 15u) {
            alu_ri(m, x, RAX, o->pc + (o->by_reg ? 12u : 8u), 0);
        } else {
            rg(m, (u32)x * 8u + 3u, RAX, o->rn);
        }
        break;
    default: /* ADC, SBC */
        held = o->op == 5u ? HELD_ADD : HELD_SUB;
        first_operand(m, to, o);
        cmp_flag(m, ST_OFF(c), 1);
        if (o->op == 5u) {
            b1(m, 0xF5); /* cmc */
        }
        alu_second(m, o->op == 5u ? X_ADC : X_SBB, to, o, shift, imm);
        break;
    }
    if (o->sets) {
        keep_flags(m, o, held);
    }
    if (o->rd == 15u) {
        mov_rr(m, RAX, to);
        if (o->thumb) {
            alu_ri(m, X_OR, RAX, 1, 0);
        } else {
            alu_ri(m, X_AND, RAX, ~3u, 0);
        }
    } else if (writes) {
        store_g(m, o->rd, to);
    }
}

/* Adds the multiplier's early-termination steps beyond the first (0-3) to
 * LEFT: how many bytes of rs matter. */
static void multiplier_steps(Make *m, int rs, int is_signed)
{
    load_g(m, RCX, rs);
    if (is_signed) {
        mov_rr(m, RDX, RCX);
        shift_ri(m, 7, RDX, 31, 0);
        alu_rr(m, X_XOR, RCX, RDX);
    }
    alu_ri(m, X_OR, RCX, 1, 0);
    rr(m, 0x1BD, RCX, RCX, 0); /* bsr */
    shift_ri(m, 5, RCX, 3, 0);
    rr(m, 0x03, LEFT, RCX, 1);
}

static void multiply(Make *m, const JitOp *o)
{
    multiplier_steps(m, o->rs, o->kind == J_MUL || o->sgn);
    load_g(m, RAX, o->rm);
    if (o->kind == J_MUL) {
        rg(m, 0x1AF, RAX, o->rs);
        if (o->ra != JIT_NO_REG) {
            rg(m, 0x03, RAX, o->ra);
        }
        store_g(m, o->rd, RAX);
        if (o->sets) {
            rr(m, 0x85, RAX, RAX, 0);
            keep_flags(m, o, HELD_NZ);
        }
        return;
    }
    rg(m, 0xF7, o->sgn ? 5 : 4, o->rs); /* edx:eax */
    if (o->op) {
        rg(m, 0x03, RAX, o->rd);
        rg(m, 0x13, RDX, o->ra);
    }
    store_g(m, o->rd, RAX);
    store_g(m, o->ra, RDX);
}

/* ---- conditions ---- */

/* Compares so that x86's condition returned holds when the phone's does. */
int emit_test(Make *m, u32 cond)
{
    static const s8 sub[14] = { CC_E, CC_NE, CC_AE, CC_B, CC_S, CC_NS, CC_O, CC_NO, CC_A, CC_BE, CC_GE, CC_L, CC_G, CC_LE };
    static const s8 add[14] = { CC_E, CC_NE, CC_B, CC_AE, CC_S, CC_NS, CC_O, CC_NO, -1, -1, CC_GE, CC_L, CC_G, CC_LE };
    static const u8 flag[8] = { offsetof(JitState, z), offsetof(JitState, z), offsetof(JitState, c), offsetof(JitState, c),
                                offsetof(JitState, n), offsetof(JitState, n), offsetof(JitState, v), offsetof(JitState, v) };
    int cc = m->held == HELD_SUB ? sub[cond] : m->held == HELD_ADD                                         ? add[cond]
                                           : m->held == HELD_NZ && (cond < 2u || cond == 4u || cond == 5u) ? sub[cond]
                                                                                                           : -1;
    if (cc >= 0) {
        return cc;
    }
    m->held = HELD_NONE;
    if (cond < 8u) {
        cmp_flag(m, flag[cond], 0);
        return (cond & 1u) ? CC_E : CC_NE;
    }
    if (cond < 10u) { /* HI: C and not Z */
        rm(m, 0x8A, RAX, ST, ST_OFF(c), 0, 0);
        rm(m, 0x3A, RAX, ST, ST_OFF(z), 0, 0);
        return cond == 8u ? CC_A : CC_BE;
    }
    rm(m, 0x8A, RAX, ST, ST_OFF(n), 0, 0);
    rm(m, 0x32, RAX, ST, ST_OFF(v), 0, 0);
    if (cond >= 12u) {
        rm(m, 0x0A, RAX, ST, ST_OFF(z), 0, 0);
    }
    return (cond & 1u) ? CC_NE : CC_E;
}

/* ---- blocks ---- */

u32 emit_jump_if_late(Make *m, int bound)
{
    alu_ri(m, X_CMP, LEFT, 0u - (u32)bound, 1);
    return emit_jump_if(m, CC_GE);
}

void emit_check_line(Make *m, u32 pc, u32 id, u32 way, Far *f)
{
    u32 set = (pc >> 4) & (ARM_IC_SETS - 1u), hit;
    s32 at = (s32)offsetof(JitState, live) + (s32)(4u * (2u * (ARM_IC_SETS * (u32)m->user + set)));
    rm(m, 0x81, 7, ST, at + (s32)(4u * way), 0, 0);
    b4(m, id);
    hit = emit_here(m);
    b1(m, 0x74); /* je +n */
    b1(m, 0);
    rm(m, 0x81, 7, ST, at + (s32)(4u * (way ^ 1u)), 0, 0);
    b4(m, id);
    far_from(f, emit_jump_if(m, CC_NE));
    m->j->code[hit + 1u] = (u8)(emit_here(m) - (hit + 2u));
}

void emit_add_left(Make *m, int cycles) { lea(m, LEFT, LEFT, cycles, 1); }

void emit_step(Make *m, const JitOp *o, u32 step)
{
    sync_state(m, &o->at);
    mov_ri(m, RAX, step);
    call_to(m, m->j->step);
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
    default: /* J_BX */
    {
        u32 thumb;
        load_g(m, RAX, o->rm);
        b1(m, 0xA8); /* test al, 1 */
        b1(m, 1);
        thumb = emit_jump_if(m, CC_NE);
        alu_ri(m, X_AND, RAX, ~3u, 0);
        emit_aim(m, thumb, emit_here(m));
        break;
    }
    }
}

#endif

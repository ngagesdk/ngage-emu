/* ngage-emu: what the block engine's front half (arm_block.c), which decodes
 * ARM and Thumb code and works out its cycles, and its back halves
 * (arm_jit_x64.c, arm_jit_a64.c, arm_jit_sh4.c), which make machine code from
 * that, share. */
#ifndef NG_ARM_JIT_H
#define NG_ARM_JIT_H

#include "arm920t.h"

/* SH-4: its code can also be made and run in a simulator (tests/sh4sim.c), in a
 * 32-bit program for another processor, which defines NG_JIT_SH4 itself. */
#ifndef NG_JIT_SH4
#if defined(__sh__) && defined(__LITTLE_ENDIAN__) && \
    (defined(__SH4__) || defined(__SH4_SINGLE__) || defined(__SH4_SINGLE_ONLY__) || defined(__SH4_NOFPU__))
#define NG_JIT_SH4 1
#else
#define NG_JIT_SH4 0
#endif
#endif

#if NG_JIT_SH4 || defined(__x86_64__) || defined(_M_X64) || defined(_M_ARM64) || (defined(__aarch64__) && !defined(__AARCH64EB__))
#define NG_JIT 1
#else
#define NG_JIT 0
#endif

#if NG_JIT_SH4       /* a computer with little memory, 32 bits and short jumps */
#define JIT_OPS   24 /* instructions in a block at most */
#define JIT_JUMPS 2048u
typedef s32 JitLeft;
#else
#define JIT_OPS   48
#define JIT_JUMPS 16384u
typedef s64 JitLeft;
#endif
#define JIT_NO_REG 16u

/* An instruction. Machine code does its work with registers and with memory
 * that is known to be in the D-cache; whenever that does not hold it calls
 * the interpreter's handler for the whole instruction (a step) and goes on
 * after it. */
typedef struct JitState JitState;

typedef enum
{
    J_NONE,   /* left to the interpreter: a block ends before it */
    J_ALU,    /* data processing: op as in ARM's bits 24-21 */
    J_MUL,    /* rd = rm * rs (+ ra) */
    J_MULL,   /* ra:rd = rm * rs (+ ra:rd), sgn */
    J_LOAD,   /* rd = [rn +- offset], size, sgn */
    J_STORE,  /* likewise */
    J_LDM,    /* list, first word at rn + imm, then rn += step */
    J_STM,    /* likewise */
    J_BRANCH, /* to imm (| 1 for Thumb); link: what goes into r14, or 0 */
    J_BX,     /* to rm, its bit 0 choosing Thumb */
    J_NEVER   /* its condition never holds */
} JitKind;

enum
{
    JF_N = 1,
    JF_Z = 2,
    JF_C = 4,
    JF_V = 8,
    JF_ALL = 15
};

enum
{
    JS_READY = 1, /* load results pending */
    JS_STORE = 2  /* the instruction before was a store */
};

/* Where code goes on, and what the interpreter must know there (JS_*):
 * the registers whose load result is pending, and for how many more cycles. */
typedef struct JitEnd
{
    u32 pc; /* | 1 for Thumb */
    u8 sync, ready_reg[2], ready_for[2];
} JitEnd;

typedef struct JitOp
{
    u8 kind, cond;
    u8 op, sets;         /* J_ALU: the operation; the flags it sets, */
    u8 live;             /* those of them that are looked at later */
    u8 rd, rn, rm, rs;   /* registers; rs: the shift amount if by_reg */
    u8 ra;               /* the accumulator, or JIT_NO_REG */
    u8 also;             /* a register it waits for without using it, or the same */
    u8 has_imm;          /* the second operand (offset) is imm, not rm */
    u8 by_reg, sh, amt;  /* its shift, as ARM encodes it */
    u8 sub, post, wback; /* the address: rn - offset; rn itself; rn changes */
    u8 size, sgn;
    u8 thumb;
    u8 new_line; /* the first instruction in another I-cache line */
    /* Instructions with one condition, one after the other, share its test:
     * the first and the last of them. */
    u8 opens, closes;
    u8 cut;  /* closes: once it has run, the block is left (see arm_block.c) */
    u8 part; /* once its handler has run, the block is left */
    u16 list;
    u32 pc, insn;
    u32 imm, link;
    u32 line; /* new_line: the line's ID */
    int step; /* J_LDM, J_STM */
    /* Cycles: what it takes with every access a cache hit (less what depends
     * on a multiplier), interlocks included. */
    int cycles;
    int early; /* closes: the wait of the next instruction, if this one ran */
    int bound; /* at most, from its start to the last instruction's */
    ArmHandler fn;
    JitEnd at;  /* its own start */
    JitEnd out; /* cut: what comes after it */
} JitOp;

/* A place where compiled code calls the interpreter's handler. */
typedef struct JitStep
{
    ArmHandler fn;
    u32 insn, pc;
    int thumb;
    int bound; /* go on only if more cycles than this are left */
} JitStep;

/* A line of the D-cache as compiled code sees it: key is its virtual
 * address, or JIT_NO_LINE; host + va is the host's address of va. */
#define JIT_DLINES  1024u
#define JIT_NO_LINE 8u

typedef struct JitDTable
{
    u32 key[JIT_DLINES];
    uintptr_t host[JIT_DLINES];
    u32 pages[JIT_DLINES / 64u]; /* for each KB of the table, which pages may have lines in it (page_bit) */
} JitDTable;

#define JIT_NO_PC 2u

typedef struct JitJump
{
    u64 code;
    u32 pc; /* | 1 for Thumb; JIT_NO_PC: none */
    u32 id; /* of the line it starts in */
} JitJump;

/* What compiled code uses besides ArmCpu. The first members are those it
 * reaches with a short offset. */
struct JitState
{
    u8 n, z, c, v; /* the flags, each 0 or 1 */
    u8 stored;     /* it has written to memory */
    u8 pad[3];
    JitLeft left;   /* ArmCpu.cycles less `end`; in a register while it runs */
    u64 end;        /* the cycle to stop at */
    u64 link;       /* where the jump that left it is, to be linked, or 0 */
    u32 next;       /* where it goes on, | 1 for Thumb; */
    u32 synced;     /* or 1: ArmCpu is up to date, next is not used */
    u64 host_first; /* J_LDM: the first line's host */
    ArmCpu *cpu;
    /* The ID of the I-cache line in each set and way, 0 when a fetch from it
     * has to take the full path: for privileged and for user code. */
    u32 live[2][ARM_IC_SETS][2];
    /* The lines of the D-cache that may be read; those that are dirty
     * already and may be written. For privileged and for user code. */
    JitDTable rd[2], wr[2];
    JitJump jump[2][JIT_JUMPS];
    u8 *code; /* the memory for machine code */
    u32 used, size;
    u32 enter, leave, leave_told, leave_synced, step; /* offsets of the common parts */
    JitStep *steps;
    u32 nsteps, max_steps;
};

/* One step, called by compiled code with `left` up to date. Returns 1 when
 * the block cannot go on. */
int arm_jit_step(JitState *j, u32 step);

/* What arm920t.c tells the block engine (arm_block.c). */
void arm_jit_line_filled(ArmCpu *c, u32 set, u32 way);           /* an I-cache line has new contents */
void arm_jit_lines_gone(ArmCpu *c);                              /* lines may have left the I-cache */
void arm_jit_page_gone(ArmCpu *c, int fetch, u32 mva, u32 mask); /* a TLB may no longer hold this */
void arm_jit_page_back(ArmCpu *c, u32 va, int user, u32 mask);   /* the I-TLB translates va's page (again) */
void arm_jit_dline_gone(ArmCpu *c, u32 mva);                     /* a line left the D-cache */
void arm_jit_dline_clean(ArmCpu *c, u32 mva);                    /* it is no longer dirty */
void arm_jit_dlines_gone(ArmCpu *c);                             /* all of them */
void arm_jit_dlines_clean(ArmCpu *c);
void arm_jit_dline_read(ArmCpu *c, u32 va, int user, const u8 *host);  /* a hit: read it directly from now on */
void arm_jit_dline_dirty(ArmCpu *c, u32 va, int user, const u8 *host); /* a store to a dirty line likewise */
/* Runs compiled code from next_pc on, if it can, until `end` or something it
 * leaves to the interpreter. Returns 0 if it ran nothing: the interpreter then
 * runs the next instruction. The caller has checked that cycles < end and that
 * no interrupt is due. */
int arm_jit_run(ArmCpu *c, u64 end);

/* ---- the back half ---- */

#define JIT_TOO_LONG 1u

/* Makes the common parts. */
void arm_jit_begin(JitState *j);
/* Makes a block; returns the offset of its code, 0 if there is no room, or
 * JIT_TOO_LONG if the host's jumps do not reach far enough for so many
 * instructions (one alone is never too long).
 * ways[0]: where the first line is now (0 or 1), to look there first. */
u32 arm_jit_make(JitState *j, const JitOp *ops, int n, const JitEnd *end, u32 id, int user, u32 way);
void arm_jit_enter(JitState *j, u32 code);
#if NG_JIT_SH4 && !defined(__sh__)
void sh4_sim_call(const u8 *code, u32 r4, u32 r5);
#endif
/* Lets the jump at `link` go straight to code. */
void arm_jit_link(JitState *j, u64 link, u32 code);

/* ---- memory for code (arm_jit_mem.c) ---- */

u8 *arm_jit_alloc(size_t size); /* NULL: the system allows none */
void arm_jit_release(u8 *code, size_t size);
/* Around writing to it, on systems that do not let it be written and run at
 * the same time; and what processors need before they run new code. */
void arm_jit_writable(int on);
void arm_jit_flush(u8 *code, size_t size);

#endif

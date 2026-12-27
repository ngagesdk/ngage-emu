/* ngage-emu: what the JIT's code makers share: arm_jit_make.c lays a block
 * out, the same for every host; arm_jit_x64.c, arm_jit_a64.c and
 * arm_jit_sh4.c make the instructions. */
#ifndef NG_ARM_JIT_EMIT_H
#define NG_ARM_JIT_EMIT_H

#include "arm_jit.h"

#define MAKE_FAR  (JIT_OPS * 6)
#define MAKE_FROM 12

#define MAKE_LITERALS 64

/* What the host's flags hold of the phone's. */
enum
{
    HELD_NONE,
    HELD_NZ,  /* N and Z */
    HELD_ADD, /* all; x86 has two kinds, as its carry is the opposite after */
    HELD_SUB, /* a subtraction */
    HELD_ALL = HELD_ADD
};

/* Code put after the block: what is seldom run. */
typedef struct Far
{
    const JitOp *op;     /* call its handler, then go back to `back`; or, NULL: */
    const JitEnd *end;   /* leave the block to there */
    u32 from[MAKE_FROM]; /* the jumps that lead here */
    int nfrom;
    u32 back;
    int done; /* Make.done where they are */
    int link;
} Far;

typedef struct Make
{
    JitState *j;
    u8 *p;
    int held;
    int done; /* cycles since LEFT, the host register with JitState.left, was right */
    int user;
    Far far[MAKE_FAR];
    int nfar;
    int too_long; /* a jump does not reach its target: SH-4 only, as is the rest */
#if NG_JIT_SH4
    /* Constants that instructions at `at` load, still to be written. */
    struct
    {
        u32 at, v;
    } literal[MAKE_LITERALS];
    int nliterals;
    int held_a, held_b, held_result; /* registers: HELD_SUB's operands; the result */
#endif
} Make;

static inline u32 emit_here(const Make *m) { return (u32)(m->p - m->j->code); }

/* A jump to f. */
static inline void far_from(Far *f, u32 at) { f->from[f->nfrom++] = at; }

/* ---- the back half ---- */

/* Jumps are places in the code (offsets); emit_aim fills in where one goes. */
void emit_aim(Make *m, u32 at, u32 target);
void emit_jump(Make *m, u32 target);
u32 emit_jump_if(Make *m, int cc); /* cc: a condition of the host's; cc ^ 1 is its opposite */
/* Compares so that the host's condition returned holds when the phone's does. */
int emit_test(Make *m, u32 cond);
/* The jump is taken if there may not be bound cycles left. */
u32 emit_jump_if_late(Make *m, int bound);
/* Goes on only if the I-cache has the line of pc with this ID; f is where to
 * go if not. way: where to look first. */
void emit_check_line(Make *m, u32 pc, u32 id, u32 way, Far *f);
void emit_add_left(Make *m, int cycles);
void emit_set(Make *m, int g, u32 v); /* the phone's register g */
/* An instruction, with its accesses in the D-cache or else in f. One that
 * writes r15 leaves the address (| 1 for Thumb) for emit_leave_to. */
void emit_op(Make *m, const JitOp *o, Far *f);
/* Its handler; LEFT is up to date. */
void emit_step(Make *m, const JitOp *o, u32 step);
/* Leaves the block at e, `done` cycles after LEFT; link: this very jump may
 * later go straight to the code there. */
void emit_leave(Make *m, const JitEnd *e, int done, int link);
void emit_leave_to(Make *m, int done);

#endif

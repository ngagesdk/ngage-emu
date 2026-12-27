/* ngage-emu: lays out the machine code of a block (arm_jit_emit.h). */
#include "arm_jit_emit.h"

#include <limits.h>
#include <string.h>

#if NG_JIT

/* More than the code of any block takes. */
#define MAKE_ROOM 65536u

static Far *far_part(Make *m, const JitOp *op, const JitEnd *end, int link)
{
    Far *f = &m->far[m->nfar++];
    memset(f, 0, sizeof *f);
    f->op = op;
    f->end = end;
    f->done = m->done;
    f->link = link;
    return f;
}

static int is_memory(const JitOp *o) { return o->kind >= J_LOAD && o->kind <= J_STM; }

/* Whether where it goes is only known when it runs. */
static int goes_far(const JitOp *o)
{
    return o->kind == J_BX || ((o->kind == J_ALU || o->kind == J_LOAD) && o->rd == 15u) ||
           (o->kind == J_LDM && (o->list & 0x8000u));
}

static void far_code(Make *m, const Far *f)
{
    JitState *j = m->j;
    const JitOp *o = f->op;
    JitStep *s = &j->steps[j->nsteps];
    int k;
    for (k = 0; k < f->nfrom; k++) {
        emit_aim(m, f->from[k], emit_here(m));
    }
    if (!o) {
        emit_leave(m, f->end, f->done, f->link);
        return;
    }
    s->fn = o->fn;
    s->insn = o->insn;
    s->pc = o->pc;
    s->thumb = o->thumb;
    s->bound = o->part ? INT_MAX : o->bound;
    emit_add_left(m, f->done);
    emit_step(m, o, j->nsteps++);
    emit_add_left(m, -(f->done + o->cycles));
    emit_jump(m, f->back);
}

/* BL and B. Returns 1 if it is always taken. */
static int branch(Make *m, const JitOp *o, JitEnd *taken)
{
    int cc;
    memset(taken, 0, sizeof *taken);
    taken->pc = o->imm;
    if (o->cond == 14u) {
        if (o->link) {
            emit_set(m, 14, o->link);
        }
        emit_leave(m, taken, m->done + o->cycles, 1);
        return 1;
    }
    cc = emit_test(m, o->cond);
    if (o->link) { /* only then is r14 written */
        u32 no = emit_jump_if(m, cc ^ 1);
        emit_set(m, 14, o->link);
        emit_leave(m, taken, m->done + o->cycles, 1);
        emit_aim(m, no, emit_here(m));
    } else {
        Far *f = far_part(m, NULL, taken, 1);
        f->done += o->cycles;
        far_from(f, emit_jump_if(m, cc));
    }
    m->done++; /* not taken */
    return 0;
}

u32 arm_jit_make(JitState *j, const JitOp *ops, int n, const JitEnd *end, u32 id, int user, u32 way)
{
    Make make, *m = &make;
    JitEnd taken[JIT_OPS];
    Far *f;
    int i, skipped = 0, left = 0;
    u32 start = (j->used + 15u) & ~15u, skip = 0, nsteps = j->nsteps;
    if (start + MAKE_ROOM > j->size || j->nsteps + JIT_OPS > j->max_steps) {
        return 0;
    }
    m->j = j;
    m->p = j->code + start;
    m->held = HELD_NONE;
    m->done = 0;
    m->user = user;
    m->nfar = 0;
    m->too_long = 0;
#if NG_JIT_SH4
    m->nliterals = 0;
#endif
    f = far_part(m, NULL, &ops[0].at, 0);
    far_from(f, emit_jump_if_late(m, ops[0].bound));
    emit_check_line(m, ops[0].pc, id, way, f);
    for (i = 0; i < n && !left; i++) {
        const JitOp *o = &ops[i];
        if (o->new_line) {
            emit_check_line(m, o->pc, o->line, 0, far_part(m, NULL, &o->at, 0));
            m->held = HELD_NONE;
        }
        if (o->kind == J_BRANCH) {
            left = branch(m, o, &taken[i]);
            continue;
        }
        if (o->opens) {
            skip = emit_jump_if(m, emit_test(m, o->cond) ^ 1);
            skipped = m->done; /* the cycles if they do not run: one each */
        }
        if (o->kind != J_NEVER) {
            f = is_memory(o) ? far_part(m, o, NULL, 0) : NULL;
            emit_op(m, o, f);
            if (f) {
                f->back = emit_here(m);
                m->held = HELD_NONE;
            }
        }
        m->done += o->cycles;
        skipped++;
        if (goes_far(o)) {
            emit_leave_to(m, m->done);
            left = !o->closes;
        }
        if (o->closes) {
            if (o->cut) {
                emit_leave(m, &o->out, m->done, 1);
            } else if (!goes_far(o)) {
                emit_add_left(m, m->done + o->early - skipped);
            }
            m->done = skipped;
            emit_aim(m, skip, emit_here(m));
            m->held = HELD_NONE;
        }
    }
    if (!left) {
        emit_leave(m, end, m->done, 1);
    }
    for (i = 0; i < m->nfar; i++) {
        far_code(m, &m->far[i]);
    }
    if (m->too_long) {
        j->nsteps = nsteps;
        return JIT_TOO_LONG;
    }
    j->used = emit_here(m);
    return start;
}

#endif

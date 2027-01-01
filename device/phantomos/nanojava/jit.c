/* Nano-Java's compiler: makes ARMv4 code of the methods that run most.
 *
 * It goes through a method once, instruction by instruction. What Java has on its operand
 * stack is meanwhile only known here as far as possible: a number, a variable or a register.
 * Where the program may go on from somewhere else, all of it is in memory, where the
 * interpreter has it as well. Five variables that are read most stay in registers, but what
 * is written to them also goes to memory at once.
 *
 * So the interpreter can go on at any instruction, and does for all that is rare or needs
 * care: whatever is not resolved yet, exceptions, and the instructions that are not in here.
 * It comes back at the next loop or when a method returns. The time slices are the same as
 * the interpreter's. enter.S has the registers and the ways in and out. */
#include "src/vm/vm.h"

#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#define ROOM   (384 * 1024) /* for the code, bytes */
#define HEAT   150          /* calls and loops before a method is compiled */
#define RETRY  30           /* times out to the interpreter before that is done again */
#define TRIES  4
#define BIG    16000 /* bytes of a method */
#define SLOTS  900   /* of a frame: what one instruction reaches */
#define KEPT   5     /* variables in registers, from FIRST */
#define FIRST  4
#define LV     10
#define FR     9
#define TEMPS  0x500fu /* r0-r3, r12, lr */
#define NEVER  0x7fffffff
#define OBJECT ((int)sizeof(Object))

/* enter.S has these numbers, too */
struct
{
    Slot *limit;
    Frame *last, *frame;
    int budget;
    Thread *t;
} jit;
_Static_assert(offsetof(Frame, m) == 4 && offsetof(Frame, pc) == 8 && offsetof(Frame, locals) == 12 && offsetof(Frame, sp) == 16 && offsetof(Frame, lock) == 20 && sizeof(Frame) == 32, "Frame");
_Static_assert(offsetof(Method, jbody) == 4 && offsetof(Method, jload) == 8 && offsetof(Method, jsize) == 16 && offsetof(Method, arg_slots) == 46 && offsetof(Method, code) == 52, "Method");

int jit_enter(Frame *f, int budget, void *where);
void jit_push(void);
void jit_left(void);
void jit_new(void);
void jit_leave(void);
void jit_yield(void);
void jit_special(void);
void jit_help(void);
void jit_cast(void);

enum
{
    COLD, /* how a method is */
    WARM,
    READY,
    NOT
};

static uint32_t room[ROOM / 4] __attribute__((aligned(4096)));
static int used; /* words */
static int hot = HEAT;

/* --- what the code calls --- */

static jint c_idiv(jint a, jint b) { return b == -1 ? (jint)(0u - (uint32_t)a) : a / b; }
static jint c_irem(jint a, jint b) { return b == -1 ? 0 : a % b; }
static jlong c_ldiv(jlong a, jlong b) { return b == -1 ? (jlong)(0u - (uint64_t)a) : a / b; }
static jlong c_lrem(jlong a, jlong b) { return b == -1 ? 0 : a % b; }
static jlong c_lshl(jlong a, jint n) { return (jlong)((uint64_t)a << (n & 63)); }
static jlong c_lshr(jlong a, jint n) { return a >> (n & 63); }
static jlong c_lushr(jlong a, jint n) { return (jlong)((uint64_t)a >> (n & 63)); }
static jfloat c_fadd(jfloat a, jfloat b) { return a + b; }
static jfloat c_fsub(jfloat a, jfloat b) { return a - b; }
static jfloat c_fmul(jfloat a, jfloat b) { return a * b; }
static jfloat c_fdiv(jfloat a, jfloat b) { return a / b; }
static jfloat c_frem(jfloat a, jfloat b) { return fmodf(a, b); }
static jdouble c_dadd(jdouble a, jdouble b) { return a + b; }
static jdouble c_dsub(jdouble a, jdouble b) { return a - b; }
static jdouble c_dmul(jdouble a, jdouble b) { return a * b; }
static jdouble c_ddiv(jdouble a, jdouble b) { return a / b; }
static jdouble c_drem(jdouble a, jdouble b) { return fmod(a, b); }
static jfloat c_i2f(jint a) { return (jfloat)a; }
static jdouble c_i2d(jint a) { return a; }
static jfloat c_l2f(jlong a) { return (jfloat)a; }
static jdouble c_l2d(jlong a) { return (jdouble)a; }
static jdouble c_f2d(jfloat a) { return a; }
static jfloat c_d2f(jdouble a) { return (jfloat)a; }
static jint c_f2i(jfloat f) { return f != f ? 0 : f >= 2147483647.0f ? INT32_MAX
                                              : f <= -2147483648.0f  ? INT32_MIN
                                                                     : (jint)f; }
static jlong c_f2l(jfloat f) { return f != f ? 0 : f >= 9223372036854775807.0f ? INT64_MAX
                                               : f <= -9223372036854775808.0f  ? INT64_MIN
                                                                               : (jlong)f; }
static jint c_d2i(jdouble d) { return d != d ? 0 : d >= 2147483647.0 ? INT32_MAX
                                               : d <= -2147483648.0  ? INT32_MIN
                                                                     : (jint)d; }
static jlong c_d2l(jdouble d) { return d != d ? 0 : d >= 9223372036854775807.0 ? INT64_MAX
                                                : d <= -9223372036854775808.0  ? INT64_MIN
                                                                               : (jlong)d; }
static jint c_fcmpl(jfloat a, jfloat b) { return a < b ? -1 : a > b ? 1
                                                          : a == b  ? 0
                                                                    : -1; }
static jint c_fcmpg(jfloat a, jfloat b) { return a < b ? -1 : a > b ? 1
                                                          : a == b  ? 0
                                                                    : 1; }
static jint c_dcmpl(jdouble a, jdouble b) { return a < b ? -1 : a > b ? 1
                                                            : a == b  ? 0
                                                                      : -1; }
static jint c_dcmpg(jdouble a, jdouble b) { return a < b ? -1 : a > b ? 1
                                                            : a == b  ? 0
                                                                      : 1; }

static void depth_right(Frame *f) { jit.t->depth = (int)(f - jit.t->frames) + 1; }

static Object *c_new(Class *c)
{
    depth_right(jit.frame);
    return vm_new_object(jit.t, c);
}

static Object *c_newarray(jint n, int type)
{
    depth_right(jit.frame);
    return (Object *)vm_new_prim_array(jit.t, (char)type, n);
}

static Object *c_anewarray(jint n, Class *c)
{
    depth_right(jit.frame);
    return (Object *)vm_new_array(jit.t, class_array_of(c), n);
}

/* 0: done */
static int c_aastore(Object *a, jint i, Object *v)
{
    if (!a || (uint32_t)i >= (uint32_t)ARRAY_LEN(a) || (v && v->cls != a->cls->component && !class_assignable(v->cls, a->cls->component))) {
        return 1;
    }
    ARRAY_DATA(a, Object *)
    [i] = v;
    return 0;
}

Object *jit_cast_slow(Object *o, Class *c);
Object *jit_cast_slow(Object *o, Class *c) { return class_assignable(o->cls, c) ? o : (Object *)1; }
static jint c_instanceof(Object *o, Class *c) { return o && (o->cls == c || class_assignable(o->cls, c)); }

/* 0: done, 1: the thread waits, 2: the interpreter says what is wrong */
static int c_lock(Object *o) { return !o ? 2 : !monitor_enter(jit.t, o); }
static int c_unlock(Object *o) { return !o || !monitor_exit(jit.t, o); }
static int c_lookup(jint key, const uint8_t *p)
{
#define BE(q) ((jint)((uint32_t)(q)[0] << 24 | (uint32_t)(q)[1] << 16 | (uint32_t)(q)[2] << 8 | (q)[3]))
    jint n = BE(p + 4), lo = 0, hi = n - 1;

    while (lo <= hi) {
        jint mid = (lo + hi) >> 1, k = BE(p + 8 + mid * 8);

        if (k == key) {
            return mid;
        }
        if (k < key) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return n;
}

/* A method in C, or one with a lock. 0: done, the code goes on at back. The caller's frame
 * has its instruction. As the interpreter does it. */
int jit_call(Method *m, Slot *args, Frame *f, void *back);
int jit_call(Method *m, Slot *args, Frame *f, void *back)
{
    Thread *t = jit.t;
    Object *lock = NULL;
    int i, r, depth;

    depth_right(f);
    depth = t->depth;
    f->sp = args + m->arg_slots;
    if (m->access & ACC_NATIVE) {
        Slot ret[2];

        if (!m->native) {
            return JIT_SAVED + JIT_LEAVE;
        }
        ret[0].raw = ret[1].raw = 0;
        r = m->native(t, args, ret);
        if (t->exception) {
            t->native_phase = 0;
            return JIT_SAVED + JIT_LEAVE;
        }
        if (r == NATIVE_BLOCK) {
            return JIT_SAVED + (t->depth != depth ? JIT_LEAVE : JIT_YIELD);
        }
        for (i = 0; i < m->ret_slots; i++) {
            *args++ = ret[i];
        }
        if (r == NATIVE_OK) {
            return 0;
        }
        for (i = 0; i < t->tail_nargs; i++) {
            args[i] = t->tail_args[i];
        }
        m = t->tail_method;
        args += t->tail_nargs - m->arg_slots;
        t->tail_nargs = 0;
        f->sp = args + m->arg_slots;
        if (m->access & ACC_NATIVE || !m->code) {
            vm_throw_new(t, "java/lang/InternalError", "native tail call");
            return JIT_SAVED + JIT_LEAVE;
        }
    } else if (!m->code) {
        return JIT_SAVED + JIT_LEAVE;
    }
    if (m->access & ACC_SYNCHRONIZED) {
        lock = m->access & ACC_STATIC ? class_mirror(m->cls) : args[0].ref;
        if (!lock) {
            vm_throw(t, vm.oom);
            return JIT_SAVED + JIT_LEAVE;
        }
        if (!monitor_enter(t, lock)) {
            return JIT_SAVED + JIT_YIELD;
        }
    }
    f->sp = args;
    if (!interp_push_frame(t, m, args)) {
        f->sp = args + m->arg_slots;
        if (lock) {
            monitor_exit(t, lock);
        }
        return JIT_SAVED + JIT_LEAVE;
    }
    f = &t->frames[t->depth - 1];
    f->lock = lock;
    f->jret = back;
    return JIT_SAVED + JIT_NEW;
}

/* --- making code --- */

typedef struct Value
{
    uint8_t kind; /* IN_MEMORY... */
    uint8_t reg;
    uint8_t home;  /* its place in memory is right, too */
    uint8_t sound; /* an object, not null */
    int16_t from;  /* the variable it was read from and still is, or -1 */
    int32_t number;
} Value;

enum
{
    IN_MEMORY,
    IN_REGISTER,
    IN_VARIABLE, /* one of those in registers */
    NUMBER
};

typedef struct Stub /* a way out, behind the method's code */
{
    int at;        /* the branch to it */
    int pc, depth; /* of the instruction to go on with */
    int values;    /* where they are in saved, or -1: all in memory */
    uint8_t yield; /* wait, not only leave */
    uint8_t edge;  /* a way back in a switch, which takes time: to pc */
    uint8_t word;  /* not a branch but an address is at at */
} Stub;

typedef struct Patch
{
    int at, pc;
    int word;
} Patch;

typedef struct Literal
{
    int at;
    uint32_t v;
} Literal;

static struct
{
    jmp_buf fail;
    Method *m;
    const uint8_t *code;
    int base, at; /* in room, words */
    int pc, next, depth, top;
    int locals;
    uint32_t pinned;
    int def, def_reg; /* the instruction that made a register, if it was the last one */
    Value *v;         /* the operand stack */
    int16_t *depths;  /* before each instruction; -1: not one that is reached */
    uint8_t *leader;
    int *label;
    int8_t *kept; /* a variable's register or 0 */
    uint32_t sound;
    Stub *stubs;
    int n_stubs, max_stubs;
    Value *saved;
    int n_saved, max_saved;
    Patch *patches;
    int n_patches, max_patches;
    Literal *literals;
    int n_literals, max_literals;
    uint16_t *map;
    void *all[9]; /* to free */
} C;

enum
{
    EQ,
    NE,
    CS,
    CC,
    MI,
    PL,
    VS,
    VC,
    HI,
    LS,
    GE,
    LT,
    GT,
    LE,
    AL
};
enum
{
    AND,
    EOR,
    SUB,
    RSB,
    ADD,
    ADC,
    SBC,
    RSC,
    TST,
    TEQ,
    CMP,
    CMN,
    ORR,
    MOV,
    BIC,
    MVN
};
enum
{
    LSL,
    LSR,
    ASR
};

static void fail(int why) { longjmp(C.fail, why); }

/* One more of something: where it is */
static int more(void **list, int *n, int *max, size_t size)
{
    if (*n == *max) {
        void *p = realloc(*list, size * (size_t)(*max * 2 + 64));

        if (!p) {
            fail(NOT);
        }
        *list = p;
        *max = *max * 2 + 64;
    }
    return (*n)++;
}
#define MORE(what) more((void **)&C.what, &C.n_##what, &C.max_##what, sizeof *C.what)

static void emit(uint32_t op)
{
    if (C.at >= ROOM / 4 - 4) {
        fail(WARM); /* again, with more room */
    }
    room[C.at++] = op;
}

static void made(int reg)
{
    C.def = C.at - 1;
    C.def_reg = reg;
}

/* A number as the ARM has it in an instruction, or -1 */
static int packed(uint32_t v)
{
    int i;

    for (i = 0; i < 16; i++) {
        uint32_t x = i ? v << 2 * i | v >> (32 - 2 * i) : v;

        if (x < 256) {
            return i << 8 | (int)x;
        }
    }
    return -1;
}

#define REGS(op, s, rd, rn, rm) emit(0xe0000000u | (uint32_t)(op) << 21 | (uint32_t)(s) << 20 | (uint32_t)(rn) << 16 | (uint32_t)(rd) << 12 | (uint32_t)(rm))
#define SHIFTED(type, n)        ((uint32_t)(n) << 7 | (uint32_t)(type) << 5)

static void alu(int op, int s, int rd, int rn, uint32_t packed_number)
{
    emit(0xe2000000u | (uint32_t)op << 21 | (uint32_t)s << 20 | (uint32_t)rn << 16 | (uint32_t)rd << 12 | packed_number);
}

static void move(int rd, int rm)
{
    if (rd != rm) {
        REGS(MOV, 0, rd, 0, rm);
    }
}

static void literal(int rd, uint32_t v)
{
    int i = MORE(literals);

    C.literals[i].at = C.at;
    C.literals[i].v = v;
    emit(0xe59f0000u | (uint32_t)rd << 12);
}

static void number(int rd, uint32_t v)
{
    if (packed(v) >= 0) {
        alu(MOV, 0, rd, 0, (uint32_t)packed(v));
    } else if (packed(~v) >= 0) {
        alu(MVN, 0, rd, 0, (uint32_t)packed(~v));
    } else {
        literal(rd, v);
    }
}

static void add_number(int rd, int rn, int32_t v)
{
    if (!v) {
        move(rd, rn);
    } else if (packed((uint32_t)v) >= 0) {
        alu(ADD, 0, rd, rn, (uint32_t)packed((uint32_t)v));
    } else if (packed((uint32_t)-v) >= 0) {
        alu(SUB, 0, rd, rn, (uint32_t)packed((uint32_t)-v));
    } else if (rd != rn) {
        number(rd, (uint32_t)v);
        REGS(ADD, 0, rd, rd, rn);
    } else {
        fail(NOT);
    }
}

/* Moves a register by a fixed number of bits; the ARM's 0 is 32 for two of the three */
static void shift(int rd, int rm, int type, int n)
{
    if (n) {
        REGS(MOV, 0, rd, 0, (uint32_t)rm | SHIFTED(type, n));
    } else {
        move(rd, rm);
    }
}

static void word_load(int rd, int rn, int at) { emit(0xe5900000u | (uint32_t)rn << 16 | (uint32_t)rd << 12 | (uint32_t)at); }
static void word_store(int rd, int rn, int at) { emit(0xe5800000u | (uint32_t)rn << 16 | (uint32_t)rd << 12 | (uint32_t)at); }

static void branch_to(int at, int cond, const void *to)
{
    room[at] = (uint32_t)cond << 28 | 0x0a000000u | ((uint32_t)((const uint32_t *)to - (room + at) - 2) & 0xffffffu);
}

static void branch(int cond, const void *to)
{
    emit(0);
    branch_to(C.at - 1, cond, to);
}

#define CODE(f) ((const void *)(uintptr_t)(f))

static void call(const void *to)
{
    emit(0);
    branch_to(C.at - 1, AL, to);
    room[C.at - 1] |= 1u << 24;
}

/* Writes the numbers that do not fit in instructions; over: the code goes on behind them */
static void literals_out(int over)
{
    int i, k, start = C.at;

    if (!C.n_literals) {
        return;
    }
    if (over) {
        emit(0);
    }
    for (i = 0; i < C.n_literals; i++) {
        Literal *l = &C.literals[i];
        int where = -1;

        if (l->at < 0) {
            continue;
        }
        for (k = i; k < C.n_literals; k++) {
            Literal *o = &C.literals[k];

            if (o->at >= 0 && o->v == l->v && (k == i || where >= 0)) {
                if (where < 0) {
                    where = C.at;
                    emit(l->v);
                }
                room[o->at] |= (uint32_t)(where - o->at - 2) * 4;
                if (where - o->at - 2 > 1023) {
                    fail(NOT);
                }
                if (k != i) {
                    o->at = -1;
                }
            }
        }
    }
    C.n_literals = 0;
    if (over) {
        branch_to(start, AL, room + C.at);
    }
}

static void literals_check(int over, int age)
{
    if (C.n_literals && C.at - C.literals[0].at > age) {
        literals_out(over);
    }
}

/* --- values and registers --- */

static int place(int i) { return (C.locals + i) * 4; }

static uint32_t taken(void)
{
    uint32_t r = C.pinned;
    int i;

    for (i = 0; i < C.top; i++) {
        r |= C.v[i].kind == IN_REGISTER ? 1u << C.v[i].reg : 0;
    }
    return r;
}

static void spill(int reg)
{
    int i;

    for (i = 0; i < C.top; i++) {
        Value *v = &C.v[i];

        if (v->kind == IN_REGISTER && v->reg == reg) {
            if (!v->home) {
                word_store(reg, LV, place(i));
            }
            v->home = 1;
            v->kind = IN_MEMORY;
        }
    }
}

/* A register for this instruction */
static int get(void)
{
    static const uint8_t order[] = { 3, 2, 1, 0, 12, 14 };
    uint32_t no = taken();
    int i;

    for (i = 0; i < 6 && no & 1u << order[i]; i++) {
    }
    if (i == 6) {
        for (i = 0; i < C.top && !(C.v[i].kind == IN_REGISTER && !(C.pinned & 1u << C.v[i].reg)); i++) {
        }
        if (i == C.top) {
            fail(NOT);
        }
        i = C.v[i].reg;
        spill(i);
    } else {
        i = order[i];
    }
    C.pinned |= 1u << i;
    return i;
}

/* The register that has a value, for this instruction. It must not be changed. */
static int use(int i)
{
    Value *v = &C.v[i];
    int r;

    if (v->kind == IN_MEMORY) {
        r = get();
        word_load(r, LV, place(i));
        v->kind = IN_REGISTER;
        v->reg = (uint8_t)r;
        v->home = 1;
    } else if (v->kind == NUMBER) {
        r = get();
        number(r, (uint32_t)v->number);
        v->kind = IN_REGISTER;
        v->reg = (uint8_t)r;
    }
    if (v->kind == IN_REGISTER) {
        C.pinned |= 1u << v->reg;
    }
    return v->reg;
}

/* The instruction needs n values no longer, nor anything else it had */
static void drop(int n)
{
    C.depth -= n;
    C.top = C.depth;
    C.pinned = 0;
}

static Value *push(int kind, int reg)
{
    Value *v = &C.v[C.depth++];

    C.top = C.depth;
    memset(v, 0, sizeof *v);
    v->kind = (uint8_t)kind;
    v->reg = (uint8_t)reg;
    v->from = -1;
    return v;
}

static void push_number(uint32_t n) { push(NUMBER, 0)->number = (int32_t)n; }

/* All values up to n are in memory, as well. Leaves the flags alone. */
static void home(int n)
{
    int i;

    for (i = 0; i < n; i++) {
        Value *v = &C.v[i];

        if (!v->home) {
            if (v->kind == NUMBER) {
                uint32_t was = C.pinned;
                Value keep = *v;
                int r = get();

                number(r, (uint32_t)keep.number);
                word_store(r, LV, place(i));
                C.pinned = was;
            } else {
                word_store(v->reg, LV, place(i));
            }
            v->home = 1;
        }
    }
}

/* What is called changes the registers */
static void forget(void)
{
    int i;

    for (i = 0; i < C.top; i++) {
        if (C.v[i].kind == IN_REGISTER) {
            C.v[i].kind = IN_MEMORY;
        }
    }
}

/* The next instruction can be reached from elsewhere */
static void all_in_memory(void)
{
    int i;

    for (i = 0; i < C.depth; i++) {
        memset(&C.v[i], 0, sizeof *C.v);
        C.v[i].home = 1;
        C.v[i].from = -1;
    }
    C.top = C.depth;
    C.pinned = 0;
    C.sound = 0;
}

/* The last n values as a C function wants them, in r0 and so on; the others go to memory */
static void arguments(int n)
{
    int first = C.top - n, i, k;

    home(first);
    for (i = 0; i < first; i++) {
        if (C.v[i].kind == IN_REGISTER) {
            C.v[i].kind = IN_MEMORY;
        }
    }
    C.pinned = (1u << n) - 1;
    for (i = 0; i < n; i++) {
        Value *v = &C.v[first + i];

        if (v->kind == IN_REGISTER && v->reg == i) {
            continue;
        }
        for (k = 0; k < n; k++) { /* who has it */
            Value *o = &C.v[first + k];

            if (k != i && o->kind == IN_REGISTER && o->reg == i) {
                break;
            }
        }
        if (k < n) {
            int r, x;
            uint32_t no = taken();

            for (r = 0; r < 15 && (no & 1u << r || !(TEMPS & 1u << r)); r++) {
            }
            if (r == 15) {
                fail(NOT);
            }
            move(r, i);
            for (x = 0; x < n; x++) {
                if (C.v[first + x].kind == IN_REGISTER && C.v[first + x].reg == i) {
                    C.v[first + x].reg = (uint8_t)r;
                }
            }
        }
        if (v->kind == NUMBER) {
            number(i, (uint32_t)v->number);
        } else if (v->kind == IN_MEMORY) {
            word_load(i, LV, place(first + i));
            v->home = 1;
        } else {
            move(i, v->reg);
        }
        v->kind = IN_REGISTER;
        v->reg = (uint8_t)i;
    }
}

/* --- ways out --- */

static void way_out(int cond, int yield)
{
    int i, k, same = C.n_stubs - 1;
    Stub *s;

    /* Another one of the same instruction with everything in the same place */
    for (; same >= 0 && C.stubs[same].pc == C.pc && !C.stubs[same].edge; same--) {
        s = &C.stubs[same];
        if (s->depth == C.top && s->yield == yield && s->values >= 0 && !memcmp(C.saved + s->values, C.v, sizeof *C.v * (size_t)C.top)) {
            break;
        }
    }
    k = MORE(stubs);
    s = &C.stubs[k];
    memset(s, 0, sizeof *s);
    s->at = C.at;
    s->pc = C.pc;
    s->depth = C.top;
    s->yield = (uint8_t)yield;
    if (same >= 0 && C.stubs[same].pc == C.pc && !C.stubs[same].edge) {
        s->values = C.stubs[same].values;
    } else {
        s->values = C.n_saved;
        for (i = 0; i < C.top; i++) {
            int n = MORE(saved);

            C.saved[n] = C.v[i];
        }
    }
    emit((uint32_t)cond << 28 | 0x0a000000u);
}

static void leave(int cond) { way_out(cond, 0); }

/* The thread's time is over at a way back to an instruction, with all in memory */
static void time_over(int pc)
{
    int k = MORE(stubs);
    Stub *s = &C.stubs[k];

    memset(s, 0, sizeof *s);
    s->at = C.at;
    s->pc = pc;
    s->depth = C.depths[pc];
    s->values = -1;
    s->yield = 1;
    emit(0x0a000000u | (uint32_t)MI << 28);
}

static void patch(int pc, int word)
{
    int k = MORE(patches);

    C.patches[k].at = C.at;
    C.patches[k].pc = pc;
    C.patches[k].word = word;
}

static void to_label(int cond, int pc)
{
    patch(pc, 0);
    emit((uint32_t)cond << 28 | 0x0a000000u);
}

/* All is in memory */
static void go(int cond, int pc)
{
    int skip;

    if (pc > C.pc) {
        to_label(cond, pc);
        return;
    }
    skip = C.at;
    if (cond != AL) {
        emit(0);
    }
    alu(SUB, 1, 11, 11, 1);
    time_over(pc);
    to_label(AL, pc);
    if (cond != AL) {
        branch_to(skip, cond ^ 1, room + C.at);
    }
}

/* A place in a table of addresses */
static void word_to(int pc)
{
    if (pc > C.pc) {
        patch(pc, 1);
    } else {
        int k = MORE(stubs);
        Stub *s = &C.stubs[k];

        memset(s, 0, sizeof *s);
        s->at = C.at;
        s->pc = pc;
        s->edge = 1;
        s->word = 1;
        s->values = -1;
    }
    emit(0);
}

static void to_stub(const Stub *s)
{
    if (s->word) {
        room[s->at] = (uint32_t)(uintptr_t)(room + C.at);
    } else {
        branch_to(s->at, (int)(room[s->at] >> 28), room + C.at);
    }
}

static void stubs_out(void)
{
    int i, k, r, n;

    for (i = 0; i < C.n_stubs; i++) {
        Stub s = C.stubs[i];

        if (s.at < 0) {
            continue;
        }
        literals_check(0, 700);
        to_stub(&s);
        for (k = i + 1; k < C.n_stubs; k++) { /* the same ones */
            Stub *o = &C.stubs[k];

            if (o->pc == s.pc && o->values == s.values && o->yield == s.yield && o->edge == s.edge && o->depth == s.depth && o->at >= 0) {
                to_stub(o);
                o->at = -1;
            }
            if (s.values >= 0 && o->values > s.values) {
                break;
            }
        }
        if (s.edge) {
            C.pc = s.pc;
            alu(SUB, 1, 11, 11, 1);
            time_over(s.pc);
            to_label(AL, s.pc);
            continue;
        }
        for (r = 0; r < 2 && s.values >= 0; r++) { /* the numbers last, as they need a register */
            for (k = 0; k < s.depth; k++) {
                Value *v = &C.saved[s.values + k];

                if (!v->home && (v->kind == NUMBER) == r) {
                    if (r) {
                        number(0, (uint32_t)v->number);
                    }
                    word_store(r ? 0 : v->reg, LV, place(k));
                }
            }
        }
        n = place(s.depth);
        number(1, (uint32_t)n);
        number(2, (uint32_t)s.pc);
        branch(AL, s.yield ? CODE(jit_yield) : CODE(jit_leave));
    }
}

/* --- instructions --- */

static int u2(const uint8_t *p) { return p[0] << 8 | p[1]; }
static int s2(const uint8_t *p) { return (int16_t)u2(p); }

/* Where the code goes on after something that went to the interpreter or called */
static void entry(int pc) { C.map[pc] = (uint16_t)(C.at - C.base); }

static void load_kept(int n)
{
    int i;

    for (i = 0; i < n; i++) {
        if (C.kept[i]) {
            word_load(C.kept[i], LV, i * 4);
        }
    }
}

static int is_sound(const Value *v) { return v->sound || (v->from >= 0 && v->from < 32 && C.sound & 1u << v->from); }

static void now_sound(Value *v)
{
    if (v->from >= 0 && v->from < 32) {
        C.sound |= 1u << v->from;
    }
    v->sound = 1;
}

/* Out if the object is null; its register */
static int object(int i)
{
    int r = use(i);

    if (!is_sound(&C.v[i])) {
        alu(CMP, 1, 0, r, 0);
        leave(EQ);
        now_sound(&C.v[i]);
    }
    return r;
}

static void variable(int n)
{
    if (C.kept[n]) {
        push(IN_VARIABLE, C.kept[n])->from = (int16_t)n;
    } else {
        int r;

        C.pinned = 0;
        r = get();
        word_load(r, LV, n * 4);
        push(IN_REGISTER, r)->from = (int16_t)n;
    }
}

/* A variable gets another value: those on the stack that are the old one become their own */
static void variable_changes(int n)
{
    int i;

    for (i = 0; i < C.top; i++) {
        Value *v = &C.v[i];

        if (v->from == n) {
            if (is_sound(v)) {
                v->sound = 1;
            }
            v->from = -1;
        }
        if (C.kept[n] && v->kind == IN_VARIABLE && v->reg == C.kept[n]) {
            if (v->home) {
                v->kind = IN_MEMORY;
            } else {
                int r = get(), k;

                move(r, C.kept[n]);
                for (k = i; k < C.top; k++) {
                    if (C.v[k].kind == IN_VARIABLE && C.v[k].reg == C.kept[n]) {
                        C.v[k].kind = IN_REGISTER;
                        C.v[k].reg = (uint8_t)r;
                    }
                }
            }
        }
    }
    if (n < 32) {
        C.sound &= ~(1u << n);
    }
}

static void store(int n)
{
    Value v;
    int r = C.kept[n], sound;

    C.pinned = 0;
    sound = is_sound(&C.v[C.depth - 1]);
    if (!r) {
        r = use(C.depth - 1);
        drop(1);
        C.pinned = 1u << r;
        variable_changes(n);
        word_store(r, LV, n * 4);
    } else {
        v = C.v[C.depth - 1];
        drop(1);
        if (v.kind == IN_REGISTER) {
            C.pinned = 1u << v.reg;
        }
        if (v.kind == IN_VARIABLE && v.reg == r) { /* itself */
            return;
        }
        {
            int was = C.at;

            variable_changes(n);
            C.pinned = 0;
            if (v.kind == NUMBER) {
                number(r, (uint32_t)v.number);
            } else if (v.kind == IN_MEMORY) {
                word_load(r, LV, place(C.depth));
            } else if (v.kind == IN_REGISTER && was == C.at && C.def == C.at - 1 && C.def_reg == v.reg && !(taken() & 1u << v.reg)) {
                room[C.at - 1] = (room[C.at - 1] & ~0xf000u) | (uint32_t)r << 12; /* made there at once */
            } else {
                move(r, v.reg);
            }
        }
        word_store(r, LV, n * 4);
    }
    if (sound && n < 32) {
        C.sound |= 1u << n;
    }
    C.pinned = 0;
}

/* The stack's order changes: value i, before it goes elsewhere */
static Value lift(int i)
{
    Value v;

    if (C.v[i].kind == IN_MEMORY) {
        use(i);
    }
    v = C.v[i];
    v.home = 0;
    return v;
}

static void result(int r)
{
    push(IN_REGISTER, r);
    C.pinned = 0;
}

static void helper(int n, const void *f, int results)
{
    arguments(n);
    call(f);
    drop(n);
    forget();
    if (results) {
        push(IN_REGISTER, 0);
    }
    if (results == 2) {
        push(IN_REGISTER, 1);
    }
}

static void int_alu(int op)
{
    Value *a = &C.v[C.depth - 2], *b = &C.v[C.depth - 1];
    int x, r, k = -1, o = op;

    if (a->kind == NUMBER && b->kind == NUMBER) {
        uint32_t p = (uint32_t)a->number, q = (uint32_t)b->number;

        drop(2);
        push_number(op == ADD ? p + q : op == SUB ? p - q
                                    : op == AND   ? p & q
                                    : op == ORR   ? p | q
                                                  : p ^ q);
        return;
    }
    if (a->kind == NUMBER) {
        k = packed((uint32_t)a->number);
        o = op == SUB ? RSB : op;
        x = C.depth - 1;
        if (k < 0 && op == ADD && packed((uint32_t)-a->number) >= 0) {
            k = packed((uint32_t)-a->number);
            o = SUB;
        } else if (k < 0 && op == AND && packed(~(uint32_t)a->number) >= 0) {
            k = packed(~(uint32_t)a->number);
            o = BIC;
        }
    } else if (b->kind == NUMBER) {
        k = packed((uint32_t)b->number);
        x = C.depth - 2;
        if (k < 0 && (op == ADD || op == SUB) && packed((uint32_t)-b->number) >= 0) {
            k = packed((uint32_t)-b->number);
            o = op == ADD ? SUB : ADD;
        } else if (k < 0 && op == AND && packed(~(uint32_t)b->number) >= 0) {
            k = packed(~(uint32_t)b->number);
            o = BIC;
        }
    }
    if (k >= 0) {
        x = use(x);
        drop(2);
        r = get();
        alu(o, 0, r, x, (uint32_t)k);
    } else {
        int y;

        x = use(C.depth - 2);
        y = use(C.depth - 1);
        drop(2);
        r = get();
        REGS(op, 0, r, x, y);
    }
    made(r);
    result(r);
}

static void int_shift(int type)
{
    Value *b = &C.v[C.depth - 1];
    int a = use(C.depth - 2), r, n;

    if (b->kind == NUMBER) {
        n = b->number & 31;
        drop(2);
        if (!n) { /* the value stays as it is */
            C.depth++;
            C.top = C.depth;
            return;
        }
        r = get();
        shift(r, a, type, n);
    } else {
        int s = use(C.depth - 1);

        n = get();
        alu(AND, 0, n, s, 31);
        drop(2);
        r = get();
        REGS(MOV, 0, r, 0, (uint32_t)a | (uint32_t)n << 8 | (uint32_t)type << 5 | 0x10);
    }
    made(r);
    result(r);
}

/* The number of its highest bit */
static int top_bit(uint32_t v)
{
    int n = 0;

    while (n < 31 && v >> n != 1) {
        n++;
    }
    return n;
}

static int power(uint32_t v) { return v && !(v & (v - 1)) ? top_bit(v) : -1; }

static void int_mul(void)
{
    Value *a = &C.v[C.depth - 2], *b = &C.v[C.depth - 1];
    int n = -1, x, y, r;

    if (a->kind == NUMBER && b->kind != NUMBER) {
        Value v = *a;

        if (b->kind == IN_MEMORY) {
            use(C.depth - 1);
        }
        *a = *b;
        *b = v;
        a->home = b->home = 0;
    }
    if (b->kind == NUMBER) {
        uint32_t v = (uint32_t)b->number;

        n = power(v);
        x = use(C.depth - 2);
        if (n == 0) {
            drop(1);
            return;
        }
        if (n > 0 || (v > 2 && power(v - 1) > 0) || (v > 2 && power(v + 1) > 0)) {
            drop(2);
            r = get();
            if (n > 0) {
                shift(r, x, LSL, n);
            } else if (power(v - 1) > 0) {
                REGS(ADD, 0, r, x, (uint32_t)x | SHIFTED(LSL, power(v - 1)));
            } else {
                REGS(RSB, 0, r, x, (uint32_t)x | SHIFTED(LSL, power(v + 1)));
            }
            made(r);
            result(r);
            return;
        }
    }
    x = use(C.depth - 2);
    y = use(C.depth - 1);
    r = get();
    emit(0xe0000090u | (uint32_t)r << 16 | (uint32_t)y << 8 | (uint32_t)x);
    drop(2);
    result(r);
}

static void int_div(int rest)
{
    Value *b = &C.v[C.depth - 1];
    int32_t d = b->kind == NUMBER ? b->number : 0;
    int a, r, t, n;

    if (b->kind == NUMBER && d > 0) {
        a = use(C.depth - 2);
        n = power((uint32_t)d);
        if (!n) {
            drop(1);
            if (rest) {
                drop(1);
                push_number(0);
            }
            return;
        }
        t = get();
        if (n > 0) {
            shift(t, a, ASR, 31);
            REGS(ADD, 0, t, a, (uint32_t)t | SHIFTED(LSR, 32 - n));
            shift(t, t, ASR, n);
        } else {
            /* times 2^(32 + s) / d, rounded up [Granlund and Montgomery 1994] */
            int s = top_bit((uint32_t)d), k = get(), lo = get();
            uint64_t q = ((1ull << (32 + s)) + (uint32_t)d - 1) / (uint32_t)d;

            /* q has 33 bits at most, as 2^s < d: the 32 that are left are a negative number */
            number(k, (uint32_t)q);
            emit(0xe0c00090u | (uint32_t)t << 16 | (uint32_t)lo << 12 | (uint32_t)k << 8 | (uint32_t)a);
            if ((int32_t)(uint32_t)q < 0) {
                REGS(ADD, 0, t, t, a);
            }
            shift(t, t, ASR, s);
            REGS(ADD, 0, t, t, (uint32_t)a | SHIFTED(LSR, 31));
            if (rest) {
                number(k, (uint32_t)d);
                emit(0xe0000090u | (uint32_t)lo << 16 | (uint32_t)k << 8 | (uint32_t)t);
                move(t, lo);
            }
            n = 0;
        }
        drop(2);
        C.pinned = 1u << t | 1u << a;
        if (rest) {
            r = get();
            REGS(SUB, 0, r, a, (uint32_t)t | SHIFTED(LSL, n));
            t = r;
        }
        made(t);
        C.def = rest ? C.def : -1;
        result(t);
        return;
    }
    if (b->kind == NUMBER && !d) {
        leave(AL);
    } else if (b->kind != NUMBER) {
        alu(CMP, 1, 0, use(C.depth - 1), 0);
        leave(EQ);
    }
    helper(2, rest ? CODE(c_irem) : CODE(c_idiv), 1);
}

static void narrow(int type, int n)
{
    int a = use(C.depth - 1), r;

    drop(1);
    r = get();
    shift(r, a, LSL, n);
    shift(r, r, type, n);
    made(r);
    result(r);
}

/* Two halves each: low, high */
static void long_alu(int lo_op, int s, int hi_op)
{
    int al = use(C.depth - 4), ah = use(C.depth - 3), bl = use(C.depth - 2), bh = use(C.depth - 1), l = get(), h = get();

    REGS(lo_op, s, l, al, bl);
    REGS(hi_op, 0, h, ah, bh);
    drop(4);
    push(IN_REGISTER, l);
    result(h);
}

static void long_mul(void)
{
    int al = use(C.depth - 4), ah = use(C.depth - 3), bl = use(C.depth - 2), bh = use(C.depth - 1), l = get(), h = get();

    emit(0xe0800090u | (uint32_t)h << 16 | (uint32_t)l << 12 | (uint32_t)bl << 8 | (uint32_t)al);
    emit(0xe0200090u | (uint32_t)h << 16 | (uint32_t)h << 12 | (uint32_t)bh << 8 | (uint32_t)al);
    emit(0xe0200090u | (uint32_t)h << 16 | (uint32_t)h << 12 | (uint32_t)bl << 8 | (uint32_t)ah);
    drop(4);
    push(IN_REGISTER, l);
    result(h);
}

static void long_shift(int type)
{
    Value *b = &C.v[C.depth - 1];
    int n, al, ah, l, h;

    if (b->kind != NUMBER) {
        helper(3, type == LSL ? CODE(c_lshl) : type == LSR ? CODE(c_lushr)
                                                           : CODE(c_lshr),
               2);
        return;
    }
    n = b->number & 63;
    if (!n) {
        drop(1);
        return;
    }
    al = use(C.depth - 3);
    ah = use(C.depth - 2);
    l = get();
    h = get();
    if (type == LSL) {
        if (n < 32) {
            shift(h, ah, LSL, n);
            REGS(ORR, 0, h, h, (uint32_t)al | SHIFTED(LSR, 32 - n));
            shift(l, al, LSL, n);
        } else {
            shift(h, al, LSL, n - 32);
            number(l, 0);
        }
    } else if (n < 32) {
        shift(l, al, LSR, n);
        REGS(ORR, 0, l, l, (uint32_t)ah | SHIFTED(LSL, 32 - n));
        shift(h, ah, type, n);
    } else {
        shift(l, ah, type, n - 32);
        if (type == ASR) {
            shift(h, ah, ASR, 31);
        } else {
            number(h, 0);
        }
    }
    drop(3);
    push(IN_REGISTER, l);
    result(h);
}

static void long_compare(void)
{
    int al = use(C.depth - 4), ah = use(C.depth - 3), bl = use(C.depth - 2), bh = use(C.depth - 1), r, op = C.code[C.next], skip;

    if (op >= 0x99 && op <= 0x9e && !C.leader[C.next]) { /* with the branch behind it */
        static const uint8_t conds[] = { EQ, NE, LT, GE, LT, GE };
        int pc = C.next, t, swap = op >= 0x9d;

        drop(4);
        C.pinned = 1u << al | 1u << ah | 1u << bl | 1u << bh;
        home(C.depth);
        if (op < 0x9b) {
            REGS(CMP, 1, 0, al, bl);
            emit(0x01500000u | (uint32_t)ah << 16 | (uint32_t)bh); /* cmpeq */
        } else {
            t = get();
            REGS(CMP, 1, 0, swap ? bl : al, swap ? al : bl);
            REGS(SBC, 1, t, swap ? bh : ah, swap ? ah : bh);
        }
        C.pinned = 0;
        C.pc = pc;
        C.next = pc + 3;
        go(conds[op - 0x99], pc + s2(C.code + pc + 1));
        return;
    }
    r = get();
    REGS(CMP, 1, 0, ah, bh);
    emit(0xb3e00000u | (uint32_t)r << 12); /* mvnlt r, #0 */
    emit(0xc3a00001u | (uint32_t)r << 12); /* movgt r, #1 */
    skip = C.at;
    emit(0);
    REGS(CMP, 1, 0, al, bl);
    emit(0x33e00000u | (uint32_t)r << 12); /* mvncc */
    emit(0x83a00001u | (uint32_t)r << 12); /* movhi */
    emit(0x03a00000u | (uint32_t)r << 12); /* moveq */
    branch_to(skip, NE, room + C.at);
    drop(4);
    result(r);
}

/* Loads and stores by size: 'I' four bytes, 'B' and 'S' with a sign, 'C' without one */
static void sized(int load, int type, int r, int rn, int at)
{
    if (type == 'I') {
        if (at > 4095) {
            fail(NOT);
        }
        load ? word_load(r, rn, at) : word_store(r, rn, at);
    } else if (!load && type == 'B') {
        emit(0xe5c00000u | (uint32_t)rn << 16 | (uint32_t)r << 12 | (uint32_t)at);
    } else {
        emit((load ? 0xe1d00090u : 0xe1c00090u) | (uint32_t)rn << 16 | (uint32_t)r << 12 | ((uint32_t)at & 0xf0) << 4 | ((uint32_t)at & 15) |
             (type == 'C' || !load ? 0x20u : type == 'B' ? 0x40u
                                                         : 0x60u));
    }
}

/* An element's address is the register plus *at */
static int element(int a, int i, int size, int type, int *at)
{
    int o = object(a), l = get(), most = type == 'I' ? 4000 : 250;
    Value *v = &C.v[i];

    word_load(l, o, OBJECT);
    *at = (int)ARRAY_DATA_OFFSET;
    if (v->kind == NUMBER && v->number >= 0 && v->number < most && packed((uint32_t)v->number) >= 0 && *at + (v->number << size) < most) {
        alu(CMP, 1, 0, l, (uint32_t)packed((uint32_t)v->number));
        leave(LS);
        *at += v->number << size;
        return o;
    }
    i = use(i);
    REGS(CMP, 1, 0, i, l);
    leave(CS);
    REGS(ADD, 0, l, o, (uint32_t)i | SHIFTED(LSL, size));
    return l;
}

static void array_load(int type, int size)
{
    int at, l = element(C.depth - 2, C.depth - 1, size, type, &at), r, h;

    if (size == 3) {
        r = get();
        h = get();
        word_load(r, l, at);
        word_load(h, l, at + 4);
        drop(2);
        push(IN_REGISTER, r);
        result(h);
        return;
    }
    drop(2);
    r = get();
    sized(1, type, r, l, at);
    made(r);
    result(r);
}

static void array_store(int type, int size)
{
    int n = size == 3 ? 2 : 1, at, v = use(C.depth - n), h = n == 2 ? use(C.depth - 1) : 0, l;
    int is_bool = type == 'B' && !(C.v[C.depth - 1].kind == NUMBER);

    l = element(C.depth - n - 2, C.depth - n - 1, size, type, &at);
    if (is_bool) { /* those keep one bit */
        int a = use(C.depth - 3), t = get();

        word_load(t, a, 0);
        emit(0xe5d00000u | (uint32_t)t << 16 | (uint32_t)t << 12 | (uint32_t)offsetof(Class, elem_type));
        alu(CMP, 1, 0, t, 'Z');
        REGS(MOV, 0, t, 0, v);
        emit(0x02000001u | (uint32_t)t << 16 | (uint32_t)t << 12); /* andeq t, t, #1 */
        v = t;
    }
    sized(0, type, v, l, at);
    if (n == 2) {
        word_store(h, l, at + 4);
    }
    drop(n + 2);
}

static void compare(int cond, int n, int pc)
{
    int i = C.depth - n, a = use(i), b, from = C.v[i].from, k = 0;

    if (n == 2) {
        Value *v = &C.v[C.depth - 1];

        if (v->kind == NUMBER && packed((uint32_t)v->number) >= 0) {
            k = packed((uint32_t)v->number);
            n = 1;
        } else if (v->kind == NUMBER && packed((uint32_t)-v->number) >= 0) {
            k = packed((uint32_t)-v->number);
            n = 3;
        } else {
            b = use(C.depth - 1);
        }
    }
    {
        uint32_t pins = C.pinned;

        C.depth = C.top = i;
        C.pinned = pins;
    }
    home(C.depth);
    if (n == 1) {
        alu(CMP, 1, 0, a, (uint32_t)k);
    } else if (n == 3) {
        alu(CMN, 1, 0, a, (uint32_t)k);
    } else {
        REGS(CMP, 1, 0, a, b);
    }
    C.pinned = 0;
    go(cond, pc);
    if (C.code[C.pc] == 0xc6 && from >= 0 && from < 32) { /* ifnull: it is not, from here on */
        C.sound |= 1u << from;
    }
}

static void table(int n, int (*target)(int i))
{
    int i;

    for (i = 0; i < n; i++) {
        word_to(C.pc + target(i));
    }
}

static const uint8_t *cases;
static int table_target(int i) { return BE(cases + 12 + 4 * i); }
static int lookup_target(int i) { return i == BE(cases + 4) ? BE(cases) : BE(cases + 12 + 8 * i); }

static void switches(int lookup)
{
    int v = use(C.depth - 1), r, n;

    cases = C.code + ((C.pc + 4) & ~3);
    C.depth--;
    C.top = C.depth;
    home(C.depth);
    literals_check(1, 200);
    if (!lookup) {
        int32_t low = BE(cases + 4);

        n = (int)((uint32_t)BE(cases + 8) - (uint32_t)low) + 1;
        r = get();
        if (low == INT32_MIN) {
            fail(NOT);
        }
        add_number(r, v, -low);
        if (packed((uint32_t)n) >= 0) {
            alu(CMP, 1, 0, r, (uint32_t)packed((uint32_t)n));
        } else {
            int k = get();

            number(k, (uint32_t)n);
            REGS(CMP, 1, 0, r, k);
        }
        literals_out(1);                 /* they must not get between the jump and its table */
        emit(0x379ff100u | (uint32_t)r); /* ldrcc pc, [pc, r, lsl #2] */
        patch(0, 0);
        C.n_patches--;
        {
            int at = C.at, pc = C.pc + BE(cases);

            if (pc > C.pc) {
                to_label(AL, pc);
                table(n, table_target);
            } else {
                emit(0);
                table(n, table_target);
                branch_to(at, AL, room + C.at);
                go(AL, pc);
            }
        }
    } else {
        C.depth++;
        C.top = C.depth;
        arguments(1);
        number(1, (uint32_t)(uintptr_t)cases);
        call(CODE(c_lookup));
        drop(1);
        forget();
        literals_out(1);
        emit(0xe79ff100u); /* ldr pc, [pc, r0, lsl #2] */
        emit(0xe1a00000u);
        table(BE(cases + 4) + 1, lookup_target);
    }
    C.pinned = 0;
}

/* The interpreter has to do this instruction */
static int hard(void)
{
    leave(AL);
    return 1;
}

static void helped(int n, const void *f, uint32_t with, int has_with)
{
    arguments(n);
    if (has_with) {
        number(n, with);
    }
    number(2, (uint32_t)C.pc);
    number(3, (uint32_t)place(C.depth));
    literal(12, (uint32_t)(uintptr_t)f);
    call(CODE(jit_help));
    alu(CMP, 1, 0, 0, 0);
    branch(EQ, CODE(jit_left));
    drop(n);
    forget();
    push(IN_REGISTER, 0)->sound = 1;
}

/* How many slots the method or field takes and gives */
static void member(int pc, int *in, int *out)
{
    const CPEntry *cp = C.m->cls->cp, *e = &cp[u2(C.code + pc + 1)];
    int op = C.code[pc];
    const char *desc;

    if (op >= 0xb6) {
        if (e->resolved) {
            *in = e->v.method->arg_slots;
            *out = e->v.method->ret_slots;
            return;
        }
        desc = cp[cp[e->v.ref.b].v.ref.b].v.utf8;
        *in = desc_arg_slots(desc) + (op != 0xb8);
        desc = strchr(desc, ')') + 1;
    } else {
        desc = e->resolved ? e->v.field->desc : cp[cp[e->v.ref.b].v.ref.b].v.utf8;
        *in = 0;
    }
    *out = *desc == 'V' ? 0 : *desc == 'J' || *desc == 'D' ? 2
                                                           : 1;
}

static int fields(int op)
{
    const CPEntry *e = &C.m->cls->cp[u2(C.code + C.pc + 1)];
    Field *f = e->v.field;
    int in, out, r, h = 0, o;

    if (!e->resolved || (op < 0xb4 && f->cls->state != CLS_INITIALIZED)) {
        return hard();
    }
    member(C.pc, &in, &out);
    if (op == 0xb2) {
        o = get();
        literal(o, (uint32_t)(uintptr_t)&f->cls->statics[f->offset]);
        if (out == 2) {
            r = get();
            h = get();
            word_load(r, o, 0);
            word_load(h, o, 4);
            push(IN_REGISTER, r);
            result(h);
        } else {
            word_load(o, o, 0);
            made(o);
            result(o);
        }
    } else if (op == 0xb3) {
        r = use(C.depth - out);
        h = out == 2 ? use(C.depth - 1) : 0;
        o = get();
        literal(o, (uint32_t)(uintptr_t)&f->cls->statics[f->offset]);
        word_store(r, o, 0);
        if (out == 2) {
            word_store(h, o, 4);
        }
        drop(out);
    } else {
        int at = OBJECT + 4 * f->offset;

        if (at > 4000) {
            return hard();
        }
        if (op == 0xb4) {
            o = object(C.depth - 1);
            if (out == 2) {
                r = get();
                h = get();
                word_load(r, o, at);
                word_load(h, o, at + 4);
                drop(1);
                push(IN_REGISTER, r);
                result(h);
            } else {
                drop(1);
                r = get();
                word_load(r, o, at);
                made(r);
                result(r);
            }
        } else {
            r = use(C.depth - out);
            h = out == 2 ? use(C.depth - 1) : 0;
            o = object(C.depth - out - 1);
            word_store(r, o, at);
            if (out == 2) {
                word_store(h, o, at + 4);
            }
            drop(out + 1);
        }
    }
    return 0;
}

static int invoke(int op)
{
    Class *cls = C.m->cls;
    const CPEntry *e = &cls->cp[u2(C.code + C.pc + 1)];
    Method *m = e->v.method, *to = m;
    int in, out, r = 0, i;
    uint32_t pc = (uint32_t)(uintptr_t)(C.code + C.pc);

    member(C.pc, &in, &out);
    if (!e->resolved || (op == 0xb8 && m->cls->state != CLS_INITIALIZED)) {
        return hard();
    }
    if (op == 0xb7 && m->name != S_init && !(m->access & ACC_PRIVATE) && cls->access & ACC_SUPER && cls->super && m->cls != cls && class_is_subclass(cls->super, m->cls)) {
        to = class_find_method(cls->super, m->name, m->desc);
        if (!to) {
            return hard();
        }
    }
    if (op == 0xb6 && m->cls->flags & CF_INTERFACE) {
        op = 0xb9;
    } else if (op == 0xb6 && ((m->access | m->cls->access) & ACC_FINAL || m->access & ACC_PRIVATE)) {
        op = 0xb7;
    }
    if (op == 0xb6 && m->vtable_index > 1000) {
        return hard();
    }
    if (op != 0xb8) {
        r = is_sound(&C.v[C.depth - in]) && op == 0xb7 ? 0 : object(C.depth - in);
    }
    home(C.depth);
    forget();
    if (op == 0xb9) {
        move(0, r);
        literal(1, (uint32_t)(uintptr_t)m);
        literal(2, pc);
        call(CODE(jit_find));
        alu(CMP, 1, 0, 0, 0);
        leave(EQ);
    } else if (op == 0xb6) {
        word_load(0, r, 0);
        word_load(0, 0, (int)offsetof(Class, vtable));
        word_load(0, 0, m->vtable_index * 4);
    } else {
        literal(0, (uint32_t)(uintptr_t)to);
    }
    add_number(1, LV, place(C.depth - in));
    literal(2, pc);
    if (op == 0xb9 || op == 0xb6) {
        emit(0xe1a0e00fu); /* mov lr, pc */
        word_load(15, 0, (int)offsetof(Method, jentry));
    } else {
        call(to->jentry);
    }
    entry(C.next);
    word_load(LV, FR, (int)offsetof(Frame, locals));
    load_kept(C.locals);
    drop(in);
    for (i = 0; i < out; i++) {
        push(IN_MEMORY, 0)->home = 1;
    }
    return 0;
}

/* The method ends */
static int ends(void)
{
    int n = C.m->ret_slots, r = 0, h = 0;

    if (C.m->name == S_clinit) {
        return hard();
    }
    if (C.m->access & ACC_SYNCHRONIZED) {
        home(C.depth);
        forget();
        word_load(0, FR, (int)offsetof(Frame, lock));
        call(CODE(c_unlock));
        alu(CMP, 1, 0, 0, 0);
        leave(NE);
    }
    if (n) {
        r = use(C.depth - n);
        h = n == 2 ? use(C.depth - 1) : 0;
        word_store(r, LV, 0);
    }
    if (n == 2) {
        word_store(h, LV, 4);
    }
    emit(0xe4190000u | 15u << 12 | (uint32_t)sizeof(Frame)); /* ldr pc, [r9], #-32 */
    return 0;
}

static int objects(int op)
{
    const CPEntry *e = &C.m->cls->cp[u2(C.code + C.pc + 1)];
    Class *c = e->v.cls;
    int r;

    if (op != 0xbc && !e->resolved) {
        return hard();
    }
    switch (op) {
    case 0xbb:
        if (c->access & (ACC_ABSTRACT | ACC_INTERFACE) || c->state != CLS_INITIALIZED) {
            return hard();
        }
        helped(0, CODE(c_new), (uint32_t)(uintptr_t)c, 1);
        return 0;
    case 0xbc:
        r = C.code[C.pc + 1];
        if (r < 4 || r > 11) {
            return hard();
        }
        helped(1, CODE(c_newarray), (uint32_t)"ZCFDBSIJ"[r - 4], 1);
        return 0;
    case 0xbd:
        helped(1, CODE(c_anewarray), (uint32_t)(uintptr_t)c, 1);
        return 0;
    case 0xc0:
        home(C.depth);
        arguments(1);
        literal(1, (uint32_t)(uintptr_t)c);
        call(CODE(jit_cast));
        forget();
        alu(CMP, 1, 0, 0, 1);
        leave(EQ);
        {
            int sound = is_sound(&C.v[C.depth - 1]), from = C.v[C.depth - 1].from;
            Value *v;

            drop(1);
            v = push(IN_REGISTER, 0);
            v->sound = (uint8_t)sound;
            v->from = (int16_t)from;
            v->home = 1;
        }
        return 0;
    default:
        arguments(1);
        literal(1, (uint32_t)(uintptr_t)c);
        call(CODE(c_instanceof));
        drop(1);
        forget();
        push(IN_REGISTER, 0);
        return 0;
    }
}

static int constant(int i)
{
    const CPEntry *e = &C.m->cls->cp[i];

    if (e->tag == CONSTANT_String || e->tag == CONSTANT_Class) {
        Object *o = !e->resolved ? NULL : e->tag == CONSTANT_String ? e->v.str
                                                                    : e->v.cls->mirror;

        if (!o) {
            return hard();
        }
        push_number((uint32_t)(uintptr_t)o);
        C.v[C.depth - 1].sound = 1;
    } else {
        push_number(e->v.u);
    }
    return 0;
}

static void increase(int n, int by)
{
    int r = C.kept[n];

    C.pinned = 0;
    variable_changes(n);
    C.pinned = 0;
    if (!r) {
        r = get();
        word_load(r, LV, n * 4);
    }
    if (packed((uint32_t)by) >= 0 || packed((uint32_t)-by) >= 0) {
        add_number(r, r, by);
    } else {
        int k = get();

        number(k, (uint32_t)by);
        REGS(ADD, 0, r, r, k);
    }
    word_store(r, LV, n * 4);
    C.pinned = 0;
}

static const void *const two[][4] = { /* int, long, float and double of these, which need C */
                                      { NULL, NULL, CODE(c_fadd), CODE(c_dadd) },
                                      { NULL, NULL, CODE(c_fsub), CODE(c_dsub) },
                                      { NULL, NULL, CODE(c_fmul), CODE(c_dmul) },
                                      { NULL, CODE(c_ldiv), CODE(c_fdiv), CODE(c_ddiv) },
                                      { NULL, CODE(c_lrem), CODE(c_frem), CODE(c_drem) }
};

/* One instruction. 1: the interpreter does it, and the program goes on behind it */
static int instruction(int op)
{
    const uint8_t *p = C.code + C.pc;
    int n = p[1], r, d = C.depth;
    Value a, b, c, e;

    switch (op) {
    case 0x00:
        break;
    case 0x01:
        push_number(0);
        break;
    case 0x02 ... 0x08:
        push_number((uint32_t)(op - 3));
        break;
    case 0x09:
    case 0x0a:
        push_number((uint32_t)(op - 9));
        push_number(0);
        break;
    case 0x0b ... 0x0d:
        push_number(op == 0x0b ? 0 : op == 0x0c ? 0x3f800000u
                                                : 0x40000000u);
        break;
    case 0x0e:
    case 0x0f:
        push_number(0);
        push_number(op == 0x0e ? 0 : 0x3ff00000u);
        break;
    case 0x10:
        push_number((uint32_t)(int8_t)n);
        break;
    case 0x11:
        push_number((uint32_t)s2(p + 1));
        break;
    case 0x12:
        return constant(n);
    case 0x13:
        return constant(u2(p + 1));
    case 0x14:
        push_number(C.m->cls->cp[u2(p + 1) + 1].v.u);
        push_number(C.m->cls->cp[u2(p + 1)].v.u);
        break;
    case 0x15 ... 0x2d:
        if (op >= 0x1a) {
            n = (op - 0x1a) & 3;
            op = 0x15 + (op - 0x1a) / 4;
        }
        variable(n);
        if (op == 0x16 || op == 0x18) {
            variable(n + 1);
        }
        break;
    case 0x2e:
    case 0x30:
    case 0x32:
        array_load('I', 2);
        break;
    case 0x2f:
    case 0x31:
        array_load('I', 3);
        break;
    case 0x33:
        array_load('B', 0);
        break;
    case 0x34:
        array_load('C', 1);
        break;
    case 0x35:
        array_load('S', 1);
        break;
    case 0x36 ... 0x4e:
        if (op >= 0x3b) {
            n = (op - 0x3b) & 3;
            op = 0x36 + (op - 0x3b) / 4;
        }
        if (op == 0x37 || op == 0x39) {
            store(n + 1);
        }
        store(n);
        break;
    case 0x4f:
    case 0x51:
        array_store('I', 2);
        break;
    case 0x50:
    case 0x52:
        array_store('I', 3);
        break;
    case 0x53:
        home(d);
        arguments(3);
        call(CODE(c_aastore));
        forget();
        alu(CMP, 1, 0, 0, 0);
        leave(NE);
        drop(3);
        break;
    case 0x54:
        array_store('B', 0);
        break;
    case 0x55:
    case 0x56:
        array_store('S', 1);
        break;
    case 0x57:
        drop(1);
        break;
    case 0x58:
        drop(2);
        break;
    case 0x59:
        a = lift(d - 1);
        push(0, 0);
        C.v[d] = a;
        break;
    case 0x5a:
        b = lift(d - 2);
        a = lift(d - 1);
        push(0, 0);
        C.v[d - 2] = a;
        C.v[d - 1] = b;
        C.v[d] = a;
        break;
    case 0x5b:
        c = lift(d - 3);
        b = lift(d - 2);
        a = lift(d - 1);
        push(0, 0);
        C.v[d - 3] = a;
        C.v[d - 2] = c;
        C.v[d - 1] = b;
        C.v[d] = a;
        break;
    case 0x5c:
        b = lift(d - 2);
        a = lift(d - 1);
        push(0, 0);
        push(0, 0);
        C.v[d] = b;
        C.v[d + 1] = a;
        break;
    case 0x5d:
        c = lift(d - 3);
        b = lift(d - 2);
        a = lift(d - 1);
        push(0, 0);
        push(0, 0);
        C.v[d - 3] = b;
        C.v[d - 2] = a;
        C.v[d - 1] = c;
        C.v[d] = b;
        C.v[d + 1] = a;
        break;
    case 0x5e:
        e = lift(d - 4);
        c = lift(d - 3);
        b = lift(d - 2);
        a = lift(d - 1);
        push(0, 0);
        push(0, 0);
        C.v[d - 4] = b;
        C.v[d - 3] = a;
        C.v[d - 2] = e;
        C.v[d - 1] = c;
        C.v[d] = b;
        C.v[d + 1] = a;
        break;
    case 0x5f:
        b = lift(d - 2);
        a = lift(d - 1);
        C.v[d - 2] = a;
        C.v[d - 1] = b;
        break;

    case 0x60:
        int_alu(ADD);
        break;
    case 0x64:
        int_alu(SUB);
        break;
    case 0x7e:
        int_alu(AND);
        break;
    case 0x80:
        int_alu(ORR);
        break;
    case 0x82:
        int_alu(EOR);
        break;
    case 0x68:
        int_mul();
        break;
    case 0x6c:
        int_div(0);
        break;
    case 0x70:
        int_div(1);
        break;
    case 0x74:
        r = use(d - 1);
        drop(1);
        n = get();
        alu(RSB, 0, n, r, 0);
        made(n);
        result(n);
        break;
    case 0x78:
        int_shift(LSL);
        break;
    case 0x7a:
        int_shift(ASR);
        break;
    case 0x7c:
        int_shift(LSR);
        break;
    case 0x61:
        long_alu(ADD, 1, ADC);
        break;
    case 0x65:
        long_alu(SUB, 1, SBC);
        break;
    case 0x69:
        long_mul();
        break;
    case 0x6d:
    case 0x71:
        r = get();
        REGS(ORR, 1, r, use(d - 2), use(d - 1));
        leave(EQ);
        C.pinned = 0;
        helper(4, two[(op - 0x60) / 4][1], 2);
        break;
    case 0x75:
    {
        int l = use(d - 2), h = use(d - 1), x = get(), y = get();

        alu(RSB, 1, x, l, 0);
        alu(RSC, 0, y, h, 0);
        drop(2);
        push(IN_REGISTER, x);
        result(y);
        break;
    }
    case 0x79:
        long_shift(LSL);
        break;
    case 0x7b:
        long_shift(ASR);
        break;
    case 0x7d:
        long_shift(LSR);
        break;
    case 0x7f:
        long_alu(AND, 0, AND);
        break;
    case 0x81:
        long_alu(ORR, 0, ORR);
        break;
    case 0x83:
        long_alu(EOR, 0, EOR);
        break;
    case 0x62:
    case 0x66:
    case 0x6a:
    case 0x6e:
    case 0x72:
        helper(2, two[(op - 0x60) / 4][2], 1);
        break;
    case 0x63:
    case 0x67:
    case 0x6b:
    case 0x6f:
    case 0x73:
        helper(4, two[(op - 0x60) / 4][3], 2);
        break;
    case 0x76:
    case 0x77:
        r = use(d - 1);
        drop(1);
        n = get();
        alu(EOR, 0, n, r, (uint32_t)packed(0x80000000u));
        made(n);
        result(n);
        break;
    case 0x84:
        increase(n, (int8_t)p[2]);
        break;

    case 0x85:
        r = use(d - 1);
        n = get();
        shift(n, r, ASR, 31);
        result(n);
        break;
    case 0x88:
        drop(1);
        break;
    case 0x86:
        helper(1, CODE(c_i2f), 1);
        break;
    case 0x87:
        helper(1, CODE(c_i2d), 2);
        break;
    case 0x89:
        helper(2, CODE(c_l2f), 1);
        break;
    case 0x8a:
        helper(2, CODE(c_l2d), 2);
        break;
    case 0x8b:
        helper(1, CODE(c_f2i), 1);
        break;
    case 0x8c:
        helper(1, CODE(c_f2l), 2);
        break;
    case 0x8d:
        helper(1, CODE(c_f2d), 2);
        break;
    case 0x8e:
        helper(2, CODE(c_d2i), 1);
        break;
    case 0x8f:
        helper(2, CODE(c_d2l), 2);
        break;
    case 0x90:
        helper(2, CODE(c_d2f), 1);
        break;
    case 0x91:
        narrow(ASR, 24);
        break;
    case 0x92:
        narrow(LSR, 16);
        break;
    case 0x93:
        narrow(ASR, 16);
        break;
    case 0x94:
        long_compare();
        break;
    case 0x95:
    case 0x96:
        helper(2, op == 0x95 ? CODE(c_fcmpl) : CODE(c_fcmpg), 1);
        break;
    case 0x97:
    case 0x98:
        helper(4, op == 0x97 ? CODE(c_dcmpl) : CODE(c_dcmpg), 1);
        break;

    case 0x99 ... 0xa6:
    {
        static const uint8_t conds[] = { EQ, NE, LT, GE, GT, LE, EQ, NE, LT, GE, GT, LE, EQ, NE };

        compare(conds[op - 0x99], op < 0x9f ? 1 : 2, C.pc + s2(p + 1));
        break;
    }
    case 0xc6:
    case 0xc7:
        compare(op == 0xc6 ? EQ : NE, 1, C.pc + s2(p + 1));
        break;
    case 0xa7:
        home(d);
        go(AL, C.pc + s2(p + 1));
        break;
    case 0xc8:
        home(d);
        go(AL, C.pc + BE(p + 1));
        break;
    case 0xaa:
        switches(0);
        break;
    case 0xab:
        switches(1);
        break;
    case 0xac ... 0xb1:
        ends();
        break;
    case 0xb2 ... 0xb5:
        return fields(op);
    case 0xb6 ... 0xb9:
        return invoke(op);
    case 0xbb ... 0xbd:
    case 0xc0:
    case 0xc1:
        return objects(op);
    case 0xbe:
        r = object(d - 1);
        drop(1);
        n = get();
        word_load(n, r, OBJECT);
        made(n);
        result(n);
        break;
    case 0xc2:
    case 0xc3:
        home(d);
        arguments(1);
        call(op == 0xc2 ? CODE(c_lock) : CODE(c_unlock));
        forget();
        if (op == 0xc2) {
            alu(CMP, 1, 0, 0, 1);
            way_out(EQ, 1);
            leave(HI);
        } else {
            alu(CMP, 1, 0, 0, 0);
            leave(NE);
        }
        drop(1);
        break;
    case 0xc4:
        n = u2(p + 2);
        switch (p[1]) {
        case 0x15 ... 0x19:
            variable(n);
            if (p[1] == 0x16 || p[1] == 0x18) {
                variable(n + 1);
            }
            break;
        case 0x36 ... 0x3a:
            if (p[1] == 0x37 || p[1] == 0x39) {
                store(n + 1);
            }
            store(n);
            break;
        default:
            increase(n, s2(p + 4));
            break;
        }
        break;
    default: /* athrow, multianewarray */
        return hard();
    }
    return 0;
}

/* --- a method --- */

static const int8_t deltas[] = { /* of the operand stack; 9: see below */
                                 0, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 1, 1, 1, 2, 2, 1, 1, 1, 1, 2, 1, 2, 1, 2, 1, 1, 1, 1, 1, 2, 2,
                                 2, 2, 1, 1, 1, 1, 2, 2, 2, 2, 1, 1, 1, 1, -1, 0, -1, 0, -1, -1, -1, -1, -1, -2, -1, -2, -1, -1, -1, -1, -1, -2,
                                 -2, -2, -2, -1, -1, -1, -1, -2, -2, -2, -2, -1, -1, -1, -1, -3, -4, -3, -4, -3, -3, -3, -3, -1, -2, 1, 1, 1, 2, 2, 2, 0,
                                 -1, -2, -1, -2, -1, -2, -1, -2, -1, -2, -1, -2, -1, -2, -1, -2, -1, -2, -1, -2, 0, 0, 0, 0, -1, -1, -1, -1, -1, -1, -1, -2,
                                 -1, -2, -1, -2, 0, 1, 0, 1, -1, -1, 0, 0, 1, 1, -1, 0, -1, 0, 0, 0, -3, -1, -1, -3, -3, -1, -1, -1, -1, -1, -1, -2,
                                 -2, -2, -2, -2, -2, -2, -2, 0, 9, 9, -1, -1, 0, 0, 0, 0, 0, 0, 9, 9, 9, 9, 9, 9, 9, 9, 9, 1, 0, 0, 0, 0,
                                 0, 0, -1, -1, 9, 9, -1, -1, 0, 9
};
_Static_assert(sizeof deltas == 0xca, "an instruction is missing");

static int length(int pc)
{
    const uint8_t *p = C.code + pc, *q = C.code + ((pc + 4) & ~3);

    switch (*p) {
    case 0x10:
    case 0x12:
    case 0x15 ... 0x19:
    case 0x36 ... 0x3a:
    case 0xbc:
        return 2;
    case 0x11:
    case 0x13:
    case 0x14:
    case 0x84:
    case 0x99 ... 0xa7:
    case 0xb2 ... 0xb8:
    case 0xbb:
    case 0xbd:
    case 0xc0:
    case 0xc1:
    case 0xc6:
    case 0xc7:
        return 3;
    case 0xc4:
        return p[1] == 0x84 ? 6 : 4;
    case 0xc5:
        return 4;
    case 0xb9:
    case 0xc8:
        return 5;
    case 0xaa:
        if (BE(q + 8) < BE(q + 4) || BE(q + 8) - (int64_t)BE(q + 4) > 2000) {
            fail(NOT);
        }
        return (int)(q - p) + 12 + 4 * (BE(q + 8) - BE(q + 4) + 1);
    case 0xab:
        if ((uint32_t)BE(q + 4) > 2000) {
            fail(NOT);
        }
        return (int)(q - p) + 8 + 8 * BE(q + 4);
    default:
        return 1;
    }
}

static int *todo;
static int n_todo;

static void reached(int pc, int depth, int leader)
{
    if (pc < 0 || pc >= (int)C.m->code_len || depth < 0 || depth > C.m->max_stack) {
        fail(NOT);
    }
    C.leader[pc] |= (uint8_t)leader;
    if (C.depths[pc] < 0) {
        C.depths[pc] = (int16_t)depth;
        todo[n_todo++] = pc;
    } else if (C.depths[pc] != depth) {
        fail(NOT);
    }
}

/* Finds how deep the stack is at each instruction, and where branches go to */
static void look(void)
{
    int i, pc, op, d, in, out, len;
    const uint8_t *p, *q;

    n_todo = 0;
    reached(0, 0, 1);
    for (i = 0; i < C.m->n_exc; i++) {
        reached(C.m->exc[i].handler, 1, 1);
    }
    while (n_todo) {
        pc = todo[--n_todo];
        p = C.code + pc;
        q = C.code + ((pc + 4) & ~3);
        op = *p;
        d = C.depths[pc];
        if (op >= (int)sizeof deltas || (op == 0xc4 && p[1] == 0xa9)) {
            fail(NOT);
        }
        len = length(pc);
        if (pc + len > (int)C.m->code_len) {
            fail(NOT);
        }
        if (deltas[op] != 9) {
            d += deltas[op];
        } else if (op >= 0xb2 && op <= 0xb9) {
            member(pc, &in, &out);
            d += op == 0xb2 ? out : op == 0xb3 ? -out
                                : op == 0xb4   ? out - 1
                                : op == 0xb5   ? -out - 1
                                               : out - in;
        } else if (op == 0xc4) {
            d += p[1] < sizeof deltas && deltas[p[1]] != 9 ? deltas[p[1]] : 0;
        } else if (op == 0xc5) {
            d += 1 - p[3];
        } else if (op == 0xba) { /* not an instruction */
            continue;
        } else {
            fail(NOT); /* jsr, ret */
        }
        if ((op >= 0x99 && op <= 0xa7) || op == 0xc6 || op == 0xc7) {
            reached(pc + s2(p + 1), d, 1);
        } else if (op == 0xc8) {
            reached(pc + BE(p + 1), d, 1);
        } else if (op == 0xaa || op == 0xab) {
            in = op == 0xaa ? BE(q + 8) - BE(q + 4) + 1 : BE(q + 4);
            reached(pc + BE(q), d, 1);
            for (i = 0; i < in; i++) {
                reached(pc + (op == 0xaa ? BE(q + 12 + 4 * i) : BE(q + 12 + 8 * i)), d, 1);
            }
        }
        if (op == 0xa7 || op == 0xc8 || (op >= 0xaa && op <= 0xb1) || op == 0xbf) {
            continue;
        }
        reached(pc + len, d, 0);
    }
}

/* The variable that an instruction reads, or -1; *two: also the next one */
static int read_by(int pc, int *both)
{
    const uint8_t *p = C.code + pc;
    int op = *p, n = p[1];

    if (op == 0xc4) {
        op = p[1];
        n = u2(p + 2);
    } else if (op >= 0x1a && op <= 0x2d) {
        n = (op - 0x1a) & 3;
        op = 0x15 + (op - 0x1a) / 4;
    }
    *both = op == 0x16 || op == 0x18;
    return (op >= 0x15 && op <= 0x19) || op == 0x84 ? n : -1;
}

/* Which variables stay in registers: those that are read more often than they have to be
 * loaded again after calls */
static void choose(void)
{
    int pc, i, k, n, both, len = (int)C.m->code_len;
    int *uses = calloc((size_t)C.locals + 2, sizeof *uses), calls = 1;
    uint8_t *loops = calloc((size_t)len + 1, 1);

    C.all[7] = uses;
    C.all[8] = loops;
    if (!uses || !loops) {
        fail(NOT);
    }
    for (pc = 0; pc < len; pc++) {
        int op = C.code[pc], to;

        if (C.depths[pc] < 0 || !((op >= 0x99 && op <= 0xa7) || op == 0xc6 || op == 0xc7)) {
            continue;
        }
        to = pc + s2(C.code + pc + 1);
        for (i = to; i <= pc; i++) {
            loops[i] += loops[i] < 3;
        }
    }
    for (pc = 0; pc < len; pc++) {
        int w = 1 << 3 * loops[pc];

        if (C.depths[pc] < 0) {
            continue;
        }
        if (C.code[pc] >= 0xb6 && C.code[pc] <= 0xb9) {
            calls += w;
        }
        n = read_by(pc, &both);
        if (n >= 0) {
            if (n + both >= C.locals) {
                fail(NOT);
            }
            uses[n] += w;
            uses[n + both] += both * w;
        }
    }
    for (k = 0; k < KEPT; k++) {
        for (n = 0, i = 1; i < C.locals; i++) {
            n = uses[i] > uses[n] ? i : n;
        }
        if (!C.locals || uses[n] <= calls) {
            break;
        }
        C.kept[n] = (int8_t)(FIRST + k);
        uses[n] = 0;
    }
}

static void *some(int which, size_t n, size_t size)
{
    void *p = calloc(n, size);

    if (!p) {
        fail(NOT);
    }
    C.all[which] = p;
    return p;
}

static void compile(void)
{
    int len = (int)C.m->code_len, i, load, body;

    C.code = C.m->code;
    C.locals = C.m->max_locals;
    if (len > BIG || C.locals + C.m->max_stack > SLOTS) {
        fail(NOT);
    }
    C.depths = some(0, (size_t)len + 1, sizeof *C.depths);
    C.leader = some(1, (size_t)len + 1, 1);
    C.label = some(2, (size_t)len + 1, sizeof *C.label);
    C.v = some(3, (size_t)C.m->max_stack + 6, sizeof *C.v);
    C.kept = some(4, (size_t)C.locals + 2, 1);
    todo = some(5, (size_t)len + 1, sizeof *todo);
    memset(C.depths, 0xff, sizeof *C.depths * (size_t)(len + 1));
    look();
    choose();

    C.base = C.at = used;
    if (C.at + len / 2 + 64 > ROOM / 4) {
        fail(WARM);
    }
    C.map = (uint16_t *)(room + C.at);
    memset(C.map, 0, (size_t)(len / 2 + 2) * 4);
    C.at += len / 2 + 2;
    load = C.at;
    load_kept(C.locals);
    emit(0xe1a0f00cu); /* mov pc, r12 */
    body = C.at;
    load_kept(C.m->arg_slots);
    C.def = -1;

    for (C.pc = 0; C.pc < len;) {
        int dead, op = C.code[C.pc], pc = C.pc;

        if (C.depths[pc] < 0) { /* not reached, or inside one that was */
            C.pc++;
            continue;
        }
        if (C.leader[pc]) {
            /* Whoever comes from above has put all in memory already, or does it here */
            C.def = -1;
            C.depth = C.depths[pc];
            all_in_memory();
            C.label[pc] = C.at;
            entry(pc);
        }
        C.next = pc + length(pc);
        C.depth = C.top = C.depths[pc];
        C.pinned = 0;
        if (instruction(op)) {
            C.depth = C.next < len && C.depths[C.next] >= 0 ? C.depths[C.next] : 0;
            all_in_memory();
            C.def = -1;
            literals_check(0, 300);
            entry(C.next < len ? C.next : 0);
            if (C.next >= len) {
                C.map[0] = (uint16_t)(C.label[0] - C.base);
            }
        }
        C.pinned = 0;
        dead = op == 0xa7 || op == 0xc8 || (op >= 0xaa && op <= 0xb1) || op == 0xbf;
        C.pc = C.next;
        if (dead) {
            literals_check(0, 300);
            continue;
        }
        if (C.pc < len && C.leader[C.pc]) {
            home(C.depth);
        }
        if (C.at - C.base > 60000) {
            fail(NOT);
        }
        literals_check(1, 700);
    }
    literals_out(0);
    C.def = -1;
    stubs_out();
    literals_out(0);
    for (i = 0; i < C.n_patches; i++) {
        Patch *p = &C.patches[i];
        uint32_t *to = room + C.label[p->pc];

        if (!C.label[p->pc]) {
            fail(NOT);
        }
        if (p->word) {
            room[p->at] = (uint32_t)(uintptr_t)to;
        } else {
            branch_to(p->at, (int)(room[p->at] >> 28), to);
        }
    }
    if (C.at - C.base > 65000) {
        fail(NOT);
    }
    syscall(0xf0002, room + C.base, room + C.at, 0);
    used = C.at;
    C.m->jmap = C.map;
    C.m->jload = room + load;
    C.m->jbody = room + body;
}

/* Returns how the method is now */
static int try_it(Method *m)
{
    int why, i;

    C.m = m;
    C.n_stubs = C.n_saved = C.n_patches = C.n_literals = 0;
    memset(C.all, 0, sizeof C.all);
    C.sound = 0;
    why = setjmp(C.fail);
    if (!why) {
        compile();
        why = READY;
    }
    for (i = 0; i < 9; i++) {
        free(C.all[i]);
    }
    return why;
}

static void method_cold(Method *m)
{
    m->jbody = CODE(jit_new);
    m->jentry = m->access & (ACC_NATIVE | ACC_SYNCHRONIZED) || !m->code ? CODE(jit_special) : CODE(jit_push);
    m->jsize = (uint32_t)(m->max_locals + m->max_stack) * sizeof(Slot);
    m->jload = NULL;
    m->jmap = NULL;
    m->heat = hot;
    m->jexits = 0;
    m->jstate = WARM;
}

void jit_class(Class *c)
{
    int i;

    for (i = 0; i < c->n_methods; i++) {
        method_cold(&c->methods[i]);
    }
}

static void class_cold(Class *c, void *with)
{
    int i;

    (void)with;
    for (i = 0; i < c->n_methods; i++) {
        if (c->methods[i].jstate == READY) {
            method_cold(&c->methods[i]);
            c->methods[i].jtries = 0;
        }
    }
}

/* No more room: all anew. Nothing of the code runs now, but frames go back to it. */
static void empty(void)
{
    Thread *t;
    int i;

    for (t = vm.threads; t; t = t->next) {
        for (i = 1; i < t->depth; i++) {
            Frame *f = &t->frames[i];

            if (f->jret != CODE(jit_back)) {
                f->jret = CODE(jit_back);
                f->ret_skip = *f[-1].pc == 0xb9 ? 5 : 3;
            }
        }
    }
    class_foreach(class_cold, NULL);
    used = 16;
}

static void make(Method *m)
{
    int how;

    if (!used) {
        const char *s = getenv("NANOJAVA_JIT"); /* for tests: how hot, or off */

        hot = s ? atoi(s) : hot;
        used = 16;
        if (hot < 0 || mprotect(room, sizeof room, PROT_READ | PROT_WRITE | PROT_EXEC)) {
            used = -1;
        }
    }
    if (used < 0) {
        m->heat = NEVER;
        return;
    }
    how = try_it(m);
    if (how == WARM) {
        empty();
        how = try_it(m);
    }
#ifdef JIT_LOG
    fprintf(stderr, "jit: %s %s.%s%s %u bytes, %d words used\n", how == READY ? "made" : "NOT", m->cls->name, m->name, m->desc, m->code_len, used);
#endif
    if (how == READY) {
        m->jstate = READY;
        m->heat = -1;
        m->jexits = 0;
    } else if (m->jstate != READY) {
        m->jstate = NOT;
        m->heat = NEVER;
    }
}

void *jit_hot(Method *m, const uint8_t *pc)
{
    if (m->jstate != READY) {
        if (m->jstate != WARM) {
            m->heat = NEVER;
            return NULL;
        }
        make(m);
        if (m->jstate != READY) {
            return NULL;
        }
    }
    m->heat = -1;
    pc -= (uintptr_t)m->code;
    return m->jmap[(uintptr_t)pc] ? (uint32_t *)m->jmap + m->jmap[(uintptr_t)pc] : NULL;
}

int jit_run(Thread *t, Frame *f, int *budget, void *where)
{
    Method *m;
    int how;

    for (;;) {
        jit.t = t;
        jit.limit = t->stack_limit;
        jit.last = &t->frames[t->max_frames - 1];
        how = jit_enter(f, *budget, where);
        *budget = jit.budget;
        if (how >= JIT_SAVED) {
            how -= JIT_SAVED;
            f = &t->frames[t->depth - 1];
            if (how == JIT_NEW && --*budget < 0) {
                return JIT_YIELD;
            }
        } else {
            f = jit.frame;
            t->depth = (int)(f - t->frames) + 1;
            if (how == JIT_NEW || how == JIT_NEW_YIELD) {
                f->pc = f->m->code;
                f->sp = f->locals + f->m->max_locals;
                if (how == JIT_NEW_YIELD) {
                    return JIT_YIELD;
                }
            } else if (how == JIT_BACK) {
                if (!t->depth) {
                    t->state = TS_TERMINATED;
                    return JIT_YIELD;
                }
                f->pc += f[1].ret_skip;
                f->sp = f[1].locals + f[1].m->ret_slots;
            }
        }
        m = f->m;
        if (how == JIT_YIELD) {
            return how;
        }
        if (how == JIT_LEAVE) {
            /* Something was not known yet when this was compiled */
            if (m->jstate == READY && ++m->jexits == RETRY && m->jtries < TRIES && !t->exception) {
                m->jtries++;
                make(m);
            }
            return how;
        }
        if (how == JIT_NEW ? --m->heat >= 0 : m->heat >= 0) {
            return JIT_LEAVE;
        }
        where = jit_hot(m, f->pc);
        if (!where) {
            return JIT_LEAVE;
        }
    }
}

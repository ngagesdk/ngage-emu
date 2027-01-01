/* Nano-Java's compiler: ARMv4 code for the methods that run most (jit.c). interp.py
 * includes this in vm.h. */
#ifndef NG_JIT_H
#define NG_JIT_H

enum
{
    JIT_LEAVE = 1, /* the interpreter goes on with the top frame */
    JIT_YIELD,     /* the thread has to wait, its time is over, or it has ended */
    JIT_BACK,      /* in jit.c only, as are the rest: a method that the interpreter called ended */
    JIT_NEW,       /* a method was called that has no code */
    JIT_NEW_YIELD,
    JIT_SAVED = 16, /* C did it, so the thread's depth is right: with JIT_LEAVE, _YIELD, _NEW */
};

/* Runs a thread's top frame from where on: JIT_LEAVE, _YIELD or _NEW */
int jit_run(Thread *t, Frame *f, int *budget, void *where);
/* A method is often used: where its code for the instruction is, or NULL */
void *jit_hot(Method *m, const uint8_t *pc);
/* A class is linked */
void jit_class(Class *c);
/* interp.c */
Method *jit_find(Object *o, Method *m, const uint8_t *pc);
/* What a frame has whose caller was interpreted */
void jit_back(void);

#endif

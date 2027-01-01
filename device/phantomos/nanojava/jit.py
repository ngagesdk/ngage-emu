"""Puts the compiler (jit.c) into Nano-Java: jit.py SOURCE, after interp.py. build.sh calls
this."""
import sys

base = sys.argv[1]


def change(path, *changes):
    with open(base + "/" + path, encoding="utf-8", newline="") as f:
        text = f.read().replace("\r", "")
    for old, new in changes:
        if text.count(old) != 1:
            sys.exit("%s: %d times in it: %s" % (path, text.count(old), old))
        text = text.replace(old, new)
    with open(base + "/" + path, "w", encoding="utf-8", newline="") as f:
        f.write(text)


change("src/vm/vm.h",
       # enter.S has the places of these
       ("struct Method {\n", "struct Method {\n    const void *jentry, *jbody, *jload; /* jit.c: where a call goes to, its code, and the way into that */\n"
        "    uint16_t *jmap;\n    uint32_t jsize;\n    int heat;   /* until it is compiled */\n    uint16_t jexits;\n    uint8_t jstate, jtries;\n"),
       ("struct Frame {\n", "struct Frame {\n    const void *jret; /* where the caller's code goes on */\n"),
       ("    uint8_t        ret_skip;  /* bytes to advance the caller's pc on return */\n};", "    uint8_t        ret_skip;  /* bytes to advance the caller's pc on return */\n} __attribute__((aligned(32)));"),
       ("/* vm.c */\n", '#include "jit.h"\n\n/* vm.c */\n'))
change("src/vm/class.c", ("    c->state = CLS_LINKED;\n    return true;\n", "    c->state = CLS_LINKED;\n    jit_class(c);\n    return true;\n"))
change("src/vm/interp.c",
       ("    f->ret_skip = 0;\n", "    f->ret_skip = 0;\n    f->jret = jit_back;\n"),
       ("static Method *icache_lookup(const uint8_t *pc, Class *cls, Method *im)\n{\n", "static Method *icache_lookup(const uint8_t *pc, Class *cls, Method *im);\n"
        "Method *jit_find(Object *o, Method *m, const uint8_t *pc) { return icache_lookup(pc, o->cls, m); }\n\n"
        "static Method *icache_lookup(const uint8_t *pc, Class *cls, Method *im)\n{\n"),
       # a loop
       ("if (off_ <= 0 && --budget < 0) { SAVE_FRAME(); return; }", "if (off_ <= 0) { if (--budget < 0) { SAVE_FRAME(); return; } if (--m->heat < 0) goto compiled; }"),
       # a call
       ("            if (--budget < 0) {\n                SAVE_FRAME();\n                return;\n            }\n",
        "            if (--budget < 0) {\n                SAVE_FRAME();\n                return;\n            }\n            if (--m->heat < 0) goto compiled;\n"),
       # a return
       ("            int skip = f->ret_skip;\n", "            int skip = f->ret_skip;\n            const void *back = f->jret;\n"),
       ("            sp = dst + n;\n            pc += skip;\n", "            sp = dst + n;\n            pc += skip;\n"
        "            if (back != (const void *)jit_back) { where = (void *)back; goto compiled_at; }\n            if (m->heat < 0) goto compiled;\n"),
       ("    exception: {\n", """    compiled:
        where = jit_hot(m, pc);
        if (!where) goto dispatch;
    compiled_at:
        SAVE_FRAME();
        if (jit_run(t, f, &budget, where) == JIT_YIELD) return;
        LOAD_FRAME();
        if (t->exception) goto exception;
        goto dispatch;

    exception: {
"""),
       ("    Class         *cls;\n\n#define NEXT", "    Class         *cls;\n    void          *where;\n\n#define NEXT"))

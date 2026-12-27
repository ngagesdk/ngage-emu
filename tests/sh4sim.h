/* A simulator of the Hitachi SH-4's instructions, as far as the JIT's SH-4 half
 * (src/core/arm_jit_sh4.c) uses them. */
#ifndef NG_SH4SIM_H
#define NG_SH4SIM_H

#include "ng_types.h"

typedef struct Sh4
{
    u32 r[16], pc, pr, mach, macl, t;
    /* Where the program's addresses are in this one: at base[address - from],
     * for size bytes. NULL: they are this program's own. */
    u8 *base;
    u32 from, size;
    u32 stop; /* stops before the instruction at this address */
    u64 count;
    const char *error; /* what it cannot run, or a real one would not */
} Sh4;

/* Runs until pc is `stop`, a jump to itself, or an error; returns 0 then. */
int sh4_sim_run(Sh4 *s);

#endif

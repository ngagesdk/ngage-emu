/* ngbench: what the user-side program and the kernel-side driver share.
 * Plain C so both sides can include it.
 *
 * The program assembles each test's code into a global chunk, makes it
 * visible to instruction fetches (User::IMB_Range) and lists the runs in a
 * job table in the same chunk. The driver, called in supervisor mode,
 * runs every job with interrupts off and reads timer 0 (26 MHz) before and
 * after it. */
#ifndef NGBENCH_SHARED_H
#define NGBENCH_SHARED_H

#define NGBENCH_SLOT_MAGIC 0x544F4C53u /* "SLOT": the request slot in the stub driver */
#define NGBENCH_MAGIC      0x48434E42u /* "BNCH": header of the chunk */

/* timer 0's counter (kernel virtual address of 0x0C120A10), counting
 * down at 26 MHz, and its reload value */
#define NGBENCH_TIMER0_COUNT  0x58120A10u
#define NGBENCH_TIMER0_RELOAD 0x58120A18u
#define NGBENCH_MCU_DPLL      0x58149000u /* 16-bit */

/* The clock control register: 1s written here set bits, 1s written 4 above
 * clear them. Bits 15-19 + 1 divide the CPU's clock for timer 0 and the bus. */
#define NGBENCH_CLOCK     0x58120014u
#define NGBENCH_CLOCK_DIV 0x000F8000u

/* chunk layout */
#define NGBENCH_CHUNK_SIZE 0x80000u
#define NGBENCH_JOBS       0x01000u /* NgBenchJob[NGBENCH_MAX_JOBS] */
#define NGBENCH_MAX_JOBS   2048u
#define NGBENCH_CTX        0x11000u /* NgBenchCtx[NGBENCH_MAX_TESTS] */
#define NGBENCH_MAX_TESTS  256u
#define NGBENCH_MAX_SPEEDS 12u
#define NGBENCH_CODE       0x20000u /* generated code */
#define NGBENCH_CODE_END   0x60000u
#define NGBENCH_BUF        0x60000u /* scratch memory the tests may use */

typedef struct NgBenchHeader
{
    unsigned int magic;
    unsigned int count;   /* jobs */
    unsigned int done;    /* jobs the driver ran */
    unsigned int reload;  /* timer 0 reload */
    unsigned int dpll;    /* MCU DPLL control */
    unsigned int control; /* CP15 control */
    unsigned int cpsr;    /* processor mode the driver ran in */
    unsigned int clock;   /* the clock control register: the CPU's cycles to a tick of timer 0 */
} NgBenchHeader;

typedef struct NgBenchJob
{
    unsigned int code;   /* entry of the generated code */
    unsigned int ctx;    /* its NgBenchCtx */
    unsigned int iters;  /* loop iterations */
    unsigned int t0;     /* timer 0 before */
    unsigned int t1;     /* and after */
    unsigned int dpll;   /* the MCU DPLL's value for this job; 0: leave the clocks */
    unsigned int div;    /* and bits 15-19 of the clock control register */
    unsigned int locked; /* the DPLL as it read when the job began */
} NgBenchJob;

/* Registers in and out of a test; the generated code reads r0-r12 from
 * in[] and iterations from iters, and stores r0-r12 and the CPSR in out[]
 * when it ends. Offsets are fixed in the generated code. */
typedef struct NgBenchCtx
{
    unsigned int in[13];   /* +0 */
    unsigned int iters;    /* +52 */
    unsigned int pad0[2];  /* +56 */
    unsigned int out[13];  /* +64 */
    unsigned int out_cpsr; /* +116 */
    unsigned int pad1[2];
} NgBenchCtx;

/* in the driver image, found by NGBENCH_SLOT_MAGIC and filled in by the program */
typedef struct NgBenchRequest
{
    unsigned int magic;  /* NGBENCH_SLOT_MAGIC */
    unsigned int header; /* the chunk's NgBenchHeader */
    unsigned int first;  /* first job to run */
    unsigned int count;  /* jobs to run */
} NgBenchRequest;

#endif

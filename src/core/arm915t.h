/* ngage-emu: ARM915T processor (ARM9TDMI core, ARMv4T, CP15 MMU).
 *
 * Instruction set: ARMv4T only. Everything that ARMv5 added (CLZ, BLX,
 * LDRD/STRD, PLD, Q-arithmetic, Thumb BLX) takes the Undefined
 * Instruction exception, as on the real chip.
 *
 * Timing: every instruction is charged in core (FCLK) cycles following
 * the ARM9TDMI pipeline: issue cycles, load-use interlocks and branch
 * refill, plus memory cycles from the bus for uncached accesses and page
 * table walks. All numbers live in timing.h with their provenance. */
#ifndef NG_ARM915T_H
#define NG_ARM915T_H

#include "bus.h"
#include "ng_types.h"

#define ARM_MODE_USR 0x10u
#define ARM_MODE_FIQ 0x11u
#define ARM_MODE_IRQ 0x12u
#define ARM_MODE_SVC 0x13u
#define ARM_MODE_ABT 0x17u
#define ARM_MODE_UND 0x1Bu
#define ARM_MODE_SYS 0x1Fu

#define PSR_N 0x80000000u
#define PSR_Z 0x40000000u
#define PSR_C 0x20000000u
#define PSR_V 0x10000000u
#define PSR_I 0x00000080u
#define PSR_F 0x00000040u
#define PSR_T 0x00000020u

/* CP15 c1 control register bits (ARM915T) */
#define CR_M  (1u << 0)  /* MMU enable */
#define CR_A  (1u << 1)  /* alignment fault checking */
#define CR_C  (1u << 2)  /* D-cache */
#define CR_B  (1u << 7)  /* big-endian */
#define CR_S  (1u << 8)  /* system protection */
#define CR_R  (1u << 9)  /* ROM protection */
#define CR_I  (1u << 12) /* I-cache */
#define CR_V  (1u << 13) /* high vectors */
#define CR_RR (1u << 14) /* round-robin cache replacement */

#define ARM_TLB_ENTRIES 64

typedef struct ArmTlbEntry
{
    u32 mva;  /* modified virtual base, aligned to the mapping size */
    u32 mask; /* address bits that select the mapping */
    u32 pa;   /* physical base */
    u8 valid;
    u8 preserve; /* loaded while the lockdown P bit was set */
    u8 domain;
    u8 cb;        /* C and B bits */
    u8 ap[4];     /* access permission per subpage */
    u8 sub_shift; /* subpage index = (mva >> sub_shift) & 3 */
} ArmTlbEntry;

typedef struct ArmTlb
{
    ArmTlbEntry e[ARM_TLB_ENTRIES];
    /* mva and mask of the valid ones, side by side for the look-up; 1 and 0,
     * which no address matches, for the others. */
    u32 mva[ARM_TLB_ENTRIES], mask[ARM_TLB_ENTRIES];
    u32 lockdown; /* c10: base [31:26], victim [25:20], P [0] */
    /* Once a miss has taken the last entry the victim counts cycles (cp15.c,
     * tlb_victim_now): from which cycle. The victim in lockdown is then old. */
    u32 counting;
    u64 count_from;
} ArmTlb;

typedef struct ArmCp15
{
    u32 control;
    u32 ttb;
    u32 dacr;
    u32 dfsr, ifsr, far;
    u32 fcse_pid;
    u32 dcache_lock, icache_lock;
    u32 c15_test;
    ArmTlb itlb, dtlb;
    /* Bit n set: a translation through domain n succeeded since the fast
     * paths last forgot everything over a domain change (cp15.c). Not
     * architectural state. */
    u32 fast_domains;
} ArmCp15;

/* Fast paths (arm915t.c): what one successful translation of a 1 KB
 * virtual page gave, so that later accesses to it skip the TLB search and
 * the bus lookup with the same result and the same cycles. Every mapping
 * and permission granule is at least 1 KB, so the whole page translates
 * alike. An entry holds only while NgBus.gen is unchanged. */
#define ARM_FAST_PAGES 256

typedef struct ArmFastPage
{
    u64 gen; /* NgBus.gen when filled; 0 = empty */
    u32 key; /* virtual page | 1 for user-mode permissions */
    u32 pa;  /* physical page */
    /* host memory for the page, or NULL: use the bus; wr in the table of
     * the writes, rd in the others */
    union
    {
        const u8 *rd;
        u8 *wr;
    } host;
    const NgRegion *region;
    int attr; /* ARM_MEM_CACHED | ARM_MEM_BUFFERED, as the control register allows */
} ArmFastPage;

#define ARM_MEM_CACHED   2 /* the page's C bit, with its cache on */
#define ARM_MEM_BUFFERED 1 /* the page's B bit, with the MMU on */

/* Caches, write buffer and memory timing (arm915t.c, "memory timing").
 * Both caches hold their lines' contents. Code changed in memory runs as it
 * was until its line is invalidated or replaced; data that a DMA channel
 * wrote stays unseen likewise, and memory does not get a store to a dirty
 * line before that line is written back. */
#define ARM_DC_SETS     256 /* 8 KB, 2-way, 16-byte lines [DEV] */
#define ARM_IC_SETS     512 /* 16 KB, 2-way, 16-byte lines [DEV] */
#define ARM_WB_DEPTH    16  /* write buffer entries (a store each) [DEV] */
#define ARM_SDRAM_BANKS 4

typedef struct ArmMem
{
    /* Line MVA | 1 when valid; D-cache: | 2 when dirty. */
    u32 dtag[ARM_DC_SETS][2];
    u32 dpa[ARM_DC_SETS][2];      /* where each line goes when it is written back */
    u8 ddata[2][ARM_DC_SETS][16]; /* the D-cache's lines, by way: see arm_block.c, dline_read */
    u32 itag[ARM_IC_SETS][2];
    u8 idata[ARM_IC_SETS][2][16];                  /* the I-cache's lines, as filled */
    u32 iline;                                     /* MVA of the line the last fetch hit | 1; 0 = none */
    u32 iset, iway;                                /* where it is */
    u8 dvictim[ARM_DC_SETS], ivictim[ARM_IC_SETS]; /* next way to replace */
    int dirty;                                     /* dirty lines in the D-cache */
    int wb_frac;                                   /* the write buffer's drain time, 1/100 cycles left over */
    /* Write buffer: when each entry will have been written, oldest
     * first, and when the newest will. */
    u64 wb_done[ARM_WB_DEPTH];
    int wb_head, wb_count;
    u64 wb_last;
    u64 wb_issue;             /* when the last write left the buffer for memory */
    u32 row[ARM_SDRAM_BANKS]; /* SDRAM row open in each bank | 1; 0 = none */
    u64 io_free;              /* the peripheral bus is free from this cycle */
    u32 tick_fp;              /* CPU cycles per tick of the peripheral bus, x 256 */
} ArmMem;

/* The idle skip (arm915t.c): what the CPU looked like when it last came
 * to ArmCpu.idle_pc. Compared whole with memcmp, so it is filled from a
 * zeroed one and copied with memcpy. */
typedef struct ArmIdleState
{
    u64 effects, gen; /* NgBus.effects, NgBus.gen */
    u64 ready[16];    /* reg_ready[] less the cycle count; 0 = no wait */
    u32 r[16], cpsr, spsr;
    u32 bank_r13[6], bank_r14[6], bank_spsr[6];
    u32 usr_r8_12[5], fiq_r8_12[5];
    u32 last_addr; /* NgBus.last_addr */
    int irq_line, fiq_line, wfi;
    /* Memory timing: the write buffer's and the peripheral bus's work
     * still to do, the open rows, and where in a bus tick the pass began
     * if it used that bus (the caches' tags are left out: see
     * idle_state). */
    u64 wb_left, io_left;
    u32 row[ARM_SDRAM_BANKS];
    u32 io_phase;
} ArmIdleState;

typedef struct ArmIdleMark
{
    int valid; /* set in this arm_run */
    u64 cycles;
    ArmIdleState st;
} ArmIdleMark;

/* Why run() returned */
typedef enum
{
    ARM_STOP_NONE = 0,
    ARM_STOP_BUDGET,      /* cycle budget used up */
    ARM_STOP_BUS_FAULT,   /* strict mode: unmapped physical access */
    ARM_STOP_UNSUPPORTED, /* guest used a feature not yet modelled */
    ARM_STOP_BREAK,       /* debugger breakpoint */
    ARM_STOP_RESET,       /* the phone's software asked for a reset */
    ARM_STOP_POWER_OFF    /* the UEM switched the phone off */
} ArmStop;

#define ARM_MAX_BP 32

/* Faults in the core (fault.h). They stay through a reset. */
enum
{
    ARM_GLITCH_NONE,
    ARM_GLITCH_SKIP,
    ARM_GLITCH_LOAD,
    ARM_GLITCH_CODE
};
#define ARM_NO_PC 1u /* no instruction is there */

typedef struct ArmFault
{
    u32 pc;        /* the glitch's instruction, or ARM_NO_PC */
    u32 count;     /* it happens the count-th time from now; 0: none */
    int what;      /* ARM_GLITCH_* */
    u32 mask;      /* the bit it clears */
    u32 once;      /* the next load loses these bits */
    u32 load_mask; /* every load and fill may lose these, */
    u32 load_rate; /* this often in a million; 0: never */
    u32 rng;
    u64 hits; /* bits lost so far */
} ArmFault;

typedef struct ArmCpu
{
    u32 r[16];
    u32 cpsr;
    u32 spsr; /* SPSR of the current mode */
    /* banked registers: index 0 usr/sys, 1 fiq, 2 irq, 3 svc, 4 abt, 5 und */
    u32 bank_r13[6], bank_r14[6], bank_spsr[6];
    u32 usr_r8_12[5], fiq_r8_12[5];

    u32 pc;       /* address of the instruction being executed */
    u32 next_pc;  /* address of the next instruction */
    int branched; /* current instruction wrote the PC */

    u64 cycles;      /* core (FCLK) cycles since reset */
    int insn_cycles; /* cycles charged to the current instruction */

    /* Load-use interlocks: the cycle at which each register's pending
     * load result becomes available to a consumer. */
    u64 reg_ready[16];
    u64 ready_max; /* the latest of reg_ready[], to skip the check */

    int irq_line, fiq_line; /* level-sensitive inputs from the ASIC */
    int wfi;                /* waiting for interrupt (CP15 c7, c0, 4) */

    int abort; /* set by memory helpers on a data abort */
    ArmStop stop;
    int strict; /* stop on unmapped physical accesses */
    /* [HYP] LDM/STM keep address bit 1 and move each word as two
     * halfwords, as on a 16-bit memory bus that does not drop A1 (the
     * Bluetooth module's processor, see btcpu.c). 0 on the phone's ARM915T. */
    int block_a1;
    int trace;
    u64 trace_from; /* with trace: first cycle to log */

    ArmCp15 cp15;
    NgBus *bus;

    u32 lfsr; /* deterministic pseudo-random source */

    ArmMem mem;
    int io_used; /* a peripheral-bus access since the idle skip last looked */
    /* The last store: its instruction's address and when it ended, for
     * the cycle a load right after a store loses [DEV]. */
    u32 st_pc;
    u64 st_end;
    /* The last MRC p15 likewise: the next one to the same register right
     * after it waits a cycle [DEV]. */
    u32 mrc_pc;
    int mrc_rd;
    u64 mrc_end;
    u32 fetch_next; /* the address after the last fetch without the I-cache */

    ArmFastPage fast_fetch[ARM_FAST_PAGES];
    ArmFastPage fast_read[ARM_FAST_PAGES];
    ArmFastPage fast_write[ARM_FAST_PAGES];

    /* High-level emulation of the UPP's on-chip ROM routines, which cannot
     * be read out of the chip (asic.c). Called before fetching an
     * instruction from the ROM's virtual page; off is pc & 0xFFF. Returns 1
     * when it has emulated the routine and set next_pc to the return. */
    int (*rom_hle)(struct ArmCpu *c, void *ctx, u32 off);
    void *rom_hle_ctx;

    /* One stand-in for a value the emulated phone lacks (machine.c):
     * called before the instruction at fw_hook_pc runs; returns 1 when it
     * has done that instruction's work and set next_pc. */
    u32 fw_hook_pc;
    int (*fw_hook)(struct ArmCpu *c, void *ctx);
    void *fw_hook_ctx;

    /* An onlooker (tasks.c): called before the instruction at watch_pc
     * runs. It changes nothing, and the run is the same with it, cycle for
     * cycle. NULL: none. */
    u32 watch_pc;
    void (*watch)(struct ArmCpu *c, void *ctx);
    void *watch_ctx;

    /* Idle skip (arm915t.c): a PC where the software polls for something
     * that only an event outside the CPU brings (machine.c: ENOS's idle
     * loop); 0 = none. Passes of a loop through it that cannot differ
     * from the last one are counted instead of run. */
    u32 idle_pc;
    ArmIdleMark idle;
    /* Debugger (the frontend's GDB server): breakpoints and single-step.
     * dbg is nonzero while any is set, so the run loop tests one flag.
     * dbg_step: 1 = run one instruction, 2 = it ran, stop before the
     * next. dbg_skip: the instruction at the stop does not hit its own
     * breakpoint again. A stop leaves next_pc at the instruction.
     *
     * dbg_away: a step in the application (dbg_app_context) waits for its
     * thread. An interrupt, or the kernel call that was the instruction,
     * took the CPU from it; the step goes on once user mode is back at
     * dbg_away_pc with the thread's own stack pointer. The Symbian kernel
     * returns from most calls to the caller of the function that is the
     * SWI, so dbg_away_lr will do as well. */
    u32 bp[ARM_MAX_BP];
    int nbp, dbg, dbg_step, dbg_skip;
    u32 dbg_skip_pc;
    int dbg_step_user, dbg_away;  /* dbg_step_user: the step began in user mode, */
    u32 dbg_step_sp, dbg_step_lr; /* with these registers */
    u32 dbg_away_pc, dbg_away_lr, dbg_away_sp;
    int dbg_app_wait, dbg_app_ready, dbg_app_context;
    u32 dbg_app_text, dbg_app_data, dbg_app_ttb, dbg_app_pid;
    /* Accesses that missed the fast paths (for --profile; counted on the
     * full path only). Not architectural state. */
    u64 miss_fetch, miss_read, miss_write;
    ArmFault fault;
    u64 idle_skipped;     /* cycles the idle skip counted instead of running, and those of waits for interrupts */
    struct JitState *jit; /* the JIT's memory; NULL: interpreter */
} ArmCpu;

/* How arm_run executes instructions. All give the same state in the same
 * cycle; the plain interpreter is the reference for the others. */
typedef enum
{
    ARM_ENGINE_INTERPRETER = 0,
    ARM_ENGINE_JIT /* machine code made from the I-cache's lines (arm_block.c) */
} ArmEngine;

void arm_init(ArmCpu *cpu, NgBus *bus);
/* Chooses the engine, any time between two arm_run calls after arm_init; a
 * reset keeps it. Returns 0, and leaves the interpreter, if there is no JIT
 * for the host or it gets no memory for machine code. */
int arm_set_engine(ArmCpu *cpu, ArmEngine engine);
void arm_reset(ArmCpu *cpu);
/* Run until at least `cycles` have elapsed or the CPU stops. */
ArmStop arm_run(ArmCpu *cpu, u64 cycles);
void arm_set_irq(ArmCpu *cpu, int level);
void arm_set_fiq(ArmCpu *cpu, int level);
void arm_dump(const ArmCpu *cpu);
/* CPU cycles per tick of the peripheral bus. */
void arm_set_clock(ArmCpu *cpu, u32 bus_div);

/* ---- internal interface shared by the core's source files ---- */
void arm_set_cpsr(ArmCpu *cpu, u32 value);
void arm_switch_mode(ArmCpu *cpu, u32 mode);
int arm_mode_has_spsr(u32 cpsr);
u32 arm_get_user_reg(ArmCpu *cpu, int n);
void arm_set_user_reg(ArmCpu *cpu, int n, u32 v);
void arm_write_pc(ArmCpu *cpu, u32 addr);
void arm_exc_undefined(ArmCpu *cpu);
void arm_exc_swi(ArmCpu *cpu);
void arm_exc_data_abort(ArmCpu *cpu);

/* Data accesses through the MMU. They are checked as user accesses in
 * user mode, and user != 0 forces that in other modes (LDRT/STRT). On an abort these set cpu->abort, fill FSR/FAR and
 * return 0; the instruction must then leave its registers unchanged
 * (ARM920T base-restored abort model) and call arm_exc_data_abort. */
u32 arm_read(ArmCpu *cpu, u32 va, int size, int user);
/* CP15 c7 (cache and write-buffer operations) for cp15.c: does the
 * operation and returns its cycles, or -1 if it is not one. */
int arm_cache_op(ArmCpu *cpu, int crm, int opc2, u32 v);
/* Drops the I-cache's copy of the line at mva, for a debugger's write. */
void arm_icache_drop(ArmCpu *cpu, u32 mva);
/* The byte at mva in the D-cache, with the rest of its line around it, or
 * NULL: for a debugger. */
u8 *arm_dcache_peek(ArmCpu *cpu, u32 mva);
/* An uncached read by the MMU's table walk: its cycles. */
int arm_walk_cost(ArmCpu *cpu, u32 pa);
/* A debugger's read through the MMU: no permission check, no TLB fill, no
 * cost, no fault. Returns 0 if va is not mapped or not readable. */
int arm_peek(ArmCpu *cpu, u32 va, int size, u32 *out);
void arm_write(ArmCpu *cpu, u32 va, u32 value, int size, int user);

/* A word of an LDM or STM (see block_a1). */
static inline u32 arm_read_block(ArmCpu *c, u32 addr)
{
    if (c->block_a1 && (addr & 2u)) {
        u32 lo = arm_read(c, addr, 2, 0);
        return lo | arm_read(c, addr + 2u, 2, 0) << 16;
    }
    return arm_read(c, addr, 4, 0);
}

static inline void arm_write_block(ArmCpu *c, u32 addr, u32 v)
{
    if (c->block_a1 && (addr & 2u)) {
        arm_write(c, addr, v & 0xFFFFu, 2, 0);
        arm_write(c, addr + 2u, v >> 16, 2, 0);
        return;
    }
    arm_write(c, addr, v, 4, 0);
}
/* A debugger's write: to RAM only, no permission check, no abort. Returns
 * 0 if va is not mapped to writable RAM. */
int arm_poke(ArmCpu *cpu, u32 va, u32 value, int size);
/* Breakpoints by address (arm_run stops with ARM_STOP_BREAK before the
 * instruction). Both return 0 when there is no room or no such one. */
int arm_bp_add(ArmCpu *cpu, u32 addr);
int arm_bp_remove(ArmCpu *cpu, u32 addr);

/* Interlock helpers (timing.h) */
static inline void arm_use_reg(ArmCpu *c, int reg)
{
    u64 now = c->cycles + (u64)c->insn_cycles;
    if (c->ready_max > now && c->reg_ready[reg] > now) {
        c->insn_cycles += (int)(c->reg_ready[reg] - now);
    }
}

static inline void arm_loaded_reg(ArmCpu *c, int reg, int latency)
{
    u64 ready = c->cycles + (u64)c->insn_cycles + (u64)latency;
    c->reg_ready[reg] = ready;
    if (ready > c->ready_max) {
        c->ready_max = ready;
    }
}

/* Fills the ARM decoder's table (arm_exec.c); arm_init calls it. */
void arm_decode_init(void);
void arm_exec_arm(ArmCpu *cpu, u32 insn);
typedef void (*ArmHandler)(ArmCpu *cpu, u32 insn);
/* What arm_exec_arm calls for insn once its condition holds, and what
 * arm_exec_thumb calls. */
ArmHandler arm_handler_of(u32 insn);
ArmHandler arm_thumb_handler_of(u32 insn);
/* The same without the table, for the tests. */
void arm_exec_arm_full(ArmCpu *cpu, u32 insn);
void arm_exec_thumb(ArmCpu *cpu, u32 insn);
/* The same without the copies, for the tests. */
void arm_exec_thumb_full(ArmCpu *cpu, u32 insn);

/* For arm_block.c: the fetch fast path's entry for va if the I-TLB holds its
 * page, and it is cacheable and has host memory, else NULL; and the I-cache
 * line with va, filled first if need be (the cost goes to insn_cycles). */
const ArmFastPage *arm_fetch_page(ArmCpu *cpu, u32 va, int user);
void arm_fetch_line(ArmCpu *cpu, const ArmFastPage *e, u32 va);

/* cp15.c */
void cp15_reset(ArmCpu *cpu);
int cp15_mrc(ArmCpu *cpu, int opc1, int crn, int crm, int opc2, u32 *out);
int cp15_mcr(ArmCpu *cpu, int opc1, int crn, int crm, int opc2, u32 value);
/* access: 0 read, 1 write, 2 instruction fetch. Returns 0 on success or
 * the fault status (domain << 4 | status). */
u32 cp15_translate(ArmCpu *cpu, u32 va, int access, int user, u32 *pa, u8 *cb);
/* The I-TLB's entry for va (cp15_translate then costs nothing): the mask of
 * the part around va that has the same permissions. 0: it has none, or the
 * MMU is off. */
u32 cp15_itlb_mask(ArmCpu *cpu, u32 va);
u32 cp15_mva(const ArmCpu *cpu, u32 va);

/* arm915t.c: the fast paths forget every page in the range a TLB entry
 * (mva, mask) covers: fetches for the I-TLB (fetch != 0), loads and
 * stores for the D-TLB. */
void arm_fast_drop(ArmCpu *cpu, int fetch, u32 mva, u32 mask);

#endif

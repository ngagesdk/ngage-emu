/* ngage-emu: a TI TMS320C55x DSP core, the CPU of the audio DSP (ADSP).
 *
 * Sources:
 * [TRM] TI SPRU371F, "TMS320C55x DSP CPU Reference Guide" (Feb 2004).
 * [ISA] TI SPRU374G, "TMS320C55x DSP Mnemonic Instruction Set Reference
 *       Guide" (Oct 2002); c55x_ops.h is its Table 6-1.
 * [IMG] What the 4.03 ADSP flash image shows.
 * [HYP] Hypotheses, to be checked.
 *
 * Address spaces [TRM 3]: program space is 16 Mbytes, byte addressed (24-bit
 * PC); data space is 8M 16-bit words (23-bit addresses); the same memory is
 * seen at byte 2n and word n, the word's high byte first (big-endian).
 * Data words 00 0000h-00 005Fh are the memory-mapped CPU registers [TRM 2.2].
 * I/O space (64K words, the peripherals) is separate.
 *
 * Strict like the rest of the emulator: anything not modelled yet (an
 * instruction, an addressing mode, an access outside the modelled memory)
 * stops the core with the reason in why[]. */
#ifndef NG_C55X_H
#define NG_C55X_H

#include "ng_types.h"

/* On-chip RAM: bytes 000000h-03FFFFh [SPRS205K Figure 3-1]; the image's
 * load table fills words up to 1FFA4h. */
#define C55X_RAM_WORDS 0x20000u
/* The flash is on CE1, from byte 400000h [SPRS205K Figure 3-1]: the image's
 * reset vector points at 441200h, file offset 41200h. */
#define C55X_FLASH_BYTE 0x400000u

/* Memory-mapped register addresses [TRM Table 2-2]. */
enum
{
    C55X_IER0 = 0x00,
    C55X_IFR0 = 0x01,
    C55X_ST0 = 0x02,
    C55X_ST1 = 0x03,
    C55X_ST3 = 0x04,
    C55X_AC0L = 0x08,
    C55X_AC1L = 0x0B,
    C55X_TRN0 = 0x0F,
    C55X_AR0 = 0x10,
    C55X_BK03 = 0x19,
    C55X_BRC0 = 0x1A,
    C55X_XPC = 0x1E,
    C55X_T0 = 0x20,
    C55X_AC2L = 0x24,
    C55X_CDP = 0x27,
    C55X_AC3L = 0x28,
    C55X_DPH = 0x2B,
    C55X_MDP05 = 0x2C, /* first revision only, see c55x_rev1 */
    C55X_MDP67 = 0x2D,
    C55X_DP = 0x2E,
    C55X_PDP = 0x2F,
    C55X_BK47 = 0x30,
    C55X_BKC = 0x31,
    C55X_BSA01 = 0x32,
    C55X_BSAC = 0x36,
    C55X_ST3_REV1 = 0x37, /* ST3 in the first revision */
    C55X_TRN1 = 0x38,
    C55X_BRC1 = 0x39,
    C55X_BRS1 = 0x3A,
    C55X_CSR = 0x3B,
    C55X_RSA0H = 0x3C,
    C55X_RSA0L = 0x3D,
    C55X_REA0H = 0x3E,
    C55X_REA0L = 0x3F,
    C55X_RSA1H = 0x40,
    C55X_RSA1L = 0x41,
    C55X_REA1H = 0x42,
    C55X_REA1L = 0x43,
    C55X_RPTC = 0x44,
    C55X_IER1 = 0x45,
    C55X_IFR1 = 0x46,
    C55X_DBIER0 = 0x47,
    C55X_DBIER1 = 0x48,
    C55X_IVPD = 0x49,
    C55X_IVPH = 0x4A,
    C55X_ST2 = 0x4B,
    C55X_SSP = 0x4C,
    C55X_SP = 0x4D,
    C55X_SPH = 0x4E,
    C55X_CDPH = 0x4F,
    C55X_MMRS = 0x60
};

/* Status bits [TRM Figure 2-16]. */
#define C55X_ST0_ACOV2  (1u << 15)
#define C55X_ST0_ACOV3  (1u << 14)
#define C55X_ST0_TC1    (1u << 13)
#define C55X_ST0_TC2    (1u << 12)
#define C55X_ST0_CARRY  (1u << 11)
#define C55X_ST0_ACOV0  (1u << 10)
#define C55X_ST0_ACOV1  (1u << 9)
#define C55X_ST1_BRAF   (1u << 15)
#define C55X_ST1_CPL    (1u << 14)
#define C55X_ST1_XF     (1u << 13)
#define C55X_ST1_HM     (1u << 12)
#define C55X_ST1_INTM   (1u << 11)
#define C55X_ST1_M40    (1u << 10)
#define C55X_ST1_SATD   (1u << 9)
#define C55X_ST1_SXMD   (1u << 8)
#define C55X_ST1_C16    (1u << 7)
#define C55X_ST1_FRCT   (1u << 6)
#define C55X_ST1_C54CM  (1u << 5)
#define C55X_ST2_ARMS   (1u << 15)
#define C55X_ST2_CDPLC  (1u << 8)
#define C55X_ST2_EALLOW (1u << 11)
#define C55X_ST2_DBGM   (1u << 12)

typedef enum
{
    C55X_STOP_BUDGET = 0, /* ran its budget */
    C55X_STOP_UNMODELLED, /* met something not modelled yet: see why */
    C55X_STOP_BUS,        /* an access outside the modelled memory: see why */
    C55X_STOP_IDLE        /* executed IDLE with nothing to wake it */
} C55xStop;

/* I/O space (64K words): return 1 when the port exists, 0 to stop. */
typedef int (*C55xIoRead)(void *ctx, u16 port, u16 *v);
typedef int (*C55xIoWrite)(void *ctx, u16 port, u16 v);

/* External data space (word addresses past the RAM): return 1 when the
 * access is served, 0 to stop (with io_why set for a reason). */
typedef int (*C55xExtRead)(void *ctx, u32 word, u16 *v);
typedef int (*C55xExtWrite)(void *ctx, u32 word, u16 v);

#define C55X_JUMPS 32

struct C55xFast; /* the decode cache and the idle loop known, see c55x.c */

typedef struct C55x
{
    u16 mmr[C55X_MMRS]; /* by canonical address; aliases fold onto these */
    u8 arh[8];          /* AR0H-AR7H: only reachable through XARn */
    u32 reta;           /* fast-return address register (24 bits) */
    u8 cfct;            /* control-flow context register */
    u32 pc;             /* byte address of the next instruction */
    u32 insn_pc;        /* the one being executed */
    u64 cycles;

    u16 *ram;               /* ram_words words */
    u32 ram_words;          /* C55X_RAM_WORDS unless changed after c55x_init */
    int asleep;             /* IDLE stopped the CPU until an interrupt; 2: its clock, too */
    int rev1;               /* the core's first revision, see c55x_rev1 */
    const u8 *flash;        /* the ADSP's flash, at C55X_FLASH_BYTE */
    u32 flash_size;         /* bytes */
    int fast_return;        /* stack configuration from the reset vector [TRM 4.2] */
    u16 dbstat;             /* the debug status register, saved on interrupts */
    C55xExtRead ext_read;   /* NULL: the flash image reads as it is */
    C55xExtWrite ext_write; /* NULL: every external write stops */
    C55xIoRead io_read;     /* NULL: every I/O access stops */
    C55xIoWrite io_write;
    void *io_ctx;

    /* single repeat (RPT, RPTCC): 1 armed for the next instruction, 2 on */
    int rpt_state;
    int rpt_cond; /* RPTCC's condition, -1 for RPT */
    /* block repeat (RPTB, RPTBLOCAL): bit n set while level n runs */
    u8 loops;
    /* XCC/XCCPART: 1 skip the next instruction (pair), 2 only its address
     * phase runs */
    int skip;
    int stopped; /* a C55xStop once stopped, else 0 */
    char why[160];
    char io_why[160]; /* set by an I/O hook that refuses an access */
    int yield;        /* set by an I/O hook: c55x_run returns after this step */
    /* The last C55X_JUMPS changes of flow (branches, calls, returns,
     * interrupts, loop ends): from, to; jump_n counts all of them. */
    u32 jump_from[C55X_JUMPS], jump_to[C55X_JUMPS];
    u32 jump_n;

    /* Running faster without changing what is computed; all 0 without
     * c55x_fast (every instruction is then decoded each time). */
    struct C55xFast *fast;
    u8 *mark;      /* MARK_* bits per RAM word (c55x_int.h) */
    u8 logging;    /* a step is being recorded (c55x_idle.c) */
    u8 recording;  /* a recording is under way */
    u8 idling;     /* in the idle loop known: registers and memory are those
                      of idle_at, see c55x_settle */
    u32 watch;     /* where the idle loop was left, else C55X_NO_PC */
    u64 idle_at;   /* the cycle idling began */
    u64 idle_next; /* the cycle to look for an idle loop at */
} C55x;

#define C55X_NO_PC 0xFFFFFFFFu

/* The core in its hardware-reset state [TRM 2.10, Figure 2-16] over the
 * given RAM and flash (both stay the caller's). */
void c55x_init(C55x *c, u16 *ram, const u8 *flash, u32 flash_size);

/* Makes the core one of the first revision, as the cellular DSP is, with
 * ram_words words of RAM; after c55x_init, before c55x_fast. [IMG: the
 * cellular DSP's code] AR0-AR5 share one page register (MDP05, 2Ch) and
 * AR6-AR7 another (MDP67, 2Dh) in place of ARnH; its ST3_55 bits 0-1 are
 * acknowledged in 37h; a program fetch outside the RAM uses ext_read. */
void c55x_rev1(C55x *c, u32 ram_words);

/* Gives the core its decode cache and the tracking of idle loops, after
 * c55x_init: f is from an earlier call, to use again, or NULL. The caller
 * keeps what it returns (NULL when out of memory: the core runs without)
 * and frees it with c55x_fast_free. From then on RAM may only change
 * through c55x_write, and a change of the flash has to be told
 * (c55x_code_changed). */
struct C55xFast *c55x_fast(C55x *c, struct C55xFast *f);
void c55x_fast_free(struct C55xFast *f);
/* The word at program byte address a, in the flash, changed. */
void c55x_code_changed(C55x *c, u32 a);
/* While the core idles its registers and memory lag behind its cycles;
 * this brings them up to date. c55x_read and c55x_write do so themselves
 * where it matters; needed before looking at the C55x directly. */
void c55x_settle(C55x *c);

/* Takes the reset vector at program byte address vec: its 24 low bits are
 * the entry, its bits 29-28 the stack configuration [TRM Table 4-2].
 * Returns 0 if the configuration is one not modelled. */
int c55x_reset_to(C55x *c, u32 vec);
/* Flag hardware interrupt k (2-26) in IFR0/IFR1. */
void c55x_raise(C55x *c, int k);

/* Runs about budget cycles. */
C55xStop c55x_run(C55x *c, u64 budget);

/* Disassembles one instruction at program byte address pc into out;
 * returns its length (with operand extension and qualifier bytes) or 0 if
 * it does not decode. */
int c55x_disasm(C55x *c, u32 pc, char *out, int cap);
/* Logs the last changes of flow, oldest first (after a stop). */
void c55x_log_jumps(const C55x *c);

/* Data space, by 23-bit word address; 0 when outside the modelled memory. */
int c55x_read(C55x *c, u32 addr, u16 *v);
int c55x_write(C55x *c, u32 addr, u16 v);

/* The 40-bit accumulators and extended auxiliary registers. */
u64 c55x_ac(const C55x *c, int n);
u32 c55x_xar(const C55x *c, int n);

#endif

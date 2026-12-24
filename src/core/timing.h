/* ngage-emu: ARM920T (TI ARM915T) instruction timing, in core (FCLK) cycles.
 *
 * Source: ARM9TDMI Technical Reference Manual (ARM DDI 0180), chapter
 * "Instruction Cycle Timings", assuming cache hits, and measurements on a
 * real N-Gage with device/ngbench (timer 0 at 26 MHz, the core at 104 MHz,
 * interrupts off, cache hits; see docs/ACCURACY.md). Every value carries a
 * status:  [TRM]  taken from the manual,
 *          [DEV]  measured on the phone (ngbench), to the cycle.
 * Memory costs (cache misses, uncached accesses, table walks) are added
 * separately by the bus. */
#ifndef NG_TIMING_H
#define NG_TIMING_H

#define T_DP           1 /* [TRM][DEV] data processing */
#define T_DP_REGSHIFT  1 /* [TRM][DEV] extra cycle for register-specified shift */
#define T_PC_WRITE     2 /* [TRM][DEV] pipeline refill when an ALU op writes PC */
#define T_BRANCH       3 /* [TRM][DEV] B, BL, BX (ARM and Thumb); untaken: 1 */
#define T_LDR          1 /* [TRM][DEV] LDR issue */
#define T_LDR_PC       5 /* [TRM][DEV] LDR into PC */
#define T_STR          1 /* [TRM] STR issue (the write buffer's drain is the bus's) */
#define T_LOAD_LAT     1 /* [TRM][DEV] word load result latency (load-use stall) */
#define T_LOAD_LAT_SUB 2 /* [TRM][DEV] byte/halfword load result latency */
#define T_LDM_MIN      2 /* [DEV] LDM/STM with a single register */
#define T_LDM_PC       4 /* [DEV] LDM loading PC: n + 4 cycles, n counting PC \
                          * (1 register: 5, 2: 6, 3: 7) */
#define T_SWP      2     /* [TRM][DEV] SWP/SWPB, result latency as a word load */
#define T_MRS      1     /* [DEV] CPSR or SPSR, no result latency */
#define T_MSR      1     /* [DEV] CPSR flags only */
#define T_MSR_CTRL 3     /* [DEV] MSR writing the control field */
#define T_MSR_SPSR 3     /* [DEV] MSR to the SPSR, flags or control */
#define T_MRC      1     /* [DEV] MRC p15; its result as a word load's \
                          * (T_LOAD_LAT); to the same register back to back 2 each */
#define T_WALK_PAGE 2    /* [DEV] a page-table walk of two levels, beyond its reads */
#define T_MCR       5    /* [DEV] MCR p15 (domain access control, drain \
                          * write buffer) */
#define T_EXCEPTION 3    /* [TRM] exception entry refill */
#define T_MUL_BASE  2    /* [DEV] MUL/MLA: 2 + early-termination steps      \
                          * (signed Booth, 1-4); the accumulate is free and \
                          * the result has no extra latency */
#define T_MULL_BASE 3    /* [DEV] UMULL/SMULL/UMLAL/SMLAL: 3 + steps \
                          * (unsigned for U, signed for S); accumulate free */

#endif

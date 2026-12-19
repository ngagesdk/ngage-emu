/* ngpeek: what the user-side program and the kernel-side driver share.
 * Plain C so both sides can include it.
 *
 * The driver's factory function runs in the loader's context, where the
 * program's memory is not mapped, so the request (what to read) is patched
 * into the driver image, and the answer comes back as time (ngpeek_k.c). */
#ifndef NGPEEK_SHARED_H
#define NGPEEK_SHARED_H

#define NGPEEK_MAGIC      0x4B45504Eu /* "NPEK" */
#define NGPEEK_SLOT_MAGIC 0x544F4C53u /* "SLOT": marks the patch slot in the driver */
#define NGPEEK_MAX_RANGES 32
#define NGPEEK_DATA_SIZE  0x8000u /* bytes of dump data */
#define NGPEEK_WALK       0xFFFFFFFCu
#define NGPEEK_WALK_MAX_NODES 32u
#define NGPEEK_WALK_RAM_START 0x80000000u
#define NGPEEK_WALK_RAM_END   0x81000000u
#define NGPEEK_WALK_OK             0u
#define NGPEEK_WALK_TRUNCATED      1u
#define NGPEEK_WALK_BAD_ADDRESS    2u
#define NGPEEK_WALK_CYCLE           3u

/* status values written by the driver */
#define NGPEEK_STATUS_IDLE    0u
#define NGPEEK_STATUS_RUNNING 1u
#define NGPEEK_STATUS_DONE    2u

typedef struct NgPeekRange
{
    unsigned int addr;   /* virtual address to read */
    unsigned int length; /* bytes, a multiple of width */
    unsigned int width;  /* access width: 1, 2 or 4; or, from
                            NGPEEK_SUM_MIN on, a chunk size: each result
                            word is the sum of the 32-bit words of one
                            chunk (to compare large areas, such as the
                            ROM, with a file) */
    unsigned int offset; /* where the bytes go in data[] */
} NgPeekRange;

typedef struct NgPeekBlock
{
    unsigned int magic;
    unsigned int status;
    unsigned int ranges_done; /* ranges completed: shows how far it got */
    unsigned int nranges;
    NgPeekRange range[NGPEEK_MAX_RANGES];
    /* processor state, captured in supervisor mode */
    unsigned int cpsr;
    unsigned int cp15_id, cp15_cache_type, cp15_control, cp15_ttb, cp15_dacr;
    unsigned int cp15_dfsr, cp15_ifsr, cp15_far, cp15_dlock, cp15_ilock;
    unsigned int cp15_dtlb_lock, cp15_itlb_lock, cp15_pid;
    unsigned int reserved[16];
    unsigned char data[NGPEEK_DATA_SIZE];
} NgPeekBlock;

/* timing channel: one load spins BASE + level * STEP loop turns, level 0-15 */
#define NGPEEK_SPIN_BASE 200000u
#define NGPEEK_SPIN_STEP 500000u
#define NGPEEK_WORD_LOW  0xFFFFFFFEu /* calibration: level 0 */
#define NGPEEK_WORD_HIGH 0xFFFFFFFFu /* calibration: level 15 */
#define NGPEEK_WORD_COPY 0xFFFFFFFDu /* dump: copy range[0] (addr, length) to \
                                        the address in range[0].offset */
#define NGPEEK_CPU_WORDS 14          /* cpsr and CP15 words before the ranges */
#define NGPEEK_SUM_MIN   0x10u       /* widths from here on are sum chunks */

/* result words a range gives */
#define NGPEEK_RANGE_WORDS(r) \
    ((r)->width >= NGPEEK_SUM_MIN ? (r)->length / (r)->width : ((r)->length + 3) / 4)

/* in the driver image, found by NGPEEK_SLOT_MAGIC and filled in by the program */
typedef struct NgPeekRequest
{
    unsigned int magic; /* NGPEEK_SLOT_MAGIC */
    unsigned int word;  /* which word of the result stream */
    unsigned int shift; /* which 4 bits of it: 0, 4, ... 28 */
    unsigned int nranges;
    NgPeekRange range[NGPEEK_MAX_RANGES];
} NgPeekRequest;

#endif

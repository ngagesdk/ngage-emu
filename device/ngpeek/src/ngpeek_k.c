/* ngpeekk.dll: kernel side of ngpeek.
 *
 * ngpeek.ldd is a stub driver (written by cmake/make_ldd.py) that imports
 * this DLL. When the program loads the driver, the EKA1 kernel calls the
 * stub's factory function in supervisor mode, in the file server's (the
 * loader's) context, with the kernel's own copy of this DLL. Nothing the
 * code writes there is visible to the program, so the answer travels back
 * as time: each load reads one 32-bit word of the result stream and spins
 * for a time that encodes 4 of its bits, which the program measures.
 *
 * Result stream (32-bit words):
 *   0 cpsr  1 id  2 cache type  3 control  4 ttb  5 dacr  6 dfsr  7 ifsr
 *   8 far  9 dlock  10 ilock  11 dtlb lock  12 itlb lock  13 pid
 *   14 onwards: the requested ranges, in order, one word per 4 bytes,
 *   each read with the range's access width; or, for a sum range, one
 *   word per chunk: the sum of its 32-bit words. The sum takes time of
 *   its own before the spin, so keep chunks small enough (1 MB of ROM
 *   takes a few milliseconds, a tenth of a step).
 *
 * Dumps take a faster way: with word NGPEEK_WORD_COPY, range[0] is copied
 * to the address in range[0].offset, a global chunk the program made. The
 * file server cannot reach that chunk through its domain, so the copy runs
 * with interrupts off and every domain at manager, and puts both back.
 *
 * Nothing is ever written to hardware or to the kernel, apart from that
 * chunk and the domain register for the length of the copy. */
#include "ngpeek_shared.h"

typedef unsigned int u32;

/* A function that reads a CP15 register. */
#define MRC(name, crn, crm, op2)                                                 \
    static inline __attribute__((always_inline)) u32 name(void)                  \
    {                                                                            \
        u32 v;                                                                   \
        __asm__ volatile("mrc p15, 0, %0, " #crn ", " #crm ", " #op2 : "=r"(v)); \
        return v;                                                                \
    }

MRC(read_id, c0, c0, 0)
MRC(read_cache_type, c0, c0, 1)
MRC(read_control, c1, c0, 0)
MRC(read_ttb, c2, c0, 0)
MRC(read_dacr, c3, c0, 0)
MRC(read_dfsr, c5, c0, 0)
MRC(read_ifsr, c5, c0, 1)
MRC(read_far, c6, c0, 0)
MRC(read_dlock, c9, c0, 0)
MRC(read_ilock, c9, c0, 1)
MRC(read_dtlb_lock, c10, c0, 0)
MRC(read_itlb_lock, c10, c0, 1)
MRC(read_pid, c13, c0, 0)

static u32 read_cpsr(void)
{
    u32 v;
    __asm__ volatile("mrs %0, cpsr" : "=r"(v));
    return v;
}

static void spin(u32 n)
{
    volatile u32 i;
    for (i = 0; i < n; i++) {
    }
}

/* Result words of a range, without a division (no runtime library here). */
static u32 range_words(const volatile NgPeekRange *r)
{
    u32 n = 0, left = r->length;
    if (r->width < NGPEEK_SUM_MIN) {
        return (r->length + 3) >> 2;
    }
    while (left >= r->width) {
        left -= r->width;
        n++;
    }
    return n;
}

static u32 read_word(const volatile NgPeekRequest *req, u32 index)
{
    u32 i, j;
    switch (index) {
    case 0:
        return read_cpsr();
    case 1:
        return read_id();
    case 2:
        return read_cache_type();
    case 3:
        return read_control();
    case 4:
        return read_ttb();
    case 5:
        return read_dacr();
    case 6:
        return read_dfsr();
    case 7:
        return read_ifsr();
    case 8:
        return read_far();
    case 9:
        return read_dlock();
    case 10:
        return read_ilock();
    case 11:
        return read_dtlb_lock();
    case 12:
        return read_itlb_lock();
    case 13:
        return read_pid();
    }
    index -= NGPEEK_CPU_WORDS;
    for (i = 0; i < req->nranges && i < NGPEEK_MAX_RANGES; i++) {
        u32 words = range_words(&req->range[i]);
        u32 a, v = 0;
        if (index >= words) {
            index -= words;
            continue;
        }
        if (req->range[i].width >= NGPEEK_SUM_MIN) {
            const volatile u32 *p = (const volatile u32 *)(req->range[i].addr + index * req->range[i].width);
            for (j = 0; j < req->range[i].width >> 2; j++) {
                v += p[j];
            }
            return v;
        }
        a = req->range[i].addr + index * 4;
        switch (req->range[i].width) {
        case 1:
            for (j = 0; j < 4; j++) {
                v |= (u32) * (volatile const unsigned char *)(a + j) << (8 * j);
            }
            return v;
        case 2:
            for (j = 0; j < 4; j += 2) {
                v |= (u32) * (volatile const unsigned short *)(a + j) << (8 * j);
            }
            return v;
        default:
            return *(volatile const u32 *)a;
        }
    }
    return 0;
}

static int queue_ram_address(u32 aAddress)
{
    return !(aAddress & 3u) && aAddress >= NGPEEK_WALK_RAM_START &&
           aAddress <= NGPEEK_WALK_RAM_END - 16u;
}

static void copy_queue(u32 aHeadAddress, u32 aMaxNodes, volatile u32 *aOut)
{
    const volatile u32 *head;
    const volatile u32 *node;
    u32 current, count = 0, status = NGPEEK_WALK_OK, i, j;

    for (i = 0; i < 6; i++) {
        aOut[i] = 0;
    }
    if (!queue_ram_address(aHeadAddress) || !aMaxNodes || aMaxNodes > NGPEEK_WALK_MAX_NODES) {
        aOut[1] = NGPEEK_WALK_BAD_ADDRESS;
        return;
    }
    head = (const volatile u32 *)aHeadAddress;
    for (i = 0; i < 4; i++) {
        aOut[2 + i] = head[i];
    }
    current = head[0];
    while (current != aHeadAddress && count < aMaxNodes) {
        if (!queue_ram_address(current)) {
            status = NGPEEK_WALK_BAD_ADDRESS;
            break;
        }
        for (j = 0; j < count; j++) {
            if (aOut[6 + j * 4] == current) {
                status = NGPEEK_WALK_CYCLE;
                break;
            }
        }
        if (status != NGPEEK_WALK_OK) {
            break;
        }
        node = (const volatile u32 *)current;
        aOut[6 + count * 4] = current;
        aOut[7 + count * 4] = node[0];
        aOut[8 + count * 4] = node[1];
        aOut[9 + count * 4] = node[2];
        current = node[0];
        count++;
    }
    if (status == NGPEEK_WALK_OK && current != aHeadAddress) {
        status = NGPEEK_WALK_TRUNCATED;
    }
    aOut[0] = count;
    aOut[1] = status;
}

static void copy_out(const volatile NgPeekRange *r)
{
    u32 i, n = r->length, w = r->width, cpsr = read_cpsr(), dacr = read_dacr();
    __asm__ volatile("msr cpsr_c, %0" : : "r"(cpsr | 0xC0));
    __asm__ volatile("mcr p15, 0, %0, c3, c0, 0" : : "r"(0xFFFFFFFFu));
    if (w == NGPEEK_WALK) {
        copy_queue(r->addr, n, (volatile u32 *)r->offset);
    } else if (w == 1) {
        const volatile unsigned char *src = (const volatile unsigned char *)r->addr;
        volatile unsigned char *dst = (volatile unsigned char *)r->offset;
        for (i = 0; i < n; i++) {
            dst[i] = src[i];
        }
    } else if (w == 2) {
        const volatile unsigned short *src = (const volatile unsigned short *)r->addr;
        volatile unsigned short *dst = (volatile unsigned short *)r->offset;
        for (i = 0; i < n / 2; i++) {
            dst[i] = src[i];
        }
    } else {
        const volatile u32 *src = (const volatile u32 *)r->addr;
        volatile u32 *dst = (volatile u32 *)r->offset;
        for (i = 0; i < n / 4; i++) {
            dst[i] = src[i];
        }
    }
    __asm__ volatile("mcr p15, 0, %0, c3, c0, 0" : : "r"(dacr));
    __asm__ volatile("msr cpsr_c, %0" : : "r"(cpsr));
}

void *ngpeek_kernel(const volatile NgPeekRequest *req);

/* Export 1, called by ngpeek.ldd's factory function in supervisor mode.
 * Returns NULL, so the driver load ends with KErrNoMemory. */
void *ngpeek_kernel(const volatile NgPeekRequest *req)
{
    u32 level;
    if (req->magic != NGPEEK_SLOT_MAGIC) {
        return 0;
    }
    if (req->word == NGPEEK_WORD_COPY) {
        copy_out(&req->range[0]);
        return 0;
    }
    if (req->word == NGPEEK_WORD_LOW) {
        level = 0;
    } else if (req->word == NGPEEK_WORD_HIGH) {
        level = 15;
    } else {
        level = (read_word(req, req->word) >> req->shift) & 15;
    }
    spin(NGPEEK_SPIN_BASE + level * NGPEEK_SPIN_STEP);
    return 0;
}

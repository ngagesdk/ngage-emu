/* Memory card timing for ngbench, run in supervisor mode with interrupts
 * off: talks to the MMC controller (src/core/mmc.h) itself. mkmmc.py
 * compiles one operation (OP) at a time into an ngbench test, since a test
 * has room for 512 instructions.
 *
 * Called with the test's registers as an array: r[0] the scratch buffer,
 * r[1]-r[3] the operation's arguments. Results go back in r[1]-r[12];
 * times are timer 0 ticks, 26 MHz. r[12] says how it went: the operation's
 * number, BA if it could not begin (the controller or the card busy, no
 * SDRAM), B1-B5 where noted.
 *
 * What froze or restarted a phone on the way here: leaving out the driver's
 * waits and its clean-up after a command with the results on the same card
 * (use D:, README.md), and clock settings with bit 10 clear. */
typedef unsigned int u32;

#define USED __attribute__((unused))

#define REG(a)  (*(volatile u32 *)(0x58120000u + (a)))
#define CTRL    REG(0x604)
#define LEN     REG(0x608)
#define STATUS  REG(0x618)
#define CMD     REG(0x61C)
#define ARG     REG(0x620)
#define DATA    REG(0x624)
#define TIMER   REG(0xA10)
#define RELOAD  REG(0xA18)
#define CLKSET  REG(0x014)
#define CLKCLR  REG(0x018)
#define DMA(n)  REG(0x440 + (n)) /* channel 5, which the phone leaves free */
#define DMACFG  REG(0x060)
#define DMASET  REG(0x064)
#define DMACLR  REG(0x068)
#define INTMASK REG(0x104)
#define INTON   REG(0x108)
#define INTOFF  REG(0x10C)

#define RCA       0x01010000u /* the address epbus.dll gives the card */
#define CARD_PORT 0x10120624u
#define DATA_BUSY 4u
#define CMD_BUSY  8u
#define RESPONSE  0x100u
#define ERRORS    0x6E3u
#define MMC_INTS  0x01E00000u
#define CLK_BITS  0x780u

#define R1    1u
#define READ  8u /* from the card */
#define WRITE 5u /* towards it */

typedef struct
{
    u32 last, total;
} Clock;

static __inline__ __attribute__((always_inline)) u32 now(Clock *c)
{
    u32 t = TIMER;
    c->total += t <= c->last ? c->last - t : c->last + RELOAD + 1u - t;
    c->last = t;
    return c->total;
}

/* Waits until (STATUS & mask) == want, at most limit ticks from now. */
static USED u32 wait(Clock *c, u32 mask, u32 want, u32 limit)
{
    u32 end = now(c) + limit;
    u32 t;
    do {
        u32 s = STATUS;
        t = now(c);
        if ((s & mask) == want) {
            return t;
        }
    } while (t < end);
    return 0xFFFFFFFFu;
}

/* Empties the data cache as the kernel does (0x503283C8), and the write buffer. */
static USED void flush(void)
{
    u32 i;
    for (i = 0; i < 0x1000u; i += 16u) {
        __asm__ volatile("mcr p15, 0, %0, c7, c14, 2" : : "r"(i));
        __asm__ volatile("mcr p15, 0, %0, c7, c14, 2" : : "r"(i | 0x80000000u));
    }
    __asm__ volatile("mcr p15, 0, %0, c7, c10, 4" : : "r"(0));
}

/* The physical address of a page of the buffer, from the kernel's page
 * tables (HARDWARE.md, "CPU and memory timing"); 0 unless it is SDRAM. */
static u32 physical(u32 va)
{
    u32 l1 = ((volatile u32 *)0x41000000u)[va >> 20], k, pte;
    volatile u32 *self = (volatile u32 *)0x42000000u;
    if ((l1 & 3u) != 1u) {
        return 0;
    }
    for (k = 0; k < 0x100u; k++) {
        if (!((self[k] ^ l1) >> 12)) {
            pte = *(volatile u32 *)(0x42000000u + (k << 12) + (l1 & 0xC00u) + ((va >> 12 & 0xFFu) << 2));
            if ((pte & 3u) == 2u && pte >> 24 == 0x0Au) {
                return (pte & 0xFFFFF000u) | (va & 0xFFFu);
            }
            return 0;
        }
    }
    return 0;
}

/* epbus.dll waits about 7 us before each write to the controller (a loop of
 * 60, 0x503F472C and all through it). */
static USED void put(volatile u32 *reg, u32 v)
{
    Clock c;
    c.last = TIMER;
    c.total = 0;
    while (now(&c) < 200u) {
    }
    *reg = v;
}

/* Starts a command and returns the time it did. As epbus.dll, waits for the
 * controller to take it. */
static USED u32 command(Clock *c, u32 idx, u32 arg, u32 len, u32 kind)
{
    u32 start, i;
    put(&CMD, idx);
    put(&ARG, arg);
    put(&LEN, len);
    put(&CTRL, kind << 2 | 1u);
    start = now(c);
    for (i = 0; i < 120u && (CTRL & 1u); i++) {
    }
    return start;
}

/* What epbus.dll does after each command (0x503F4124). */
static USED void done(void)
{
    put(&CTRL, 0);
    (void)DATA;
    if (STATUS & (CMD_BUSY | DATA_BUSY)) {
        put(&CTRL, 2);
    }
}

/* A command with an R1 and no data; the response, or 0 without one. */
static USED u32 simple(Clock *c, u32 idx, u32 arg)
{
    (void)command(c, idx, arg, 0, R1);
    arg = wait(c, RESPONSE, RESPONSE, 26000u) == 0xFFFFFFFFu ? 0 : ARG;
    (void)wait(c, CMD_BUSY, 0, 26000u);
    done();
    return arg;
}

/* Channel 5 between memory at pa and the card's port, 512 bytes. The
 * channel takes no other setting before its +04 is 1. */
static USED void dma(u32 pa, int to_card)
{
    DMACLR = 15u << 20;
    DMASET = 2u << 20; /* paced by the card */
    DMA(4) = 1;
    DMA(8) = 0;
    DMA(0x14) = to_card ? pa : CARD_PORT;
    DMA(0x18) = to_card ? 4 : 0;
    DMA(0x1C) = to_card ? 0x20 : 8;
    DMA(0x20) = to_card ? CARD_PORT : pa;
    DMA(0x24) = to_card ? 0 : 4;
    DMA(0x28) = to_card ? 8 : 0x20;
    DMA(0x10) = 0;
    DMA(0x2C) = 511;
}

static USED u32 word(const unsigned char *p) { return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }

/* Reads a block; how long until the response, the first bytes and the last. */
static USED u32 read_block(Clock *c, u32 addr, u32 pa, u32 *t, u32 *resp)
{
    u32 start, end, s;
    dma(pa, 0);
    flush();
    start = command(c, 17, addr, 512, READ);
    DMA(8) = 2;
    t[0] = wait(c, RESPONSE, RESPONSE, 26000u) - start;
    end = start + 156000u;
    do {
        t[1] = now(c);
    } while (DMA(0x2C) == 511u && t[1] < end);
    do {
        s = DMA(8);
        t[2] = now(c);
    } while (s && t[2] < end);
    t[3] = wait(c, DATA_BUSY, 0, 26000u) - start;
    t[1] -= start;
    t[2] -= start;
    s = STATUS;
    *resp = ARG;
    DMA(8) = 0;
    DMA(4) = 0;
    done();
    return s;
}

/* The card in its transfer state? Ends a read left half done (CMD12). */
static USED int ready(Clock *c)
{
    u32 s = simple(c, 13, RCA);
    if ((s >> 9 & 15u) == 5u) {
        (void)simple(c, 12, 0);
        s = simple(c, 13, RCA);
    }
    return s >> 8 == 9u;
}

void run(u32 *r);

void run(u32 *r)
{
    u32 b = r[0], a1 = r[1], a2 = r[2], a3 = r[3], cfg = DMACFG, ints = INTMASK & MMC_INTS, clk = CLKSET;
    u32 pa = physical(b + 0x4000u), i;
    unsigned char *p = (unsigned char *)(b + 0x4000u);
    Clock c;
    INTOFF = MMC_INTS;
    c.last = TIMER;
    c.total = 0;
    for (i = 1; i < 13; i++) {
        r[i] = 0;
    }
    r[12] = 0xBAu;
    if (pa && (STATUS & (CMD_BUSY | DATA_BUSY)) == 0) {
#if OP == 0
        /* only looks */
        r[1] = STATUS;
        r[2] = CTRL;
        r[3] = LEN;
        r[4] = CMD;
        r[5] = REG(0x60C);
        r[6] = REG(0x614);
        r[7] = clk;
        r[8] = INTMASK;
        r[9] = REG(0x110);
        r[10] = cfg;
        r[11] = REG(0x304);
        r[12] = 0;
        (void)a1;
        (void)a2;
        (void)a3;
        (void)p;
#elif OP == 1
        /* SEND_STATUS: the response and the bus idle again; a1 commands */
        u32 s0 = STATUS;
        for (i = 0; i < a1; i++) {
            u32 t = command(&c, 13, RCA, 0, R1);
            r[1] = wait(&c, RESPONSE, RESPONSE, 26000u) - t;
            r[2] = wait(&c, CMD_BUSY, 0, 26000u) - t;
            r[3] = STATUS;
            r[4] = ARG;
            r[5] = STATUS;
            done();
        }
        r[6] = s0;
        r[7] = clk;
        r[12] = 1;
        (void)a2;
        (void)a3;
        (void)p;
#elif OP == 2
        /* a1 the block's byte address, a2 bits 7-10 of the clock register (FFFFFFFF:
         * as they are) */
        if (ready(&c)) {
            u32 sum = 0;
            for (i = 0; i < 512u; i += 4u) {
                *(u32 *)(p + i) = 0xEEEEEEEEu;
            }
            if (a2 != 0xFFFFFFFFu) {
                CLKCLR = CLK_BITS & ~a2;
                CLKSET = a2;
            }
            r[5] = read_block(&c, a1, pa, r + 1, r + 6);
            CLKCLR = CLK_BITS & ~clk;
            CLKSET = clk & CLK_BITS;
            for (i = 0; i < 512u; i += 4u) {
                sum = (sum << 1 | sum >> 31) ^ word(p + i);
            }
            r[7] = sum;
            r[8] = word(p);
            r[9] = word(p + 508);
            r[10] = simple(&c, 13, RCA);
            (void)ready(&c);
            r[11] = clk;
            r[12] = 1;
        }
        (void)a3;
#elif OP == 3
        /* Finds E:\ngbench\WTEST.BIN through the FAT16 file system: its first
         * byte address in r[4], after checking that block a1 holds the
         * file's own pattern. */
        u32 resp, t[4], base, spc, fat, root, data, n, dir, at, hit = 0, k, size = 0;
        if (!ready(&c)) {
            goto out;
        }
        (void)read_block(&c, 0, pa, t, &resp);
        base = p[0x36] == 'F' ? 0 : word(p + 0x1C6);
        r[1] = base;
        (void)read_block(&c, base << 9, pa, t, &resp);
        if (p[0x36] != 'F' || p[0x3A] != '6' || p[11] != 0 || p[12] != 2) {
            r[12] = 0xB1u;
            goto out;
        }
        spc = p[13];
        fat = base + (word(p + 14) & 0xFFFFu);
        root = fat + p[16] * (word(p + 22) & 0xFFFFu);
        n = (word(p + 17) & 0xFFFFu) >> 4;
        data = root + n;
        r[2] = spc;
        r[3] = data;
        dir = root;
        for (k = 0; k < 2; k++) {
            u32 want0 = k ? 0x53455457u : 0x4542474Eu; /* "WTES", "NGBE" */
            u32 want1 = k ? 0x20202054u : 0x2048434Eu; /* "T   ", "NCH " */
            hit = 0;
            for (i = 0; i < (k ? spc : n) && i < 12u && !hit; i++) {
                u32 e;
                (void)read_block(&c, (dir + i) << 9, pa, t, &resp);
                for (e = 0; e < 512u; e += 32u) {
                    if (word(p + e) == want0 && word(p + e + 4) == want1 && (p[e + 11] & 0x18u) == (k ? 0u : 0x10u)) {
                        hit = data + ((word(p + e + 26) & 0xFFFFu) - 2u) * spc;
                        size = word(p + e + 28);
                        break;
                    }
                }
            }
            if (!hit) {
                r[12] = 0xB2u + k;
                goto out;
            }
            dir = hit;
        }
        r[4] = hit << 9;
        r[5] = size;
        /* only the first cluster: the file's others may be anywhere */
        if (a1 >= spc || (a1 + 1u) << 9 > size) {
            r[12] = 0xB4u;
            goto out;
        }
        at = (hit + a1) << 9;
        r[6] = read_block(&c, at, pa, t, &resp);
        for (i = 0; i < 512u; i += 4u) {
            if (word(p + i) != (0x4E475754u ^ (a1 << 16 | i))) {
                r[12] = 0xB5u;
                r[7] = word(p + i);
                goto out;
            }
        }
        r[12] = 3;
    out:
        (void)a2;
        (void)a3;
        (void)clk;
#elif OP == 4
        /* Writes the block at a1 back with the data just read from it, if it
         * holds the pattern of WTEST.BIN's block a2, and nothing otherwise. */
        u32 resp, t[4], ok = 0;
        for (i = 0; i < 400u && !ok; i++) { /* it may still be storing the last one */
            ok = (u32)ready(&c);
        }
        if (ok) {
            r[6] = read_block(&c, a1, pa, t, &resp);
            for (i = 0; i < 512u; i += 4u) {
                ok &= word(p + i) == (0x4E475754u ^ (a2 << 16 | i));
            }
        }
        r[12] = 0xB5u;
        if (ok) {
            u32 start, end, s;
            dma(pa, 1);
            flush();
            start = command(&c, 24, a1, 512, WRITE);
            DMA(8) = 2;
            r[1] = wait(&c, RESPONSE, RESPONSE, 26000u) - start; /* the response */
            r[2] = ARG;
            end = start + 1300000u;
            do {
                s = DMA(8);
                r[3] = now(&c) - start; /* the last byte taken */
            } while (s && c.total < end);
            r[4] = wait(&c, DATA_BUSY, 0, 1200000u) - start; /* data idle */
            r[5] = STATUS;
            DMA(8) = 0;
            DMA(4) = 0;
            done();
            r[8] = simple(&c, 13, RCA); /* the card's state right after */
            r[7] = now(&c) - start;
            do {
                s = simple(&c, 13, RCA);
                r[9] = now(&c) - start; /* the card back in the transfer state */
            } while (s >> 8 != 9u && c.total < end);
            r[10] = s;
            r[12] = 4;
        }
        (void)a3;
        (void)clk;
#elif OP == 5
        /* Reads block a1 without taking its data: each change of STATUS, as
         * time << 12 | status, in r[1]-r[9]; r[10] the response, r[11] the
         * card's state after CMD12, for a2 ticks */
        if (ready(&c)) {
            u32 start = command(&c, 17, a1, 512, READ), s, last = 0xFFFu, n = 1, t;
            do {
                s = STATUS & 0xFFFu;
                t = now(&c) - start;
                if (s != last && n < 10u) {
                    r[n++] = t << 12 | s;
                    last = s;
                }
            } while (t < a2);
            r[10] = ARG;
            done();
            (void)ready(&c);
            r[11] = simple(&c, 13, RCA);
            r[12] = 5;
        }
        (void)a3;
        (void)clk;
        (void)p;
#elif OP == 6
        /* Reads block a1 with the CPU, a byte (a2 = 1) or a word (4) from the
         * port whenever STATUS has bit 4: r[1] the first time it had, r[2]
         * the last read, r[3] bytes read, r[4] data idle, r[5] status, r[6]
         * R1, r[7]-r[10] the first words, r[11] the card's state after */
        if (ready(&c)) {
            u32 start = command(&c, 17, a1, 512, READ), n = 0, t;
            r[1] = 0xFFFFFFFFu;
            do {
                t = now(&c) - start;
                if (STATUS & 0x10u) {
                    if (!n) {
                        r[1] = t;
                    }
                    if (a2 == 1u) {
                        p[n] = *(volatile unsigned char *)&DATA;
                    } else {
                        *(u32 *)(p + n) = DATA;
                    }
                    n += a2;
                    r[2] = t;
                }
            } while (n < 512u && t < 156000u);
            r[3] = n;
            r[4] = wait(&c, DATA_BUSY, 0, 26000u) - start;
            r[5] = STATUS;
            r[6] = ARG;
            done();
            for (i = 0; i < 4u; i++) {
                r[7u + i] = word(p + i * 4u);
            }
            r[11] = simple(&c, 13, RCA);
            (void)ready(&c);
            r[12] = 6;
        }
        (void)a3;
        (void)clk;
#elif OP == 7
        /* a2 single-block reads from a1 on, a3 bytes apart: the first data's
         * time, least r[1], most r[2], sum r[3]; the response's r[4]-r[6];
         * from the first data to the DMA's end r[7]-r[9]; SEND_STATUS's
         * response r[10], r[11] over as many commands */
        if (ready(&c)) {
            u32 k, j, t[4], resp, v[3];
            r[1] = r[4] = r[7] = r[10] = 0xFFFFFFFFu;
            for (k = 0; k < a2; k++) {
                (void)read_block(&c, a1 + k * a3, pa, t, &resp);
                v[0] = t[1];
                v[1] = t[0];
                v[2] = t[2] - t[1];
                for (j = 0; j < 3u; j++) {
                    u32 *q = r + 1 + 3u * j;
                    q[0] = v[j] < q[0] ? v[j] : q[0];
                    q[1] = v[j] > q[1] ? v[j] : q[1];
                    q[2] += v[j];
                }
                v[0] = command(&c, 13, RCA, 0, R1);
                v[0] = wait(&c, RESPONSE, RESPONSE, 26000u) - v[0];
                (void)ARG;
                done();
                r[10] = v[0] < r[10] ? v[0] : r[10];
                r[11] = v[0] > r[11] ? v[0] : r[11];
            }
            r[12] = 7;
        }
        (void)clk;
        (void)p;
#elif OP == 8
        /* a2 blocks (2 to 8) from a1 in one transfer, as epbus.dll does it:
         * CMD18, or CMD25 if a3 is 1; a write only if they hold WTEST.BIN's
         * first blocks, and with the same data. From each block's start:
         * r[1] the first one's response, r[2] / r[3] its first data / the
         * end of its DMA, r[4] data idle; r[5]-r[7] the same of the second
         * block, r[8] data idle of the last; r[9] CMD12's response, r[10]
         * its R1, r[11] from there until the card is in its transfer state */
        u32 k, t[4], resp, ok = 0, write = a3 == 1u, start = 0, end, s;
        for (i = 0; i < 400u && !ok; i++) {
            ok = (u32)ready(&c);
        }
        for (k = 0; write && k < a2; k++) {
            (void)read_block(&c, a1 + (k << 9), pa + (k << 9), t, &resp);
            for (i = 0; i < 512u; i += 4u) {
                ok &= word(p + (k << 9) + i) == (0x4E475754u ^ (k << 16 | i));
            }
        }
        r[12] = 0xB5u;
        if (ok && a2 >= 2u && a2 <= 8u) {
            for (k = 0; k < a2; k++) {
                u32 *q = r + 2 + 3u * k;
                dma(pa + (k << 9), (int)write);
                flush();
                if (!k) {
                    start = command(&c, write ? 25 : 18, a1, 512, write ? WRITE : READ);
                } else {
                    if (k == a2 - 1u) {
                        put(&CMD, 12);
                        put(&ARG, 0);
                        put(&LEN, 512);
                    }
                    put(&CTRL, ((write ? WRITE : READ) + (k == a2 - 1u ? 2u : 1u)) << 2 | 1u);
                    start = now(&c);
                }
                DMA(8) = 2;
                if (!k) {
                    r[1] = wait(&c, RESPONSE, RESPONSE, 26000u) - start;
                    (void)ARG;
                }
                end = start + 156000u;
                do {
                    t[0] = now(&c);
                } while (DMA(0x2C) == 511u && t[0] < end);
                do {
                    s = DMA(8);
                    t[1] = now(&c);
                } while (s && t[1] < end);
                t[2] = wait(&c, DATA_BUSY, 0, 800000u) - start;
                if (k < 2u) {
                    q[0] = t[0] - start;
                    q[1] = t[1] - start;
                    q[2] = t[2];
                }
                DMA(8) = 0;
            }
            r[8] = t[2];
            r[9] = wait(&c, RESPONSE, RESPONSE, 26000u) - start;
            r[10] = ARG;
            DMA(4) = 0;
            done();
            start = now(&c);
            do {
                s = simple(&c, 13, RCA);
                r[11] = now(&c) - start;
            } while (s >> 8 != 9u && r[11] < 2600000u);
            r[12] = 8;
        }
        (void)clk;
#elif OP == 9
        /* SEND_STATUS, a1 times, at clock bits 7-10 = a2: the response's
         * least and most time r[1], r[2], R1 r[3], status r[4], the same at
         * the usual clock after it r[5]-r[7] */
        if (ready(&c)) {
            u32 k, j, t;
            for (j = 0; j < 2u; j++) {
                u32 *q = r + 1 + 4u * j;
                if (!j) {
                    CLKCLR = CLK_BITS & ~a2;
                    CLKSET = a2;
                }
                q[0] = 0xFFFFFFFFu;
                for (k = 0; k < a1; k++) {
                    t = command(&c, 13, RCA, 0, R1);
                    t = wait(&c, RESPONSE, RESPONSE, 52000u) - t;
                    q[2] = ARG;
                    q[3] = STATUS;
                    done();
                    q[0] = t < q[0] ? t : q[0];
                    q[1] = t > q[1] ? t : q[1];
                }
                CLKCLR = CLK_BITS & ~clk;
                CLKSET = clk & CLK_BITS;
            }
            r[12] = 9;
        }
        (void)a3;
        (void)p;
#endif
    }
    DMACLR = 15u << 20;
    DMASET = cfg & 15u << 20;
    INTON = ints;
}

/* ngage-emu: the cellular DSP and what surrounds it in the UPP_WD2 chip.
 *
 * The core is the first revision of TI's C55x (c55x_rev1 in c55x.c; its
 * instruction set and registers are described in US patent 6,658,578). Its
 * program is part of the phone's firmware, flash 0xA000 on. [ROM] ENOS copies
 * the interrupt vectors and a loader to DSPMEM, clears the mailboxes and
 * writes 1 to 0x0C150002; the loader fetches the rest from the flash, which
 * the DSP sees at byte 0xC00000.
 *
 * What the ports do was read from that program [IMG]:
 *
 *   802B-805D, 8031-8082, 8033-8083, 8035-8084
 *                the four banks of the interrupt controller: disable, enable,
 *                status (writing 1 clears). route[] has the CPU's interrupt
 *                for each source. Bank 1 bits 0-1 are the mailboxes, bit 5
 *                the audio codec; bank 2 bits 2-3 the sequencers' events;
 *                bank 3 the timer's compares.
 *   8072, 8073   the TDMA timer in quarter bits, and its last value
 *   8061-806A    compares of bank 3 bits 0-9; 8074 bit 10
 *   805B, 8059, 805A
 *                where a receive window and a transmission start, and where
 *                the latter ends, armed by 8037 bits 0 and 2 (8038 clears)
 *   8180-8184    the control channels' block code, see fire()
 *   821B, 821C   audio in and out, five samples at 40 kHz each 125 us
 *   8381, 8382   the radio chip's registers
 *   8485, 8488   the modulator: bit 10 empties its queue; the samples
 *   8494, 8495, 849F, 84A6, 84A7
 *                the sequencers, see seq_step()
 *   848A         the received samples, I and Q in turn
 *   8490, 8491   the serial bus to the UEM; ready, nothing answers yet
 *
 * A reception or transmission is a program for one of the two sequencers,
 * which set the radio chip up and time its gain and power. What comes in and
 * goes out at the antenna is the business of rx and tx (air.c). */
#include "cdsp.h"
#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The CPU's interrupt for each source, 0 where none is known. */
static const u8 route[4][16] = {
    /* 802Bh: */ { 12, 12, 12, 3, 3, 3, 3, 3, 3, 11, 11, 11, 0, 0, 0, 0 },
    /* 8031h: */ { 14, 14, 3, 3, 6, 4, 9, 9, 9, 9, 9, 9, 0, 0, 9, 0 },
    /* 8033h: */ { 13, 13, 7, 7, 7, 7, 7, 15, 15, 7, 7, 7, 13, 13, 0, 0 },
    /* 8035h: */ { 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 0, 0 },
};

/* The CPU's interrupts a bank asks for, one bit each. */
static u32 lines(const NgCdspBank *k, int b)
{
    u32 on = k->status & k->mask, l = 0;
    int i;
    for (i = 0; on; i++, on >>= 1) {
        l |= (on & 1u) << route[b][i];
    }
    return l & ~1u;
}

/* The CPU gets an interrupt when its line goes on, not once more for a
 * second source while the first is still pending. */
static void pend(NgCdsp *d, int b, u32 before)
{
    u32 l = lines(&d->bank[b], b) & ~before;
    int i;
    for (i = 0; l; i++, l >>= 1) {
        if (l & 1u) {
            c55x_raise(&d->cpu, i);
        }
    }
}

static void event(NgCdsp *d, int b, u16 bits)
{
    u32 before = lines(&d->bank[b], b);
    d->bank[b].status |= bits;
    if (d->io_log) {
        ng_log(NG_LOG_INFO, "cdsp @%llu event bank %d %04X, mask %04X, IER %04X IFR %04X", (unsigned long long)d->cpu.cycles, b, bits,
               d->bank[b].mask, d->cpu.mmr[0], d->cpu.mmr[1]);
    }
    pend(d, b, before);
}

static int bank_of(u16 port, int *what)
{
    static const u16 dis[4] = { 0x802B, 0x8031, 0x8033, 0x8035 }, st[4] = { 0x805D, 0x8082, 0x8083, 0x8084 };
    int i;
    for (i = 0; i < 4; i++) {
        if (port == dis[i] || port == dis[i] + 1 || port == st[i]) {
            *what = port == st[i] ? 2 : port - dis[i];
            return i;
        }
    }
    return -1;
}

static u32 tdma(const NgCdsp *d)
{
    /* quarter bits: 13 MHz / 12 */
    return (u32)((d->cpu.cycles - d->frame_at) * 13000000u / 12u / d->hz);
}

/* The radio's two sequencers. [IMG] An instruction is 32 bits, written as two
 * halfwords, the lower first. Its low 5 bits tell what it does, the rest is
 * the argument. They share 128 words; a jump is relative and wraps there. */
enum
{
    SEQ_JUMP = 0x07,
    SEQ_WAIT = 0x0B,   /* so many cycles of 13 MHz */
    SEQ_SERIAL = 0x1E, /* a word to the radio chip or the converters */
    SEQ_OUT = 0x1F     /* see seq_out */
};

#define RF_BLOCK   16u /* [IMG] pairs of samples per receive interrupt */
#define RF_PAIR    24u /* cycles of 13 MHz between two pairs, half a bit */
#define SRAM_BYTES ((NG_CDSP_RAM_WORDS - NG_CDSP_SRAM) * 2u)
#define TX_BLOCK   8u  /* samples sent taken over at once */
#define TX_WORD    12u /* [IMG] cycles of 13 MHz for one, a quarter bit */
#define TX_LOW     32u /* [IMG] the program is asked for more, 32 at a time */

/* "Out" instructions, by their bits 16-31. */
enum
{
    OUT_SET = 0x20, /* control lines */
    OUT_CLEAR = 0x40,
    OUT_STOP = 0x60,     /* the sequencer's end */
    OUT_EVENT = 0x80,    /* tells the program */
    WAIT_TX = 0xE0,      /* until compare 8059h, where a transmission starts */
    WAIT_TX_END = 0x100, /* until compare 805Ah */
    OUT_RAMP = 0x120,    /* [HYP] the power ramp's next half; the modulator starts with the first */
    WAIT_RX = 0x160,     /* until compare 805Bh, where a receive window starts */
    WAIT_RX_END = 0x180  /* until the program has all samples it wants */
};

#define LINE_TX 0x04u /* [IMG] a control line on during a burst only */

static u32 ticks(const NgCdsp *d, u32 n) { return (u32)((u64)n * d->hz / 13000000u); }

static void rx_start(NgCdsp *d, u64 at)
{
    d->rf.rx = 1;
    d->rf.rx_from = at;
    d->rf.rx_n = d->rf.rx_got = 0;
    d->rf.fifo_n = 0;
}

static u64 rx_next(const NgCdsp *d) { return d->rf.rx_from + ticks(d, (d->rf.rx_n + RF_BLOCK) * RF_PAIR); }

/* Fetch the samples of the block under way up to a cycle, with the radio
 * chip set as it was until then. */
static void rx_fetch(NgCdsp *d, u64 to)
{
    NgRf *r = &d->rf;
    u32 n = r->rx_got;
    while (n < RF_BLOCK && r->rx_from + ticks(d, (r->rx_n + n) * RF_PAIR) < to) {
        n++;
    }
    if (n > r->rx_got) {
        s16 *iq = r->iq + 2 * r->rx_got;
        memset(iq, 0, (n - r->rx_got) * 2 * sizeof *iq);
        if (d->rx) {
            d->rx(d->air, r, r->rx_from + ticks(d, (r->rx_n + r->rx_got) * RF_PAIR), iq, (int)(n - r->rx_got));
        }
        r->rx_got = n;
    }
}

static void rx_block(NgCdsp *d)
{
    NgRf *r = &d->rf;
    u32 i;
    rx_fetch(d, rx_next(d));
    r->rx_n += RF_BLOCK;
    r->rx_got = 0;
    for (i = 0; i < 2 * RF_BLOCK; i++) {
        r->fifo[(r->fifo_r + r->fifo_n) % 64] = (u16)r->iq[i];
        if (r->fifo_n < 64) {
            r->fifo_n++;
        } else {
            r->fifo_r = (r->fifo_r + 1) % 64;
        }
    }
    c55x_raise(&d->cpu, 2);
}

/* A register of the radio chip, written by a sequencer or by the program. */
static void rf_reg(NgCdsp *d, u32 r, u16 v, u64 at)
{
    if (d->rf.rx) {
        rx_fetch(d, at);
    }
    d->rf.reg[r & 31] = v;
}

static u64 tx_next(const NgCdsp *d) { return d->rf.tx_from + ticks(d, (d->rf.tx_n + TX_BLOCK) * TX_WORD); }

/* The sequencers waiting for something go on. */
static void seq_go(NgCdsp *d, u32 what)
{
    int k;
    for (k = 0; k < 2; k++) {
        if (d->rf.seq[k].wait == what) {
            d->rf.seq[k].wait = 0;
            d->rf.seq[k].at = d->cpu.cycles;
        }
    }
}

static void tx_end(NgCdsp *d)
{
    d->rf.tx = 0;
    if (d->tx) {
        d->tx(d->air, &d->rf, d->cpu.cycles, NULL, 0);
    }
}

/* The next samples the modulator sends, I in the upper byte of a word and Q
 * in the lower. */
static void tx_block(NgCdsp *d)
{
    NgRf *r = &d->rf;
    u16 w[TX_BLOCK];
    u32 n = 0, had = r->out_n;
    while (n < TX_BLOCK && r->out_n) {
        w[n++] = r->out[r->out_r];
        r->out_r = (r->out_r + 1) % 64;
        r->out_n--;
    }
    if (n && d->tx) {
        d->tx(d->air, r, r->tx_from + ticks(d, r->tx_n * TX_WORD), w, (int)n);
    }
    r->tx_n += TX_BLOCK;
    if (n < TX_BLOCK) {
        tx_end(d);
    } else if (had > TX_LOW && r->out_n <= TX_LOW) {
        c55x_raise(&d->cpu, 3);
    }
}

/* An "out" instruction: what bits 16-31 (here t) say about the lower half. */
static void seq_out(NgCdsp *d, int k, u32 t, u32 v, u64 at)
{
    NgRf *r = &d->rf;
    switch (t) {
    case OUT_CLEAR:
        if (v & LINE_TX && r->tx) {
            tx_end(d);
        }
        break;
    case OUT_STOP:
        r->seq[k].run = 0;
        d->io[0x84A6] &= (u16) ~(k ? 0x0100 : 0x0400);
        break;
    case OUT_EVENT:
        r->code = (u16)(k ? (r->code & 0x0F) | v << 4 : (r->code & 0xF0) | v);
        event(d, 2, k ? 8 : 4);
        break;
    case OUT_RAMP:
        if (!r->tx && !r->sent) {
            r->tx = r->sent = 1;
            r->tx_from = at;
            r->tx_n = 0;
        }
        break;
    case WAIT_RX_END:
        if (!r->rx) {
            break;
        }
        /* fall through */
    case WAIT_TX:
    case WAIT_TX_END:
    case WAIT_RX:
        r->seq[k].wait = t;
        break;
    default:
        break;
    }
}

static void seq_serial(NgCdsp *d, u32 v, u64 at)
{
    if (v >> 21 == 0x22) {
        rf_reg(d, v >> 16, (u16)v, at);
    } else if (v == 0x2F0014) {
        rx_start(d, at);
    }
}

static void seq_step(NgCdsp *d, int k)
{
    NgRfSeq *q = &d->rf.seq[k];
    int i;
    for (i = 0; i < 1000 && q->run && !q->wait; i++) {
        u32 op = d->rf.mem[q->pc], v = op >> 5;
        if (d->io_log) {
            ng_log(NG_LOG_INFO, "cdsp @%llu seq %d %02X: %02X %07X", (unsigned long long)q->at, k, (unsigned)q->pc, (unsigned)(op & 31), (unsigned)v);
        }
        q->pc = (q->pc + 1) & 127;
        switch (op & 31) {
        case SEQ_JUMP:
            q->pc = (q->pc - 1 + (v >> 16)) & 127;
            break;
        case SEQ_WAIT:
            q->at += ticks(d, v);
            return;
        case SEQ_SERIAL:
            seq_serial(d, v, q->at);
            break;
        case SEQ_OUT:
            seq_out(d, k, op >> 16, v & 0x7FF, q->at);
            break;
        default:
            ng_log(NG_LOG_WARN, "cdsp: sequencer instruction %08X at %02X", (unsigned)op, (unsigned)q->pc);
            q->run = 0;
            break;
        }
    }
}

static void seq_start(NgCdsp *d, int k)
{
    d->rf.seq[k].run = 1;
    d->rf.seq[k].wait = 0;
    d->rf.seq[k].pc = k ? 0x40 : 0;
    d->rf.seq[k].at = d->cpu.cycles;
}

/* [IMG] The unit at ports 8180h-8184h for the control channels' block code
 * (45.003 4.1.2): the program gives it words, the first bit sent in bit 0,
 * and has it make the 40 parity bits of 184, or check 224 and find the
 * place and shape of a burst of errors in up to 12 of them. */
#define FIRE_POLY   ((u64)1 << 26 | 1u << 23 | 1u << 17 | 1u << 3 | 1u) /* and D^40 */
#define FIRE_MASK   (((u64)1 << 40) - 1)
#define FIRE_INFO   184u
#define FIRE_BITS   224u
#define FIRE_BURST  12u
#define FIRE_ENCODE 0x1106u
#define FIRE_CHECK  0x1205u
#define FIRE_FIXED  0x4000u /* bits 13-14 of the status */
#define FIRE_BAD    0x6000u

static u64 fire_parity(const u16 *w, u32 n)
{
    u64 r = 0;
    u32 i;
    for (i = 0; i < n; i++) {
        u32 in = w[i / 16] >> (i % 16) & 1u;
        r = (r << 1 & FIRE_MASK) ^ ((r >> 39 ^ in) & 1u ? FIRE_POLY : 0);
    }
    return r;
}

/* The remainder a bit earlier. */
static u64 fire_back(u64 r) { return r & 1u ? (r ^ FIRE_POLY) >> 1 | (u64)1 << 39 : r >> 1; }

static void fire(NgCdsp *d, u16 cmd)
{
    u16 *w = d->fire;
    u32 i, k;
    u64 r;
    d->io[0x8180] = cmd;
    if (cmd == FIRE_ENCODE) {
        u16 out[3] = { 0 };
        r = fire_parity(w, FIRE_INFO);
        for (i = 0; i < 40; i++) {
            k = i < 32 ? i : i + 8; /* the last eight in the upper half */
            out[k / 16] |= (u16)((r >> (39 - i) & 1u) << (k % 16));
        }
        memcpy(w, out, sizeof out);
        return;
    }
    if (cmd == 0x0008u || cmd == 0x0800u) { /* set-up */
        return;
    }
    if (cmd != FIRE_CHECK) {
        ng_log(NG_LOG_WARN, "cdsp: block code command %04X", cmd);
        return;
    }
    r = fire_parity(w, FIRE_BITS);
    /* Back bit by bit from the end of the block, 40 bits behind which the
     * remainder stands, until all of it lies in one burst. */
    for (i = 0; i < 40; i++) {
        r = fire_back(r);
    }
    for (i = 0; i <= FIRE_BITS - FIRE_BURST && r >> FIRE_BURST; i++) {
        r = fire_back(r);
    }
    if (i > FIRE_BITS - FIRE_BURST) {
        d->io[0x8180] |= FIRE_BAD;
    } else if (r) {
        d->io[0x8180] |= FIRE_FIXED;
        d->io[0x8182] = (u16)i;
        d->io[0x8183] = 0;
        for (k = 0; k < FIRE_BURST; k++) {
            d->io[0x8183] |= (u16)((r >> (FIRE_BURST - 1 - k) & 1u) << k);
        }
    }
}

static int io_read(void *ctx, u16 p, u16 *v)
{
    NgCdsp *d = (NgCdsp *)ctx;
    int what, b = bank_of(p, &what);
    if (b >= 0) {
        *v = what == 2 ? d->bank[b].status : what == 1 ? d->bank[b].mask
                                                       : (u16)~d->bank[b].mask;
        return 1;
    }
    *v = d->io[p];
    switch (p) {
    case 0x5800:
        *v = d->chip_rev;
        break;
    case 0x8072:
        *v = (u16)tdma(d);
        break;
    case 0x8181:
        *v = d->fire[d->fire_at++ % 14];
        break;
    case 0x8490:
    case 0x8381:
        *v |= 0x1000;
        break;
    case 0x848A:
        *v = 0;
        if (d->rf.fifo_n) {
            *v = d->rf.fifo[d->rf.fifo_r];
            d->rf.fifo_r = (d->rf.fifo_r + 1) % 64;
            d->rf.fifo_n--;
        }
        break;
    case 0x84A7:
        *v = d->rf.code;
        break;
    default:
        break;
    }
    if (d->io_log) {
        ng_log(NG_LOG_INFO, "cdsp %06X @%llu io[%04X] -> %04X", d->cpu.insn_pc, (unsigned long long)d->cpu.cycles, p, *v);
    }
    return 1;
}

static int io_write(void *ctx, u16 p, u16 v)
{
    NgCdsp *d = (NgCdsp *)ctx;
    int what, b = bank_of(p, &what);
    if (d->io_log) {
        ng_log(NG_LOG_INFO, "cdsp %06X @%llu io[%04X] = %04X", d->cpu.insn_pc, (unsigned long long)d->cpu.cycles, p, v);
    }
    if (b >= 0) {
        u32 before = lines(&d->bank[b], b);
        if (what == 0) {
            d->bank[b].mask &= (u16)~v;
        } else if (what == 1) {
            d->bank[b].mask |= v;
        } else {
            d->bank[b].status &= (u16)~v;
        }
        pend(d, b, before);
        return 1;
    }
    switch (p) {
    case 0x8025: /* set and clear pairs; both read as the value */
    case 0x8027:
    case 0x8037:
    case 0x8485:
        d->io[p] |= v;
        if (p == 0x8485 && v & 0x0400) { /* the modulator's samples start afresh */
            d->rf.out_n = 0;
            d->io[p] = (u16)(d->io[p] & 0xFBFFu); /* a pulse: the program writes back what it reads */
        }
        break;
    case 0x8488:
        if (d->rf.out_n < 64) {
            d->rf.out[(d->rf.out_r + d->rf.out_n++) % 64] = v;
        }
        break;
    case 0x8026:
    case 0x8028:
        d->io[p - 1] &= (u16)~v;
        break;
    case 0x8038:
    case 0x8486:
        d->io[p - 1] &= (u16)~v;
        if (p == 0x8038 && v & 1) {
            d->rf.rx = 0;
            seq_go(d, WAIT_RX_END);
        }
        break;
    case 0x8180:
        fire(d, v);
        break;
    case 0x8181:
        d->fire[d->fire_at++ % 14] = v;
        break;
    case 0x8184:
        if (v & 0x0300) {
            d->fire_at = 0;
        }
        break;
    case 0x849F: /* an instruction for a sequencer: where, and what */
        d->io[p] = v;
        d->rf.second = 0;
        break;
    case 0x8494:
    case 0x8495:
        if (!d->rf.second) {
            d->rf.half = v;
        } else {
            d->rf.mem[d->io[0x849F] & 127] = (u32)v << 16 | d->rf.half;
            d->io[0x849F]++;
        }
        d->rf.second ^= 1;
        break;
    case 0x84A6:
        if (v & 1) {
            d->rf.seq[1].run = 0;
            d->io[p] &= (u16)~0x0100;
        }
        if (v & 4) {
            d->rf.seq[0].run = 0;
            d->io[p] &= (u16)~0x0400;
        }
        d->io[p] |= v & 0x0500;
        if (v & 0x0400) {
            seq_start(d, 0);
        }
        if (v & 0x0100) {
            seq_start(d, 1);
        }
        break;
    case 0x8072: /* sets the TDMA counter, once the cell's timing is known */
        d->frame_at = d->cpu.cycles - (u64)v * 12u * d->hz / 13000000u;
        d->event_at = d->cpu.cycles;
        break;
    case 0x8388: /* [IMG] the channel, once a frame, in the form register 8 has it:
                  * after a sleep the sequencer writes that register a fixed
                  * value, and nothing but this port has the channel. When the
                  * radio chip gets it is not known. */
        d->io[p] = v;
        rf_reg(d, 8, v, d->cpu.cycles);
        break;
    case 0x8381: /* the radio chip's own serial bus, bit 10 to write */
        d->io[p] = v;
        if (v & 0x0400) {
            rf_reg(d, v >> 1, d->io[0x8382], d->cpu.cycles);
        }
        break;
    case 0x821C: /* audio out: five samples at each interrupt */
        if (d->out_n < 5) {
            d->out[d->out_n++] = (s16)v;
        }
        break;
    default:
        d->io[p] = v;
        break;
    }
    return 1;
}

static u8 *sdram_at(const NgCdsp *d, u32 w)
{
    u32 a = (w - NG_CDSP_SRAM) * 2;
    return w >= NG_CDSP_RAM_WORDS && a + 1 < d->sdram_size ? d->sdram + a : NULL;
}

static int ext_read(void *ctx, u32 w, u16 *v)
{
    NgCdsp *d = (NgCdsp *)ctx;
    u32 a = (w - NG_CDSP_FLASH) * 2;
    if (w < NG_CDSP_FLASH) {
        const u8 *p = sdram_at(d, w);
        if (p) {
            *v = (u16)(p[0] | p[1] << 8);
        }
        return p != NULL;
    }
    if (a >= d->flash_size) {
        return 0;
    }
    if (d->no_flash && *d->no_flash) {
        d->hung = 1;
        return 0;
    }
    *v = (u16)(d->flash[a] | d->flash[a + 1] << 8);
    return 1;
}

static int ext_write(void *ctx, u32 w, u16 v)
{
    u8 *p = w < NG_CDSP_FLASH ? sdram_at((NgCdsp *)ctx, w) : NULL;
    if (p) {
        p[0] = (u8)v;
        p[1] = (u8)(v >> 8);
    }
    return p != NULL;
}

int ng_cdsp_start(NgCdsp *d, const u8 *dspmem, u32 size, const u8 *flash, u32 flash_size, u32 hz)
{
    u32 i;
    int io_log = d->io_log;
    ng_cdsp_free(d);
    memset(d, 0, sizeof *d);
    d->io_log = io_log;
    d->ram = (u16 *)calloc(NG_CDSP_RAM_WORDS, sizeof *d->ram);
    if (!d->ram) {
        return 0;
    }
    d->flash = flash;
    d->flash_size = flash_size;
    d->hz = hz;
    d->chip_rev = 0x0082;
    c55x_init(&d->cpu, d->ram, NULL, 0);
    c55x_rev1(&d->cpu, NG_CDSP_RAM_WORDS);
    d->cpu.io_ctx = d;
    d->cpu.io_read = io_read;
    d->cpu.io_write = io_write;
    d->cpu.ext_read = ext_read;
    d->cpu.ext_write = ext_write;
    d->cpu.fast_return = 1;
    d->fast = c55x_fast(&d->cpu, NULL);
    if (size > SRAM_BYTES) {
        size = SRAM_BYTES;
    }
    for (i = 0; i + 1 < size; i += 2) {
        d->ram[NG_CDSP_SRAM + ((i / 2) ^ 1)] = (u16)(dspmem[i] | dspmem[i + 1] << 8);
    }
    /* the vectors the kernel put at the end of the SRAM: the first is reset */
    d->cpu.pc = 0x820101;
    return d->fast != NULL;
}

void ng_cdsp_free(NgCdsp *d)
{
    c55x_fast_free(d->fast);
    free(d->ram);
    d->fast = NULL;
    d->ram = NULL;
}

/* Logs the words between two indices of a ring (n = 250 words). */
static void log_ring(NgCdsp *d, const char *who, u32 ring, u16 from, u16 to)
{
    char s[3 * 64 + 1];
    int n = 0;
    while (from != to && from < 250 && n < 32) {
        u16 v = d->ram[NG_CDSP_MDI + ring + from];
        snprintf(s + 5 * n, sizeof s - 5u * (size_t)n, "%04X ", v);
        n++;
        from = (u16)(from == 249 ? 0 : from + 1);
    }
    s[5 * n] = 0;
    ng_log(NG_LOG_DEBUG, "cdsp @%llu %s: %s", (unsigned long long)d->cpu.cycles, who, s);
}

/* The TDMA counter runs from 0 to the value in 8073h at 13 MHz / 12. */
static u32 tdma_len(const NgCdsp *d) { return d->io[0x8073] + 1u; }

static u64 quarter_bits(const NgCdsp *d, u32 q) { return ((u64)q * 12u * d->hz + 12999999u) / 13000000u; }

/* The compares: the ten of bank 3, the frame's own, and the starts of a
 * receive window and of a transmission, and its end. */
#define COMPARES 14

static u64 compare_at(const NgCdsp *d, int i)
{
    static const u16 more[4] = { 0x8074, 0x805B, 0x8059, 0x805A };
    u16 c = d->io[i < 10 ? 0x8061 + i : more[i - 10]];
    return c < tdma_len(d) ? d->frame_at + quarter_bits(d, c) : 0;
}

static void compare(NgCdsp *d, int i)
{
    NgRf *r = &d->rf;
    if (i < 11) {
        event(d, 3, (u16)(1u << i));
    } else if (i == 11 && d->io[0x8037] & 1) {
        seq_go(d, WAIT_RX);
    } else if (i == 12 && d->io[0x8037] & 4) {
        r->sent = 0;
        seq_go(d, WAIT_TX);
    } else if (i == 13 && d->io[0x8037] & 4) {
        seq_go(d, WAIT_TX_END);
    }
}

/* The cycle of the next event, and what it is. */
static u64 next_event(NgCdsp *d, int *what)
{
    u64 best = d->frame_at + quarter_bits(d, tdma_len(d));
    int i;
    *what = -1;
    if (d->audio_at <= best) {
        best = d->audio_at;
        *what = -2;
    }
    for (i = 0; i < 2; i++) {
        if (d->rf.seq[i].run && !d->rf.seq[i].wait && d->rf.seq[i].at < best) {
            best = d->rf.seq[i].at;
            *what = -3 - i;
        }
    }
    if (d->rf.tx && tx_next(d) < best) {
        best = tx_next(d);
        *what = -6;
    }
    if (d->rf.rx && rx_next(d) < best) {
        best = rx_next(d);
        *what = -5;
    }
    for (i = 0; i < COMPARES; i++) {
        u64 at = compare_at(d, i);
        if (at > d->event_at && at < best) {
            best = at;
            *what = i;
        }
    }
    return best;
}

/* One audio interrupt later: the five samples written since the last one go
 * to the codec. [IMG] The program adds a square wave at half the sample rate
 * (8334h) for the codec's converter, which its low-pass filter takes out
 * again; the mean of two neighbours does that exactly here. */
static void audio_frame(NgCdsp *d)
{
    int i;
    d->audio_at += d->hz / 8000u;
    if (d->out_n && !d->out_on) {
        d->out_last = d->out[d->out_n > 1]; /* it starts in the middle of the square wave */
    }
    d->out_on = d->out_n != 0;
    for (i = 0; i < 5; i++) {
        s16 v = i < (int)d->out_n ? d->out[i] : 0;
        ng_pcm_put(&d->pcm, (s16)(d->out_on ? ((s32)v + d->out_last) / 2 * (s32)d->gain / 32767 : 0), 40000u);
        d->out_last = v;
    }
    d->out_n = 0;
    event(d, 1, 0x0020);
}

C55xStop ng_cdsp_run(NgCdsp *d, u64 budget)
{
    u64 end = d->cpu.cycles + budget;
    C55xStop s = C55X_STOP_BUDGET;
    u16 v;
    if (d->hung) {
        return s;
    }
    while (d->cpu.cycles < end && s == C55X_STOP_BUDGET) {
        int what;
        u64 at = next_event(d, &what);
        if (at > d->cpu.cycles) {
            s = c55x_run(&d->cpu, (at < end ? at : end) - d->cpu.cycles);
            if (d->hung) {
                ng_log(NG_LOG_WARN, "cdsp: waits for the flash for ever, a DMA channel is stuck");
                return C55X_STOP_BUDGET;
            }
            if (at > d->cpu.cycles) {
                continue;
            }
            at = next_event(d, &what);
            if (at > d->cpu.cycles) {
                continue;
            }
        }
        if (what == -2) {
            audio_frame(d);
            continue;
        }
        if (what == -3 || what == -4) {
            seq_step(d, -3 - what);
            continue;
        }
        if (what == -6) {
            tx_block(d);
            continue;
        }
        if (what == -5) {
            rx_block(d);
            continue;
        }
        d->event_at = at;
        if (what < 0) {
            d->frame_at = at;
            d->event_at = at - 1;
        } else {
            int i;
            for (i = 0; i < COMPARES; i++) {
                if (compare_at(d, i) == at) {
                    compare(d, i);
                }
            }
        }
    }
    v = d->ram[NG_CDSP_MDI + 0x1F6];
    if (v != d->mdi_w) {
        log_ring(d, "to MCU", 0xFA, d->mdi_w, v);
        d->mdi_w = v;
        d->to_mcu |= NG_CDSP_SENT;
    }
    v = d->ram[NG_CDSP_MDI + 0x1F5];
    if (v != d->mdi_r) {
        d->mdi_r = v;
        d->to_mcu |= NG_CDSP_TOOK;
    }
    return s;
}

static u32 get(NgCdsp *d, u32 word, u32 swap, u32 off, int size)
{
    u32 r = 0;
    int i;
    for (i = 0; i < size; i++) {
        u16 w = d->ram[word + (((off + (u32)i) / 2) ^ swap)];
        r |= (u32)(u8)((off + (u32)i) & 1 ? w >> 8 : w) << (8 * i);
    }
    return r;
}

static void put(NgCdsp *d, u32 word, u32 swap, u32 off, u32 v, int size)
{
    int i;
    for (i = 0; i < size; i++) {
        u32 at = word + (((off + (u32)i) / 2) ^ swap);
        u16 w = d->ram[at];
        u8 b = (u8)(v >> (8 * i));
        w = (off + (u32)i) & 1 ? (u16)((w & 0x00FF) | b << 8) : (u16)((w & 0xFF00) | b);
        c55x_write(&d->cpu, at, w);
    }
}

u32 ng_cdsp_mdi_read(NgCdsp *d, u32 off, int size)
{
    if (off + (u32)size > NG_CDSP_MDI_WORDS * 2) {
        return 0;
    }
    return get(d, NG_CDSP_MDI, 0, off, size);
}

int ng_cdsp_sleeps(const NgCdsp *d) { return d->cpu.asleep == 2; }

void ng_cdsp_mdi_write(NgCdsp *d, u32 off, u32 v, int size)
{
    if (off + (u32)size > NG_CDSP_MDI_WORDS * 2) {
        ng_log(NG_LOG_WARN, "cdsp: shared memory write at %05X", (unsigned)off);
        return;
    }
    if (off == 0x3E8) {
        log_ring(d, "from MCU", 0, d->ram[NG_CDSP_MDI + 0x1F4], (u16)v);
    }
    put(d, NG_CDSP_MDI, 0, off, v, size);
    if (off <= 0x3E8 && off + (u32)size > 0x3E8) {
        event(d, 1, 1);
    }
    if (off <= 0x3EE && off + (u32)size > 0x3EE) {
        event(d, 1, 2);
    }
}

/* The ARM9's window goes on past the SRAM; nothing is there [HYP]. */
u32 ng_cdsp_sram_read(NgCdsp *d, u32 off, int size)
{
    return off + (u32)size > SRAM_BYTES ? 0 : get(d, NG_CDSP_SRAM, 1, off, size);
}

void ng_cdsp_sram_write(NgCdsp *d, u32 off, u32 v, int size)
{
    if (off + (u32)size <= SRAM_BYTES) {
        put(d, NG_CDSP_SRAM, 1, off, v, size);
    }
}

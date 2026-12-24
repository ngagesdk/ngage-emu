/* The audio DSP's peripherals (C5509 I/O space), see c5509.h.
 *
 * Modelled:
 * - registers of the EMIF, DMA, clock generator (CLKMD), timers, McBSPs,
 *   GPIO, I2C, external bus selection and idle control, with their reset
 *   values [SPRS205K 3.x]; bits the manual leaves undefined reset to 0
 *   [HYP];
 * - CLKMD [SPRU317K 3]: LOCK and BREAKLN are read only; enabling the PLL
 *   starts its phase-locking sequence, and LOCK reads 1 once it is done,
 *   after 100 us of the input clock (TI's rule of thumb, [HYP] for the
 *   real lock time); the CLKMD pin is taken to be low (reset 2002h, DIV1)
 *   [HYP];
 * - timers 0 and 1 [SPRU595C 1]: counted from the CPU clock (one cycle
 *   of the core, see c55x.c): PSC counts TDDR..0, then TIM counts down;
 *   one count after TIM is 0 TINT is raised (vectors 4 and 22, SPRS205K
 *   Table 3-40) and with ARB both reload; TLB loads them while set; TIM
 *   and PSC are read only;
 * - the watchdog [SPRU595C 2]: the 5C6h, A7Eh key sequence enables and
 *   services it, any other key times it out; once enabled WDTIM, WDPRD,
 *   WDTCR and WDTCR2's flag bits are write protected; the prescaler loads
 *   TDDR (PREMD = 0) or its preset 2^(TDDR+1) - 1 (PREMD = 1) and gives
 *   one count every load + 1 cycles, like the timers' [HYP]; a time-out
 *   (TIM counted from WDPRD to 0 [HYP: WDPRD counts]) sets WDFLAG, clears
 *   WDEN and raises WDOUT's event: the interrupt WDTINT (vector 11,
 *   SPRS205K Table 3-40) or none. WDTIM and PSC read the counters;
 * - the I2C module as master transmitter [SPRU146D]: STT sends a START
 *   (STT then reads 0) and the address byte, then I2CCNT bytes (0 means
 *   65536) from I2CDXR, each copied to the shift register as the previous
 *   byte ends (XRDY set; with none written, the clock is held, XSMT = 0);
 *   at the count's end STP sends a STOP (STP, MST and BB clear),
 *   otherwise ARDY is set and the bus held until STP or a new STT. Bits
 *   take Tmod x (ICCL + d + ICCH + d), Tmod = IPSC + 1 cycles, d = 7, 6
 *   or 5 [SPRU146D 2.4]; a byte 9 bits, START and STOP one each [HYP].
 *   NACK when no device answers; I2CSTR's flags clear by writing 1;
 *   enabled flags raise IIC (vector 23) as they are set, and I2CISRC
 *   reads the highest one's code, clearing AL and NACK [SPRU146D 3].
 *   IRS = 0 resets the module (XRDY and XSMT set);
 * - GPIO inputs read the levels the owner gives (gpio_pins).
 * - the DMA controller [SPRU587E]: six channels with working registers
 *   copied from the configuration registers on enable and, with AUTOINIT,
 *   between blocks (REPEAT, ENDPROG); synchronization events (McBSP
 *   transmit and receive, timers) with element or frame synchronization,
 *   latched while the channel is off, dropped while one still waits;
 *   16- and 32-bit elements (32-bit: the even word first) between the
 *   memory ports and the peripheral port; constant, post-increment,
 *   single- and double-index addressing; the HALF, FRAME, LAST, BLOCK and
 *   DROP events with their interrupts (DMAC0-5, vectors 18, 9, 20, 21, 14,
 *   15, SPRS205K Table 3-40); DMA_CSR cleared by a read (SYNC stays: it is
 *   the request's state [HYP]); DMA_CSAC and DMA_CDAC. An element is moved
 *   2 cycles after its event, or after the previous element: one cycle to
 *   read and one to write, TI's best case (SPRU587E 12) [HYP for the
 *   peripheral port and the EMIF]; the channels do not compete for ports
 *   [HYP];
 * - a McBSP transmitter [SPRU592E 4.5]: out of reset it is ready (XRDY)
 *   and empty (XEMPTY = 0); a word written to DXR1 goes to the empty shift
 *   register at once and XRDY is set again; the next word waits in DXR1
 *   until the shift register's word has gone out on the transmit clock,
 *   from the CLKX pin (clkx_hz, set by the device on the other end).
 *   Each time XRDY is set the McBSP sends XEVT to the DMA and, with
 *   XINTM = 0, XINT; the words sent wait for c5509_mcbsp_take;
 * - a McBSP on frame syncs from the device on the other end
 *   (c5509_mcbsp_frames; FSXM/FSRM = 0): its words go out in the frames'
 *   slots and the receiver takes one at the end of each slot;
 * - a McBSP receiver: words the device on the other end delivers
 *   (c5509_mcbsp_receive) land in DRR at their time, raising REVT and,
 *   with RINTM = 0, RINT; its clock can come from the sample rate
 *   generator (c5509_mcbsp_rclk tells the device its rate);
 * - the MMC/SD controllers [SPRU593A]: commands with their timing from the
 *   clock dividers, responses (R1/R3, R2) from the card the owner connects
 *   (mmc_cmd), response time-outs, and block reads (mmc_data) into MMCDRR
 *   with DRRDY, the receive DMA event, DATDNE and MMCNBLC; their interrupts
 *   while EBSR gives them the serial port's pins;
 * - the ID words at 3800h-3802h, which read 0 [HYP], and REVID;
 * Refused (strict): a timer started without auto-reload (what it does at 0
 * is not documented), a timer clocked from its pin, a McBSP side that
 * would shift data on its own clock and frame sync, digital loopback, a
 * watchdog time-out to NMI or reset, the I2C module as receiver or slave,
 * in repeat mode, with 10-bit addresses, free data format or loopback, any
 * access to the RTC, USB and ADC registers and the USB clock registers,
 * which are not modelled yet; MMC writes and stream transfers, DAT3 edge
 * detection; 8-bit DMA elements, a DMA address outside its port (a time-out on
 * the chip), a DMA access to a register the DMA cannot reach (SPRU587E
 * Table 13) or to the CPU's memory-mapped registers. */
#include "c5509.h"

#include "log.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef struct Reg
{
    u16 port;
    u8 periph;
    const char *name;
    u16 reset, undef;
} Reg;

static const Reg regs[] = {
#include "c5509_regs.h"
};

#define NREGS ((int)(sizeof regs / sizeof regs[0]))

#define CLKMD       0x1C00u
#define CLKMD_LOCK  (1u << 0)
#define CLKMD_BRKLN (1u << 1)
#define CLKMD_PLLEN (1u << 4)
#define LOCK_US     100u

static int find(u16 port)
{
    int lo = 0, hi = NREGS - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (regs[mid].port == port) {
            return mid;
        }
        if (regs[mid].port < port) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return -1;
}

const char *c5509_name(u16 port)
{
    int i = find(port);
    return i < 0 ? NULL : regs[i].name;
}

void c5509_reset(NgC5509 *p)
{
    int i;
    memset(p, 0, sizeof *p);
    for (i = 0; i < NREGS; i++) {
        p->reg[regs[i].port] = regs[i].reset;
        p->periph[regs[i].port] = regs[i].periph;
    }
}

static u32 bypass_div(u16 clkmd)
{
    u32 d = (clkmd >> 2) & 3;
    return d == 0 ? 1 : d == 1 ? 2
                               : 4;
}

u32 c5509_cpu_hz(const NgC5509 *p)
{
    u16 m = p->reg[CLKMD];
    if (m & CLKMD_LOCK) {
        u32 mult = (m >> 7) & 0x1F, div = ((m >> 5) & 3) + 1;
        if (!mult) {
            mult = 1; /* [HYP] TI allows 2 to 31; a stopped clock would hang the emulator */
        }
        return (u32)((u64)C5509_CLKIN_HZ * mult / div);
    }
    return C5509_CLKIN_HZ / bypass_div(m);
}

static void clkmd_update(NgC5509 *p, u64 now)
{
    if (p->lock_at && now >= p->lock_at) {
        p->reg[CLKMD] |= CLKMD_LOCK;
        p->lock_at = 0;
        memset(p->rslot_end, 0, sizeof p->rslot_end);
    }
}

static void dma_event(NgC5509 *p, int sync, u64 at);

/* ---- timers ---- */

static const u16 timer_base[2] = { 0x1000, 0x2400 };
static const int timer_vec[2] = { 4, 22 };
#define TCR_TSS (1u << 4)
#define TCR_ARB (1u << 5)
#define TCR_TLB (1u << 10)

static int timer_running(const NgC5509 *p, int t)
{
    return !(p->reg[timer_base[t] + 2] & TCR_TSS);
}

/* Cycles until TINT from the current counts: PSC + 1 cycles to the first
 * TIM step, TDDR + 1 for each next one, TIM + 1 steps to TINT. */
static u64 timer_left(const NgC5509 *p, int t)
{
    u16 b = timer_base[t];
    u64 psc = (p->reg[b + 3] >> 6) & 15, tddr = p->reg[b + 3] & 15, tim = p->reg[b];
    return psc + 1 + tim * (tddr + 1);
}

static void timer_count(NgC5509 *p, int t, u64 now)
{
    u16 b = timer_base[t];
    u64 n = now - p->timer_at[t];
    p->timer_at[t] = now;
    if (!timer_running(p, t)) {
        return;
    }
    while (n) {
        u64 left = timer_left(p, t), tddr = p->reg[b + 3] & 15, psc = (p->reg[b + 3] >> 6) & 15;
        u64 tim = p->reg[b];
        if (n >= left) { /* TINT, then the reload (ARB is set while running) */
            n -= left;
            p->irq |= 1u << timer_vec[t];
            dma_event(p, t ? 14 : 13, now - n); /* TINT is a DMA event too */
            p->reg[b] = p->reg[b + 1];
            p->reg[b + 3] = (u16)((p->reg[b + 3] & 15) | ((p->reg[b + 3] & 15) << 6));
            if (n >= (tddr + 1) * ((u64)p->reg[b + 1] + 1)) {
                n %= (tddr + 1) * ((u64)p->reg[b + 1] + 1); /* more periods: one flag */
            }
            continue;
        }
        if (n <= psc) {
            psc -= n;
        } else {
            n -= psc + 1;
            tim -= 1 + n / (tddr + 1);
            psc = tddr - n % (tddr + 1);
        }
        p->reg[b] = (u16)tim;
        p->reg[b + 3] = (u16)((p->reg[b + 3] & 15) | (psc << 6));
        n = 0;
    }
}

static void timer_load(NgC5509 *p, int t)
{
    u16 b = timer_base[t];
    p->reg[b] = p->reg[b + 1];
    p->reg[b + 3] = (u16)((p->reg[b + 3] & 15) | ((p->reg[b + 3] & 15) << 6));
}

/* ---- DMA ---- */

#define DMA_GSCR           0x0E02u
#define DMA_CCR_EN         (1u << 7)
#define DMA_CCR_FS         (1u << 5)
#define DMA_CCR_AUTOINIT   (1u << 8)
#define DMA_CCR_REPEAT     (1u << 9)
#define DMA_CCR_ENDPROG    (1u << 11)
#define DMA_CSR_SYNC       (1u << 6)
#define DMA_BLOCK          (1u << 5) /* the event bits of DMA_CICR and DMA_CSR */
#define DMA_LAST           (1u << 4)
#define DMA_FRAME          (1u << 3)
#define DMA_HALF           (1u << 2)
#define DMA_DROP           (1u << 1)
#define DMA_ALL            0xFFFFFFFFu /* an unsynchronized channel: no limit */
#define DMA_ELEMENT_CYCLES 2u

/* ---- the watchdog [SPRU595C 2] ---- */

#define WDTIM       0x4000u
#define WDPRD       0x4001u
#define WDTCR       0x4002u
#define WDTCR2      0x4003u
#define WD_FLAG     0x8000u
#define WD_EN       0x4000u
#define WD_PREMD    0x1000u
#define WD_KEY1     0x5C6u
#define WD_KEY2     0xA7Eu
#define WD_INITIAL  0
#define WD_PREACT   1
#define WD_ACTIVE   2
#define WD_SERVICED 3
#define WD_TIMEOUT  4
#define WDTINT_VEC  11

/* Cycles per count of the main counter. */
static u32 wd_tick(const NgC5509 *p)
{
    u32 tddr = p->reg[WDTCR] & 15u;
    return (p->reg[WDTCR2] & WD_PREMD) ? (2u << tddr) : tddr + 1u;
}

static int wd_running(const NgC5509 *p)
{
    return p->wd_state == WD_ACTIVE || p->wd_state == WD_SERVICED;
}

/* Loads the counters from WDPRD and the prescaler at cycle now. */
static void wd_load(NgC5509 *p, u64 now)
{
    p->wd_at = now;
    p->wd_due = now + (u64)wd_tick(p) * p->reg[WDPRD];
}

/* The time-out event [SPRU595C 2.3]; 0 when WDOUT's event is modelled. */
static const char *wd_timeout(NgC5509 *p)
{
    u32 out = (p->reg[WDTCR] >> 12) & 3u;
    p->wd_state = WD_TIMEOUT;
    p->reg[WDTCR2] = (u16)((p->reg[WDTCR2] | WD_FLAG) & ~WD_EN);
    if (out == 0) {
        p->irq |= 1u << WDTINT_VEC;
    } else if (out == 1) {
        return "a watchdog time-out to NMI";
    } else if (out == 2) {
        return "a watchdog time-out to reset";
    }
    return 0;
}

/* The counters at cycle now (TIM and, in direct mode, PSC). */
static void wd_count(NgC5509 *p, u64 now)
{
    if (wd_running(p) && now >= p->wd_due) {
        p->reg[WDTIM] = 0;
        if (!p->failed) {
            const char *why = wd_timeout(p);
            if (why) {
                p->failed = 1;
                snprintf(p->why, sizeof p->why, "%s", why);
            }
        }
    }
    if (wd_running(p)) {
        u32 tick = wd_tick(p);
        u64 done = (now - p->wd_at) / tick, part = (now - p->wd_at) % tick;
        p->reg[WDTIM] = (u16)(p->reg[WDPRD] - done);
        if (!(p->reg[WDTCR2] & WD_PREMD)) {
            u16 psc = (u16)(tick - 1u - part);
            p->reg[WDTCR] = (u16)((p->reg[WDTCR] & ~0x03C0u) | ((u32)psc << 6));
        }
    }
}

/* A write to the watchdog's registers; 0 or why it is refused. */
static const char *wd_write(NgC5509 *p, u16 port, u16 v, u16 old, u64 now)
{
    u16 key = (u16)(v & 0xFFFu);
    if (port != WDTCR2) {
        if (p->wd_state >= WD_ACTIVE) {
            p->reg[port] = old; /* write protected */
        } else if (port == WDTCR) {
            p->reg[port] = (u16)((v & 0x3C0Fu) | (old & 0x03C0u)); /* PSC read only */
        }
        return 0;
    }
    switch (p->wd_state) {
    case WD_INITIAL:
        p->reg[port] = (u16)(v & 0xD000u); /* WDKEY reads 0 [HYP] */
        if (key == WD_KEY1) {
            p->wd_state = WD_PREACT;
        }
        return 0;
    case WD_PREACT:
        if (key != WD_KEY1 && key != WD_KEY2) {
            p->reg[port] = old; /* allowed only with a key */
            return 0;
        }
        p->reg[port] = (u16)(v & 0xD000u);
        if (key == WD_KEY2 && (v & WD_EN)) {
            p->wd_state = WD_ACTIVE;
            p->reg[port] = (u16)(p->reg[port] & ~WD_FLAG);
            wd_load(p, now);
        }
        return 0;
    case WD_ACTIVE:
    case WD_SERVICED:
        p->reg[port] = old; /* flags, WDEN and PREMD protected */
        if (key == WD_KEY1) {
            p->wd_state = WD_SERVICED;
        } else if (key == WD_KEY2 && p->wd_state == WD_SERVICED) {
            p->wd_state = WD_ACTIVE;
            wd_load(p, now);
        } else if (key != WD_KEY2) {
            return wd_timeout(p);
        }
        return 0;
    default:
        p->reg[port] = old; /* disabled until reset */
        return 0;
    }
}

/* ---- the I2C master [SPRU146D] ---- */

#define I2CIER       0x3C01u
#define I2CSTR       0x3C02u
#define I2CCLKL      0x3C03u
#define I2CCLKH      0x3C04u
#define I2CCNT       0x3C05u
#define I2CSAR       0x3C07u
#define I2CDXR       0x3C08u
#define I2CMDR       0x3C09u
#define I2CISRC      0x3C0Au
#define I2CPSC       0x3C0Cu
#define I2C_AL       0x0001u
#define I2C_NACK     0x0002u
#define I2C_ARDY     0x0004u
#define I2C_XRDY     0x0010u
#define I2C_XSMT     0x0400u
#define I2C_BB       0x1000u
#define I2C_W1C      0x101Fu
#define I2C_STT      0x2000u
#define I2C_STP      0x0800u
#define I2C_MST      0x0400u
#define I2C_TRX      0x0200u
#define I2C_ODD      0x01C8u /* XA, RM, DLB, FDF */
#define I2C_IRS      0x0020u
#define IIC_VEC      23
#define I2C_IDLE     0
#define I2C_ADDR     1 /* START and the address byte */
#define I2C_DATA     2 /* a data byte */
#define I2C_STALL    3 /* clock held: nothing in I2CDXR */
#define I2C_HOLD     4 /* count done or NACK: bus held */
#define I2C_STOPPING 5

/* CPU cycles per bit on SCL [SPRU146D 2.4]. */
static u64 i2c_bit(const NgC5509 *p)
{
    u32 ipsc = p->reg[I2CPSC] & 0xFFu, d = ipsc == 0 ? 7u : ipsc == 1 ? 6u
                                                                      : 5u;
    return (u64)(ipsc + 1u) * (p->reg[I2CCLKL] + d + p->reg[I2CCLKH] + d);
}

/* Sets I2CSTR flags f, raising IIC for those enabled and newly set. */
static void i2c_flag(NgC5509 *p, u16 f)
{
    if (f & ~p->reg[I2CSTR] & p->reg[I2CIER] & 0x1Fu) {
        p->irq |= 1u << IIC_VEC;
    }
    p->reg[I2CSTR] |= f;
}

static int i2c_ack(NgC5509 *p, int byte)
{
    return p->i2c_byte ? p->i2c_byte(p->mem_ctx, (u16)(p->reg[I2CSAR] & 0x7Fu), byte) : 0;
}

static void i2c_stop(NgC5509 *p, u64 at)
{
    p->i2c_phase = I2C_STOPPING;
    p->i2c_done = at + i2c_bit(p);
}

/* After the address or a byte: the next byte from I2CDXR, or the end. */
static void i2c_next(NgC5509 *p, u64 at)
{
    if (!p->i2c_cnt) {
        if (p->reg[I2CMDR] & I2C_STP) {
            i2c_stop(p, at);
        } else {
            p->i2c_phase = I2C_HOLD;
            p->i2c_done = 0;
            i2c_flag(p, I2C_ARDY);
        }
        return;
    }
    if (!p->i2c_dxr_full) {
        p->i2c_phase = I2C_STALL;
        p->i2c_done = 0;
        p->reg[I2CSTR] = (u16)(p->reg[I2CSTR] & ~I2C_XSMT);
        return;
    }
    p->i2c_xsr = (u8)p->reg[I2CDXR];
    p->i2c_dxr_full = 0;
    p->i2c_phase = I2C_DATA;
    p->i2c_done = at + 9u * i2c_bit(p);
    i2c_flag(p, I2C_XRDY);
}

/* The step ending at cycle at. A NACK holds the bus for the program to
 * send STOP or START [HYP]. */
static void i2c_step(NgC5509 *p, u64 at)
{
    switch (p->i2c_phase) {
    case I2C_ADDR:
    case I2C_DATA:
        if (!i2c_ack(p, p->i2c_phase == I2C_ADDR ? -1 : p->i2c_xsr)) {
            i2c_flag(p, I2C_NACK);
            p->i2c_phase = I2C_HOLD;
            p->i2c_done = 0;
            return;
        }
        if (p->i2c_phase == I2C_DATA) {
            p->i2c_cnt--;
        }
        i2c_next(p, at);
        break;
    default: /* STOP sent: the bus is free */
        p->i2c_phase = I2C_IDLE;
        p->i2c_done = 0;
        p->reg[I2CSTR] = (u16)(p->reg[I2CSTR] & ~I2C_BB);
        p->reg[I2CMDR] = (u16)(p->reg[I2CMDR] & ~(I2C_STP | I2C_MST));
        break;
    }
}

/* A write to the I2C registers (stored already); 0 or why it is refused. */
static const char *i2c_write(NgC5509 *p, u16 port, u16 v, u16 old, u64 now)
{
    if (port == I2CSTR) {
        p->reg[I2CSTR] = (u16)(old & ~(v & I2C_W1C));
    } else if (port == I2CDXR) {
        p->i2c_dxr_full = 1;
        p->reg[I2CSTR] = (u16)((p->reg[I2CSTR] & ~I2C_XRDY) | I2C_XSMT);
        if (p->i2c_phase == I2C_STALL) {
            i2c_next(p, now);
        }
    } else if (port == I2CMDR) {
        if (!(v & I2C_IRS)) { /* module reset */
            p->i2c_phase = I2C_IDLE;
            p->i2c_done = 0;
            p->i2c_dxr_full = 0;
            p->reg[I2CSTR] = (u16)((p->reg[I2CSTR] & ~(I2C_W1C | I2C_XSMT)) | I2C_XRDY | I2C_XSMT);
            return 0;
        }
        if (v & I2C_STT) {
            if ((v & (I2C_MST | I2C_TRX)) != (I2C_MST | I2C_TRX)) {
                return "the I2C module as receiver or slave";
            }
            if (v & I2C_ODD) {
                return "an I2C mode (10-bit address, repeat, loopback or free format)";
            }
            if (p->i2c_phase != I2C_IDLE && p->i2c_phase != I2C_HOLD) {
                return "an I2C START during a transfer";
            }
            p->reg[I2CMDR] = (u16)(v & ~I2C_STT);
            p->reg[I2CSTR] = (u16)((p->reg[I2CSTR] | I2C_BB) & ~(I2C_ARDY | I2C_NACK));
            p->i2c_cnt = p->reg[I2CCNT] ? p->reg[I2CCNT] : 65536u;
            p->i2c_phase = I2C_ADDR;
            p->i2c_done = now + 10u * i2c_bit(p);
        } else if ((v & I2C_STP) && p->i2c_phase == I2C_HOLD) {
            i2c_stop(p, now);
        }
    }
    return 0;
}

/* I2CISRC: the code of the highest enabled flag set (AL 1, NACK 2, ARDY
 * 3, RRDY 4, XRDY 5); reading it clears AL and NACK [SPRU146D 5.6]. */
static u16 i2c_isrc(NgC5509 *p)
{
    u16 f = (u16)(p->reg[I2CSTR] & p->reg[I2CIER] & 0x1Fu), code;
    for (code = 1; code <= 5; code++) {
        if (f & (1u << (code - 1))) {
            if (code <= 2) {
                p->reg[I2CSTR] = (u16)(p->reg[I2CSTR] & ~(1u << (code - 1)));
            }
            return code;
        }
    }
    return 0;
}

static const int dma_vec[6] = { 18, 9, 20, 21, 14, 15 };

static u16 dma_base(int ch)
{
    return (u16)(0x0C00u + 0x20u * (unsigned)ch);
}

NG_PRINTF(3, 4)
static int dma_fail(NgC5509 *p, int ch, const char *fmt, ...)
{
    C5509Dma *d = &p->dma[ch];
    if (!p->failed) {
        va_list ap;
        int n = snprintf(p->why, sizeof p->why, "DMA channel %d: ", ch);
        va_start(ap, fmt);
        vsnprintf(p->why + n, sizeof p->why - (size_t)n, fmt, ap);
        va_end(ap);
        p->failed = 1;
    }
    d->running = 0;
    d->todo = 0;
    return 0;
}

static void dma_note(NgC5509 *p, int ch, u16 ev)
{
    u16 b = dma_base(ch);
    if (p->reg[b + 2] & ev) {
        p->reg[b + 3] |= ev;
        p->irq |= 1u << dma_vec[ch];
    }
}

/* Elements one event lets through: the rest of the frame with frame
 * synchronization, else one. */
static u32 dma_quota(const NgC5509 *p, int ch)
{
    const C5509Dma *d = &p->dma[ch];
    return (p->reg[dma_base(ch) + 1] & DMA_CCR_FS) ? d->elem_left : 1;
}

static void dma_serve(NgC5509 *p, int ch, u64 at)
{
    C5509Dma *d = &p->dma[ch];
    if (d->running && !d->endprog && !d->todo && d->sync) {
        d->todo = dma_quota(p, ch);
        d->due = at + DMA_ELEMENT_CYCLES;
    }
}

/* Copy the configuration registers to the working registers. */
static int dma_load(NgC5509 *p, int ch, u64 at)
{
    C5509Dma *d = &p->dma[ch];
    u16 b = dma_base(ch), csdp = p->reg[b];
    int sport = (csdp >> 2) & 15, dport = (csdp >> 9) & 15, enh = p->reg[DMA_GSCR] & 1;
    d->csdp = csdp;
    d->src = ((u32)(p->reg[b + 5] & (sport == 3 ? 1 : 0xFF)) << 16) | p->reg[b + 4];
    d->dst = ((u32)(p->reg[b + 7] & (dport == 3 ? 1 : 0xFF)) << 16) | p->reg[b + 6];
    d->cen = d->elem_left = p->reg[b + 8];
    d->frame_left = p->reg[b + 9];
    d->sfi = (s16)p->reg[b + 10];
    d->sei = (s16)p->reg[b + 11];
    d->dei = enh ? (s16)p->reg[b + 14] : d->sei;
    d->dfi = enh ? (s16)p->reg[b + 15] : d->sfi;
    d->endprog = 0;
    d->drop = 0;
    p->reg[b + 1] = (u16)(p->reg[b + 1] & ~DMA_CCR_ENDPROG);
    d->running = 1;
    d->todo = 0;
    if (!d->elem_left || !d->frame_left) {
        return dma_fail(p, ch, "a block of no elements or no frames not modelled");
    }
    if ((csdp & 3) != 1 && (csdp & 3) != 2) {
        return dma_fail(p, ch, "%s (DMA_CSDP %04X) not modelled",
                        (csdp & 3) ? "a reserved data type" : "8-bit elements", (unsigned)csdp);
    }
    if (sport > 3 || dport > 3) {
        return dma_fail(p, ch, "a reserved port (DMA_CSDP %04X) not modelled", (unsigned)csdp);
    }
    if (!(p->reg[b + 1] & 0x1F)) {
        d->todo = DMA_ALL;
        d->due = at + DMA_ELEMENT_CYCLES;
    }
    dma_serve(p, ch, at);
    return 1;
}

static void dma_stop(NgC5509 *p, int ch)
{
    C5509Dma *d = &p->dma[ch];
    d->running = 0;
    d->todo = 0;
    d->endprog = 0;
    p->reg[dma_base(ch) + 1] = (u16)(p->reg[dma_base(ch) + 1] & ~DMA_CCR_EN);
}

/* A synchronization event (DMA_CCR SYNC code) at cycle at. */
static void dma_event(NgC5509 *p, int sync, u64 at)
{
    int ch;
    for (ch = 0; ch < 6; ch++) {
        C5509Dma *d = &p->dma[ch];
        u16 b = dma_base(ch);
        if ((p->reg[b + 1] & 0x1F) != sync) {
            continue;
        }
        if (d->sync && d->running) {
            d->drop = 1; /* the previous one is not served yet [SPRU587E 10.3] */
            continue;
        }
        d->sync = 1; /* latched while the channel is off [SPRU587E 10] */
        p->reg[b + 3] |= DMA_CSR_SYNC;
        dma_serve(p, ch, at);
    }
}

/* One port access of a 16-bit word at byte address a. */
static int dma_access(NgC5509 *p, int ch, int port, u32 a, u16 *v, int write, u64 at)
{
    if (port == 3) {
        u16 io = (u16)(a >> 1);
        u8 per = p->periph[io];
        char why[160];
        int r;
        if (per == C5509_NONE || per == C5509_TIMER || per == C5509_EMIF || per == C5509_CLKGEN ||
            per == C5509_DMA || per == C5509_EBSR) {
            return dma_fail(p, ch, "access to port %04X, which the DMA cannot reach, not modelled",
                            (unsigned)io);
        }
        r = write ? c5509_write(p, io, *v, at, why, (int)sizeof why)
                  : c5509_read(p, io, at, v, why, (int)sizeof why);
        if (r != C5509_OK) {
            return dma_fail(p, ch, "%s", why);
        }
        return 1;
    }
    if (port == 1 ? a >= 0x10000 : port == 0 ? a < 0x10000 || a >= 0x40000
                                             : a < 0x40000) {
        return dma_fail(p, ch, "byte address %06X not on its port (a time-out) not modelled",
                        (unsigned)a);
    }
    if (a < 0xC0) {
        return dma_fail(p, ch, "access to the CPU's register at byte %06X not modelled",
                        (unsigned)a);
    }
    if (!(write ? p->mem_write && p->mem_write(p->mem_ctx, a >> 1, *v)
                : p->mem_read && p->mem_read(p->mem_ctx, a >> 1, v))) {
        return dma_fail(p, ch, "byte address %06X outside the modelled memory", (unsigned)a);
    }
    return 1;
}

/* The address after an element [SPRU587E 8, Table 10]: the indexes count
 * from the element's last byte. */
static u32 dma_next(u32 a, int mode, int size, s16 ei, s16 fi, int frame_end, u32 mask)
{
    s32 step;
    switch (mode) {
    case 0:
        return a;
    case 1:
        return (a + (u32)size) & mask;
    case 2:
        step = size - 1 + ei;
        break;
    default:
        step = size - 1 + (frame_end ? fi : ei);
        break;
    }
    return (a + (u32)step) & mask;
}

static void dma_element(NgC5509 *p, int ch)
{
    C5509Dma *d = &p->dma[ch];
    u16 b = dma_base(ch), ccr = p->reg[b + 1], buf[2];
    int size = (d->csdp & 3) == 2 ? 4 : 2, k, frame_end, done;
    int sport = (d->csdp >> 2) & 15, dport = (d->csdp >> 9) & 15;
    u64 at = d->due;
    if ((d->src | d->dst) & (u32)(size - 1)) {
        dma_fail(p, ch, "unaligned element at byte %06X not modelled",
                 (unsigned)((d->src & (u32)(size - 1)) ? d->src : d->dst));
        return;
    }
    if (d->elem_left == d->cen && d->frame_left == 1) {
        dma_note(p, ch, DMA_LAST); /* the last frame starts */
    }
    for (k = 0; k < size / 2; k++) {
        if (!dma_access(p, ch, sport, d->src + 2u * (u32)k, &buf[k], 0, at)) {
            return;
        }
    }
    d->sync = 0; /* cleared by the first read [SPRU587E 10.2] */
    p->reg[b + 3] = (u16)(p->reg[b + 3] & ~DMA_CSR_SYNC);
    for (k = 0; k < size / 2; k++) {
        if (!dma_access(p, ch, dport, d->dst + 2u * (u32)k, &buf[k], 1, at)) {
            return;
        }
    }
    d->elem_left--;
    frame_end = d->elem_left == 0;
    d->src = dma_next(d->src, (ccr >> 12) & 3, size, d->sei, d->sfi, frame_end,
                      sport == 3 ? 0x1FFFFu : 0xFFFFFFu);
    d->dst = dma_next(d->dst, (ccr >> 14) & 3, size, d->dei, d->dfi, frame_end,
                      dport == 3 ? 0x1FFFFu : 0xFFFFFFu);
    p->reg[b + 12] = (u16)d->src;
    p->reg[b + 13] = (u16)d->dst;
    done = d->cen - d->elem_left;
    if (done > d->elem_left && done - 1 <= d->elem_left + 1) {
        dma_note(p, ch, DMA_HALF); /* more moved than left [SPRU587E Table 5] */
    }
    if (d->todo != DMA_ALL) {
        d->todo--;
    }
    d->due = at + DMA_ELEMENT_CYCLES;
    if (frame_end) {
        dma_note(p, ch, DMA_FRAME);
        if (d->todo != DMA_ALL) {
            d->todo = 0;
        }
        if (--d->frame_left == 0) {
            dma_note(p, ch, DMA_BLOCK);
            ccr = p->reg[b + 1];
            if (!(ccr & DMA_CCR_AUTOINIT)) {
                dma_stop(p, ch);
            } else if ((ccr & DMA_CCR_REPEAT) || (ccr & DMA_CCR_ENDPROG)) {
                dma_load(p, ch, at);
            } else {
                d->endprog = 1;
                d->todo = 0;
            }
        } else {
            d->elem_left = d->cen;
        }
    }
    if (d->drop) {
        dma_note(p, ch, DMA_DROP);
        dma_stop(p, ch); /* after the current element [SPRU587E 10.3] */
        return;
    }
    dma_serve(p, ch, at);
}

/* The channel whose next element is due first, -1 for none. */
static int dma_next_channel(const NgC5509 *p)
{
    int ch, best = -1;
    for (ch = 0; ch < 6; ch++) {
        const C5509Dma *d = &p->dma[ch];
        if (d->running && d->todo && (best < 0 || d->due < p->dma[best].due)) {
            best = ch;
        }
    }
    return best;
}

/* ---- McBSP transmitters ---- */

#define SPCR2_XRST   (1u << 0)
#define SPCR2_XRDY   (1u << 1)
#define SPCR2_XEMPTY (1u << 2) /* 0: empty */

static const int xevt_sync[3] = { 2, 6, 10 }; /* SPRS205K Table 3-4 */
static const int xint_vec[3] = { 17, 7, 13 }; /* SPRS205K Table 3-40 */

static u16 mcbsp_base(int n)
{
    return (u16)(0x2800u + 0x400u * (unsigned)n);
}

static const int revt_sync[3] = { 1, 5, 9 }; /* SPRS205K Table 3-4 */
static const int rint_vec[3] = { 5, 6, 12 }; /* SPRS205K Table 3-40 */
static const u8 wdlen_bits[8] = { 8, 12, 16, 20, 24, 32, 32, 32 };

/* CPU cycles a clock of the sample rate generator takes: CLKSM = 1 and
 * SCLKME = 0 select the McBSP internal input clock, the CPU clock on the
 * 5509 [SPRU592E Table 3-2]; 0 while it is in reset or clocked from a
 * pin. */
static u32 mcbsp_srg(const NgC5509 *p, int n)
{
    u16 b = mcbsp_base(n);
    if (!(p->reg[b + 4] & 0x40) || !(p->reg[b + 0x0A] & 0x2000) || (p->reg[b + 0x12] & 0x80)) {
        return 0;
    }
    return (u32)(p->reg[b + 0x0B] & 0xFF) + 1u;
}

/* CPU cycles a transmit clock takes: the sample rate generator's (CLKXM
 * 1) or the CLKX pin's (clkx_hz); 0 for none. */
static u32 mcbsp_xclk(const NgC5509 *p, int n)
{
    u32 hz = p->clkx_hz[n];
    if (p->reg[mcbsp_base(n) + 0x12] & 0x200) {
        return mcbsp_srg(p, n);
    }
    return hz ? (c5509_cpu_hz(p) + hz / 2) / hz : 0;
}

u32 c5509_mcbsp_rclk(const NgC5509 *p, int n)
{
    if (!(p->reg[mcbsp_base(n) + 5] & 1) || !(p->reg[mcbsp_base(n) + 0x12] & 0x100)) {
        return 0; /* in reset, or clocked from the CLKR pin: not modelled */
    }
    return mcbsp_srg(p, n);
}

/* XRDY set: XEVT to the DMA and, with XINTM = 0, XINT [SPRU592E 4.4.2]. */
static void mcbsp_xrdy(NgC5509 *p, int n, u64 at)
{
    u16 spcr2 = (u16)(mcbsp_base(n) + 4);
    p->reg[spcr2] |= SPCR2_XRDY;
    if (!((p->reg[spcr2] >> 4) & 3)) {
        p->irq |= 1u << xint_vec[n];
    }
    dma_event(p, xevt_sync[n], at);
}

/* Bits a word takes on DX: XWDLEN1, plus XDATDLY for a one-word frame
 * [SPRU592E 12.4]; one phase only. */
static u32 mcbsp_xbits(const NgC5509 *p, int n)
{
    u16 b = mcbsp_base(n), xcr1 = p->reg[b + 9], xcr2 = p->reg[b + 8];
    u32 bits = wdlen_bits[(xcr1 >> 5) & 7];
    return bits + (((xcr1 >> 8) & 0x7F) ? 0u : (u32)(xcr2 & 3));
}

/* ---- frame syncs from the device on the other end ----
 *
 * The device drives the bit clock and a frame sync every fs_bclks bit
 * clocks. A frame of a single phase holds FRLEN1 + 1 words of WDLEN1
 * bits, the first DATDLY bit clocks after the frame sync [SPRU592E 3.4];
 * slot s is word s % words of frame s / words, counted from fs_at. */

static int fs_drives(const NgC5509 *p, int n, int rx)
{
    u16 pcr = p->reg[mcbsp_base(n) + 0x12];
    return p->fs_bclks[n] && !(pcr & (rx ? 0x400u : 0x800u)); /* FSRM, FSXM */
}

/* Words a frame holds, the bits of each and the data delay: from
 * RCR1/RCR2 (rx) or XCR1/XCR2. */
static void fs_format(const NgC5509 *p, int n, int rx, u32 *words, u32 *bits, u32 *delay)
{
    u16 b = mcbsp_base(n), cr1 = p->reg[b + (rx ? 7 : 9)], cr2 = p->reg[b + (rx ? 6 : 8)];
    *words = ((cr1 >> 8) & 0x7Fu) + 1u;
    *bits = wdlen_bits[(cr1 >> 5) & 7];
    *delay = cr2 & 3u;
}

/* The cycle of bit clock k after fs_at. */
static u64 fs_time(const NgC5509 *p, int n, u64 k)
{
    u64 hz = c5509_cpu_hz(p), bclk = p->fs_bclk_hz[n];
    return p->fs_at[n] + k / bclk * hz + (k % bclk) * hz / bclk;
}

/* The first bit clock at or after cycle at. */
static u64 fs_bclk_at(const NgC5509 *p, int n, u64 at)
{
    u64 hz = c5509_cpu_hz(p), bclk = p->fs_bclk_hz[n], d;
    if (at <= p->fs_at[n]) {
        return 0;
    }
    d = at - p->fs_at[n];
    return d / hz * bclk + ((d % hz) * bclk + hz - 1u) / hz;
}

/* The bit clock slot s starts at. */
static u64 fs_slot_start(const NgC5509 *p, int n, int rx, u64 s)
{
    u32 words, bits, delay;
    fs_format(p, n, rx, &words, &bits, &delay);
    return s / words * p->fs_bclks[n] + delay + s % words * bits;
}

/* The first slot starting at or after cycle at. */
static u64 fs_slot_after(const NgC5509 *p, int n, int rx, u64 at)
{
    u32 words, bits, delay;
    u64 k = fs_bclk_at(p, n, at), s;
    fs_format(p, n, rx, &words, &bits, &delay);
    s = k / p->fs_bclks[n] * words;
    while (fs_slot_start(p, n, rx, s) < k) {
        s++;
    }
    return s;
}

/* The cycle slot s's last bit is in. */
static u64 fs_slot_end(const NgC5509 *p, int n, int rx, u64 s)
{
    u32 words, bits, delay;
    fs_format(p, n, rx, &words, &bits, &delay);
    return fs_time(p, n, fs_slot_start(p, n, rx, s) + bits);
}

/* The shift register's word goes out in the next slot that starts after
 * cycle at and after the slots already used [HYP: a slot with no word
 * ready is skipped; the chip would send the last word again]. */
static void fs_tx_slot(NgC5509 *p, int n, u64 at)
{
    u32 words, bits, delay;
    u64 s = fs_slot_after(p, n, 0, at);
    if (s < p->xslot[n]) {
        s = p->xslot[n];
    }
    fs_format(p, n, 0, &words, &bits, &delay);
    p->xslot[n] = s + 1u;
    p->xsr_slot[n] = (u8)(s % words);
    p->xsr_done[n] = fs_slot_end(p, n, 0, s);
}

void c5509_mcbsp_frames(NgC5509 *p, int n, u32 bclk_hz, u32 bclks, u64 at)
{
    p->fs_bclk_hz[n] = bclks ? bclk_hz : 0;
    p->fs_bclks[n] = bclk_hz ? bclks : 0;
    p->fs_at[n] = at;
    p->xslot[n] = 0;
    p->rx_fs_on[n] = 0;
    p->rslot_end[n] = 0;
    p->clkx_hz[n] = p->fs_bclks[n] ? bclk_hz : 0;
    if (p->xsr_full[n] && fs_drives(p, n, 0)) {
        fs_tx_slot(p, n, at);
    }
}

/* DXR to XSR [SPRU592E 4.5]: the shift register takes DXR2:DXR1 (more
 * than 16 bits) or DXR1, and DXR is free again. */
static void mcbsp_load(NgC5509 *p, int n, u64 at)
{
    u16 b = mcbsp_base(n);
    u32 bits = wdlen_bits[(p->reg[b + 9] >> 5) & 7], clk = mcbsp_xclk(p, n);
    p->xsr[n] = bits > 16 ? ((u32)p->reg[b + 2] << 16 | p->reg[b + 3]) : p->reg[b + 3];
    if (bits < 32) {
        p->xsr[n] &= (1u << bits) - 1u;
    }
    p->xsr_full[n] = 1;
    p->xsr_slot[n] = 0;
    p->xsr_done[n] = clk ? at + (u64)clk * mcbsp_xbits(p, n) : 0;
    if (fs_drives(p, n, 0)) {
        fs_tx_slot(p, n, at);
    }
    p->reg[b + 4] |= SPCR2_XEMPTY;
    mcbsp_xrdy(p, n, at);
}

/* DXR1 written: an empty shift register takes the word at once [HYP: no
 * clock edge needed]; otherwise it waits in DXR. */
static void mcbsp_dxr1(NgC5509 *p, int n, u64 at)
{
    u16 spcr2 = (u16)(mcbsp_base(n) + 4);
    if (!(p->reg[spcr2] & SPCR2_XRST)) {
        return;
    }
    p->reg[spcr2] = (u16)(p->reg[spcr2] & ~SPCR2_XRDY);
    if (!p->xsr_full[n]) {
        mcbsp_load(p, n, at);
    }
}

/* A word waiting in a shift register for a clock starts once there is
 * one. */
static void mcbsp_tx_clock(NgC5509 *p, u64 now)
{
    int n;
    for (n = 0; n < 3; n++) {
        if (p->xsr_full[n] && !p->xsr_done[n] && fs_drives(p, n, 0)) {
            fs_tx_slot(p, n, now);
        } else if (p->xsr_full[n] && !p->xsr_done[n] && mcbsp_xclk(p, n)) {
            p->xsr_done[n] = now + (u64)mcbsp_xclk(p, n) * mcbsp_xbits(p, n);
        }
    }
}

/* Shift out what is due by cycle now: each word goes to the output queue
 * and the next one in DXR follows; with none, XEMPTY reads 0. */
static void mcbsp_tx_run(NgC5509 *p, u64 now)
{
    int n;
    for (n = 0; n < 3; n++) {
        u16 spcr2 = (u16)(mcbsp_base(n) + 4);
        while (p->xsr_full[n] && p->xsr_done[n] && p->xsr_done[n] <= now) {
            u64 at = p->xsr_done[n];
            if (p->tx_n < 64) {
                int i = (p->tx_head + p->tx_n++) & 63;
                p->tx_word[i] = p->xsr[n];
                p->tx_port[i] = (u8)n;
                p->tx_slot[i] = p->xsr_slot[n];
            }
            p->xsr_full[n] = 0;
            p->xsr_done[n] = 0;
            if (!(p->reg[spcr2] & SPCR2_XRDY)) {
                mcbsp_load(p, n, at); /* the word waiting in DXR */
            } else {
                p->reg[spcr2] = (u16)(p->reg[spcr2] & ~SPCR2_XEMPTY);
            }
        }
    }
}

int c5509_mcbsp_take(NgC5509 *p, int *port, u32 *word, int *slot)
{
    if (!p->tx_n) {
        return 0;
    }
    *port = p->tx_port[p->tx_head];
    *word = p->tx_word[p->tx_head];
    if (slot) {
        *slot = p->tx_slot[p->tx_head];
    }
    p->tx_head = (u8)((p->tx_head + 1) & 63);
    p->tx_n--;
    return 1;
}

int c5509_mcbsp_receive(NgC5509 *p, int n, u64 at, u16 word)
{
    int i;
    if (p->rx_n >= C5509_RXQ) {
        return 0;
    }
    i = (p->rx_head + p->rx_n++) % C5509_RXQ;
    p->rx_at[i] = at;
    p->rx_word[i] = word;
    p->rx_port[i] = (u8)n;
    return 1;
}

/* Words received by cycle now go to DRR1: RRDY, REVT and, with RINTM =
 * 0, RINT [SPRU592E 4.3]. A word that finds RRDY still set overwrites
 * DRR1 and sets RFULL [HYP: the chip keeps it in RBR]; a receiver in
 * reset drops it. */
static void mcbsp_rx_word(NgC5509 *p, int n, u16 w, u64 at)
{
    u16 b = mcbsp_base(n), spcr1 = p->reg[b + 5];
    if (!(spcr1 & 1)) {
        return;
    }
    if (spcr1 & 2) {
        p->reg[b + 5] |= 4;
    }
    p->reg[b + 1] = w;
    p->reg[b + 5] |= 2;
    if (!((p->reg[b + 5] >> 4) & 3)) {
        p->irq |= 1u << rint_vec[n];
    }
    dma_event(p, revt_sync[n], at);
}

static void mcbsp_rx_run(NgC5509 *p, u64 now)
{
    while (p->rx_n && p->rx_at[p->rx_head] <= now) {
        int n = p->rx_port[p->rx_head];
        u64 at = p->rx_at[p->rx_head];
        u16 w = p->rx_word[p->rx_head];
        p->rx_head = (u16)((p->rx_head + 1) % C5509_RXQ);
        p->rx_n--;
        mcbsp_rx_word(p, n, w, at);
    }
}

/* A receiver out of reset on the device's frame syncs takes a word at the
 * end of each of its slots: 0 [HYP: the device's data is not modelled;
 * the codec's ADC output]. It starts with the first slot after it is
 * seen out of reset. */
static void fs_rx_check(NgC5509 *p, u64 now)
{
    int n;
    for (n = 0; n < 3; n++) {
        int on = fs_drives(p, n, 1) && (p->reg[mcbsp_base(n) + 5] & 1);
        if (on && !p->rx_fs_on[n]) {
            p->rslot[n] = fs_slot_after(p, n, 1, now);
            p->rslot_end[n] = 0;
        }
        p->rx_fs_on[n] = (u8)on;
    }
}

static u64 fs_rx_due(NgC5509 *p, int n)
{
    if (!p->rslot_end[n]) {
        p->rslot_end[n] = fs_slot_end(p, n, 1, p->rslot[n]);
    }
    return p->rslot_end[n];
}

static void fs_rx_run(NgC5509 *p, int n)
{
    mcbsp_rx_word(p, n, 0, fs_rx_due(p, n));
    p->rslot[n]++;
    p->rslot_end[n] = 0;
}

/* What McBSP n would do that is not modelled: a receiver on its own
 * clock and frame sync (it would sample a DR pin no device drives; words
 * from a device come through c5509_mcbsp_receive), digital loopback, a
 * two-phase frame [SPRU592E 3]. PCR: CLKRM 8, FSRM 10; SPCR1: DLB 15.
 * Returns it, NULL for nothing. */
static const char *mcbsp_shifts(const NgC5509 *p, int n)
{
    u16 b = mcbsp_base(n), spcr1 = p->reg[b + 5], spcr2 = p->reg[b + 4];
    u16 pcr = p->reg[b + 0x12];
    int grst = (spcr2 >> 6) & 1, fsg = grst && ((spcr2 >> 7) & 1);
    int rx_clk = (pcr >> 8) & 1 ? grst : 0, rx_fs = (pcr >> 10) & 1 ? fsg : 0;
    if (spcr1 & 0x8000) {
        return "a McBSP in digital loopback";
    }
    if ((spcr1 & 1) && rx_clk && rx_fs) {
        return "a McBSP receiving on its own clock and frame sync";
    }
    if (((spcr2 & 1) && (p->reg[b + 8] & 0x8000)) || ((spcr1 & 1) && (p->reg[b + 6] & 0x8000))) {
        return "a two-phase McBSP frame";
    }
    return NULL;
}

/* A CPU write to a DMA register (already stored). */
static void dma_write(NgC5509 *p, u16 port, u16 old, u64 now)
{
    int ch = (port - 0x0C00) >> 5, off = port & 0x1F;
    u16 v = p->reg[port];
    if (port >= 0x0E00) {
        return;
    }
    switch (off) {
    case 1:
        if (!(old & DMA_CCR_EN) && (v & DMA_CCR_EN)) {
            dma_load(p, ch, now);
        } else if ((old & DMA_CCR_EN) && !(v & DMA_CCR_EN)) {
            dma_stop(p, ch);
        } else if (p->dma[ch].endprog && (v & DMA_CCR_ENDPROG)) {
            dma_load(p, ch, now);
        }
        break;
    case 2:
        p->reg[port] = (u16)(v & 0x3F);
        break;
    case 3: /* DMA_CSR: read only */
        p->reg[port] = old;
        break;
    default:
        break;
    }
}

/* The next McBSP, I2C or DMA event: its cycle (U64 max for none) and
 * *what: 0 a word received, 1 a word shifted out, 2 a DMA element, 3 an
 * I2C step, 4-6 a word McBSP 0-2 receives in a frame slot. */
static u64 event_at(NgC5509 *p, int *what)
{
    u64 at = ~(u64)0;
    int n, ch = dma_next_channel(p);
    *what = 2;
    if (ch >= 0) {
        at = p->dma[ch].due;
    }
    for (n = 0; n < 3; n++) {
        if (p->xsr_full[n] && p->xsr_done[n] && p->xsr_done[n] <= at) {
            at = p->xsr_done[n];
            *what = 1;
        }
    }
    if (p->rx_n && p->rx_at[p->rx_head] <= at) {
        at = p->rx_at[p->rx_head];
        *what = 0;
    }
    if (p->i2c_done && p->i2c_done <= at) {
        at = p->i2c_done;
        *what = 3;
    }
    for (n = 0; n < 3; n++) {
        if (p->rx_fs_on[n] && fs_rx_due(p, n) < at) {
            at = fs_rx_due(p, n);
            *what = 4 + n;
        }
    }
    return at;
}

/* --- MMC/SD controllers [SPRU593A] ----------------------------------- */

#define MMC_FCLK   0x00u
#define MMC_CTL    0x01u
#define MMC_CLK    0x02u
#define MMC_ST0    0x03u
#define MMC_ST1    0x04u
#define MMC_IE     0x05u
#define MMC_TOR    0x06u
#define MMC_BLEN   0x08u
#define MMC_NBLK   0x09u
#define MMC_NBLC   0x0Au
#define MMC_DRR    0x0Bu
#define MMC_CMD    0x0Du
#define MMC_ARGL   0x0Eu
#define MMC_ARGH   0x0Fu
#define MMC_RSP0   0x10u
#define MMC_RSVD   0x19u
#define MMC_CIDX   0x1Au
#define MMC_DATRST (1u << 0)
#define MMC_CMDRST (1u << 1)
#define MMC_WIDTH  (1u << 2)
#define MMC_DMAEN  (1u << 8)
#define MMC_CLKEN  (1u << 8)
#define ST0_DRRDY  (1u << 10)
#define ST0_DXRDY  (1u << 9)
#define ST0_TOUTRS (1u << 4)
#define ST0_TOUTRD (1u << 3)
#define ST0_RSPDNE (1u << 2)
#define ST0_BSYDNE (1u << 1)
#define ST0_DATDNE (1u << 0)
#define CMD_DCLR   (1u << 15)
#define CMD_INIT   (1u << 14)
#define CMD_DATA   (1u << 13)
#define CMD_STREAM (1u << 12)
#define CMD_WRITE  (1u << 11)
#define CMD_BSYEXP (1u << 8)

static const int mmc_vec[2] = { 7, 13 }; /* XINT1/MMCSD1, XINT2/MMCSD2: SPRS205K Table 3-40 */

static u16 mmc_base(int n)
{
    return n ? 0x4C00u : 0x4800u;
}

/* CPU cycles a bit on the CLK pin takes: the CPU clock divided by FDIV + 1
 * for the function clock, and that by 2 (CDIV + 1) [SPRU593A 1.4]. */
static u64 mmc_bit(const NgC5509 *p, int n)
{
    u16 b = mmc_base(n);
    u32 fdiv = p->reg[b + MMC_FCLK] & 0xFFu, cdiv = p->reg[b + MMC_CLK] & 0xFFu;
    return 2u * (u64)(fdiv + 1u) * (cdiv + 1u);
}

/* Sets MMCST0 bits; a bit going from 0 to 1 with its MMCIE bit set raises
 * the MMC interrupt [SPRU593A 1.5] while EBSR gives the serial port to the
 * MMC controller (mode 01, SPRS205K 3.5.1). */
static void mmc_raise(NgC5509 *p, int n, u16 bits)
{
    u16 b = mmc_base(n), now = (u16)(bits & ~p->reg[b + MMC_ST0]);
    p->reg[b + MMC_ST0] |= bits;
    if ((now & p->reg[b + MMC_IE]) && ((p->reg[0x6C00] >> (2 + 2 * n)) & 3) == 1) {
        p->irq |= 1u << mmc_vec[n];
    }
}

/* CMDRST and DATRST together reset the controller: every register but
 * MMCCTL to its default, the command in progress dropped [SPRU593A
 * 1.8.3]. DXRDY reads 1 once it has settled (SPRU593A Figure 5-4; the
 * data manual's 0100h is taken to be off by one bit). */
static void mmc_reset(NgC5509 *p, int n)
{
    int i;
    u16 b = mmc_base(n);
    for (i = 0; i < NREGS; i++) {
        if (regs[i].port >= b && regs[i].port < b + 0x20u && regs[i].port != b + MMC_CTL) {
            p->reg[regs[i].port] = regs[i].reset;
        }
    }
    p->reg[b + MMC_ST0] = ST0_DXRDY;
    p->mmc_done[n] = 0;
    p->mmc_rx[n] = p->mmc_rx_full[n] = 0;
    p->mmc_rx_at[n] = 0;
}

/* Clocks a 16-bit word of data takes on DAT0, or on DAT3-0 with WIDTH. */
static u64 mmc_word_bits(const NgC5509 *p, int n)
{
    return p->reg[mmc_base(n) + MMC_CTL] & MMC_WIDTH ? 4u : 16u;
}

/* A write to MMCCMD sends the command [SPRU593A 5.15]: 80 clocks first
 * with INIT, then the 48-bit command; a response follows 2 clocks later
 * (Ncr, [HYP]: the card's fastest) and takes 48 or 136 clocks, and sets
 * RSPDNE (with BSYEXP also BSYDNE: the card is not busy [HYP]); without a
 * response RSPDNE is set as the command has gone out. When no card
 * answers, TOUTRS is set MMCTOR clocks after the command (none with
 * MMCTOR = 0). With DATA a read follows the response: MMCNBLK blocks
 * (0: until the next command) of MMCBLEN bytes each, see mmc_rx_step. A
 * new command ends a read in progress. */
static const char *mmc_command(NgC5509 *p, int n, u64 now)
{
    u16 b = mmc_base(n), cmd = p->reg[b + MMC_CMD];
    unsigned fmt = (cmd >> 9) & 3u;
    u64 bit = mmc_bit(p, n), t = now + bit * ((cmd & CMD_INIT ? 80u : 0u) + 48u);
    int len;
    if (p->reg[b + MMC_CTL] & MMC_CMDRST) {
        return NULL; /* the CMD logic is held in reset */
    }
    if ((cmd & CMD_DATA) && (cmd & (CMD_WRITE | CMD_STREAM))) {
        return cmd & CMD_STREAM ? "an MMC stream transfer" : "an MMC write";
    }
    if ((cmd & CMD_DATA) && !(p->reg[b + MMC_BLEN] & 0x0FFFu)) {
        return "an MMC read with MMCBLEN 0";
    }
    p->mmc_rx[n] = p->mmc_rx_full[n] = 0;
    p->mmc_rx_at[n] = 0;
    if (cmd & CMD_DCLR) {
        p->reg[b + MMC_ST0] = (u16)((p->reg[b + MMC_ST0] & ~ST0_DRRDY) | ST0_DXRDY);
    }
    p->mmc_st[n] = ST0_RSPDNE;
    p->mmc_resp_len[n] = 0;
    {
        /* the card takes every command; a response only counts when one is expected */
        u32 arg = ((u32)p->reg[b + MMC_ARGH] << 16) | p->reg[b + MMC_ARGL];
        len = p->mmc_cmd ? p->mmc_cmd(p->mem_ctx, n, cmd & 0x3Fu, arg, p->mmc_resp[n]) : 0;
    }
    if (fmt) {
        if (len) {
            p->mmc_resp_len[n] = (u8)len;
            t += bit * (2u + (len > 6 ? 136u : 48u));
            if (cmd & CMD_BSYEXP) {
                p->mmc_st[n] |= ST0_BSYDNE;
            }
        } else if (p->reg[b + MMC_TOR] & 0xFFu) {
            t += bit * (p->reg[b + MMC_TOR] & 0xFFu);
            p->mmc_st[n] = ST0_TOUTRS;
        } else {
            t = 0; /* no time-out: it waits for ever */
        }
    }
    p->mmc_done[n] = t;
    if ((cmd & CMD_DATA) && fmt && p->mmc_resp_len[n]) {
        /* the start bit 2 clocks after the response (Nac [HYP]), the first word after it */
        p->mmc_rx[n] = 1;
        p->mmc_rx_left[n] = p->reg[b + MMC_BLEN] & 0x0FFFu;
        p->reg[b + MMC_NBLC] = p->reg[b + MMC_NBLK];
        p->mmc_rx_at[n] = t + bit * (3u + mmc_word_bits(p, n));
    }
    ng_log(NG_LOG_DEBUG, "adsp: MMC%d command %u (%04X%04X), %s", n + 1, (unsigned)(cmd & 0x3Fu),
           (unsigned)p->reg[b + MMC_ARGH], (unsigned)p->reg[b + MMC_ARGL],
           !fmt ? "no response" : p->mmc_resp_len[n] ? "answered"
                                                     : "no card answers");
    return NULL;
}

/* The command's end: the response into MMCCIDX and MMCRSP7 down
 * [SPRU593A Tables 5-19, 5-20], then the status. */
static void mmc_finish(NgC5509 *p, int n)
{
    u16 b = mmc_base(n);
    const u8 *r = p->mmc_resp[n];
    int len = p->mmc_resp_len[n], i;
    p->mmc_done[n] = 0;
    if (len) {
        p->reg[b + MMC_CIDX] = r[0];
        for (i = 0; 1 + 2 * i < len; i++) {
            u16 w = (u16)(r[1 + 2 * i] << 8);
            if (2 + 2 * i < len) {
                w |= r[2 + 2 * i];
            } else {
                w >>= 8; /* bits 7-0 go to the low half of MMCRSP5 */
            }
            p->reg[b + MMC_RSP0 + 7u - (unsigned)i] = w;
        }
    }
    mmc_raise(p, n, p->mmc_st[n]);
}

/* The next word of a read [SPRU593A 1.7]: two bytes into MMCDRR, the
 * first in the high half (a last odd byte in the low half), then DRRDY
 * and with DMAEN the receive event (the McBSP's REVT sync code, SPRS205K
 * Table 3-4). While MMCDRR is full the clock stops (DRFUL) until it is
 * read. After a block come its CRC and end bit (17 clocks); MMCNBLC
 * counts the blocks down, and the last one sets DATDNE. When the card has
 * no more data, TOUTRD is set [HYP: at once, not after MMCTOD]. */
static void mmc_rx_step(NgC5509 *p, int n, u64 now)
{
    u16 b = mmc_base(n);
    u64 bit = mmc_bit(p, n);
    u8 buf[2];
    int k, got;
    p->mmc_rx_at[n] = 0;
    if (p->mmc_rx[n] == 2) { /* the last block's CRC is in */
        p->mmc_rx[n] = 0;
        mmc_raise(p, n, ST0_DATDNE);
        return;
    }
    if (p->reg[b + MMC_ST0] & ST0_DRRDY) {
        p->mmc_rx_full[n] = 1;
        return;
    }
    k = p->mmc_rx_left[n] >= 2 ? 2 : 1;
    got = p->mmc_data ? p->mmc_data(p->mem_ctx, n, buf, k) : 0;
    if (got < k) {
        p->mmc_rx[n] = 0;
        mmc_raise(p, n, ST0_TOUTRD);
        ng_log(NG_LOG_DEBUG, "adsp: MMC%d read, the card sends no more data", n + 1);
        return;
    }
    p->reg[b + MMC_DRR] = k == 2 ? (u16)(buf[0] << 8 | buf[1]) : buf[0];
    mmc_raise(p, n, ST0_DRRDY);
    if (p->reg[b + MMC_CTL] & MMC_DMAEN) {
        dma_event(p, revt_sync[n + 1], now);
    }
    p->mmc_rx_left[n] -= (u32)k;
    if (p->mmc_rx_left[n]) {
        p->mmc_rx_at[n] = now + bit * mmc_word_bits(p, n);
        return;
    }
    if (p->reg[b + MMC_NBLK] && !--p->reg[b + MMC_NBLC]) {
        p->mmc_rx[n] = 2;
        p->mmc_rx_at[n] = now + bit * 17u;
        return;
    }
    p->mmc_rx_left[n] = p->reg[b + MMC_BLEN] & 0x0FFFu;
    p->mmc_rx_at[n] = now + bit * (17u + 3u + mmc_word_bits(p, n));
}

/* A read of an MMC register: MMCST0 clears on reading but for DRRDY and
 * DXRDY [SPRU593A 5.5]; MMCST1 shows DRFUL while a read waits on MMCDRR
 * and CLKSTP while the CLK pin is off; reading MMCDRR clears DRRDY and
 * lets a waiting read go on. */
static u16 mmc_read(NgC5509 *p, u16 port, u64 now)
{
    int n = port >= 0x4C00;
    u16 b = mmc_base(n), v = p->reg[port];
    if (port == b + MMC_ST0) {
        p->reg[port] &= ST0_DRRDY | ST0_DXRDY;
    } else if (port == b + MMC_ST1) {
        v = (u16)(p->mmc_rx_full[n] ? 8u | 2u : p->reg[b + MMC_CLK] & MMC_CLKEN ? 0u
                                                                                : 2u);
    } else if (port == b + MMC_DRR) {
        p->reg[b + MMC_ST0] = (u16)(p->reg[b + MMC_ST0] & ~ST0_DRRDY);
        if (p->mmc_rx_full[n]) {
            p->mmc_rx_full[n] = 0;
            p->mmc_rx_at[n] = now + mmc_bit(p, n) * mmc_word_bits(p, n);
        }
    }
    return v;
}

static const char *mmc_write(NgC5509 *p, u16 port, u16 v, u16 old, u64 now)
{
    int n = port >= 0x4C00;
    u16 b = mmc_base(n), off = (u16)(port - b);
    switch (off) {
    case MMC_CTL:
        p->reg[port] = (u16)(v & 0x0FFFu);
        if ((v & (MMC_CMDRST | MMC_DATRST)) == (MMC_CMDRST | MMC_DATRST)) {
            mmc_reset(p, n);
        } else if ((v & MMC_DATRST) && !(old & MMC_DATRST)) {
            p->reg[b + MMC_ST0] = (u16)((p->reg[b + MMC_ST0] & ~ST0_DRRDY) | ST0_DXRDY);
            p->mmc_rx[n] = p->mmc_rx_full[n] = 0; /* the DAT logic drops the read */
            p->mmc_rx_at[n] = 0;
        }
        if (v & 0x0E38u) {
            return "MMCCTL's reserved bits";
        }
        if (v & 0x00C0u) {
            return "DAT3 edge detection";
        }
        break;
    case MMC_ST0:
    case MMC_ST1:
    case MMC_NBLC:
        p->reg[port] = old; /* read only */
        break;
    case MMC_RSVD:
        p->reg[port] = 0; /* reserved: reads 0, takes writes [HYP] */
        break;
    case MMC_CMD:
        p->reg[port] = (u16)(v & 0xFF3Fu);
        return mmc_command(p, n, now);
    default:
        break;
    }
    return NULL;
}

/* The MMC controllers' commands and read words that are due by cycle now;
 * returns the cycles until the next one (U64 max for none). */
static u64 mmc_sync(NgC5509 *p, u64 now)
{
    u64 next = ~(u64)0;
    int n;
    for (n = 0; n < 2; n++) {
        if (p->mmc_done[n] && p->mmc_done[n] <= now) {
            mmc_finish(p, n);
        }
        while (p->mmc_rx_at[n] && p->mmc_rx_at[n] <= now && !p->mmc_done[n]) {
            mmc_rx_step(p, n, p->mmc_rx_at[n]);
        }
        if (p->mmc_done[n] && p->mmc_done[n] - now < next) {
            next = p->mmc_done[n] - now;
        }
        if (p->mmc_rx_at[n] && p->mmc_rx_at[n] > now && p->mmc_rx_at[n] - now < next) {
            next = p->mmc_rx_at[n] - now;
        }
    }
    return next;
}

u64 c5509_sync(NgC5509 *p, u64 now)
{
    u64 next = ~(u64)0;
    int t;
    clkmd_update(p, now);
    for (t = 0; t < 2; t++) {
        if (p->timer_due[t] <= now) {
            timer_count(p, t, now);
            p->timer_due[t] = timer_running(p, t) ? now + timer_left(p, t) : ~(u64)0;
        }
        if (p->timer_due[t] != ~(u64)0 && p->timer_due[t] - now < next) {
            next = p->timer_due[t] - now;
        }
    }
    mcbsp_tx_clock(p, now);
    fs_rx_check(p, now);
    /* the McBSPs' words and the DMA's elements, in time order */
    while (!p->failed) {
        u64 at = event_at(p, &t);
        if (at > now) {
            if (at != ~(u64)0 && at - now < next) {
                next = at - now;
            }
            break;
        }
        if (t == 0) {
            mcbsp_rx_run(p, at);
        } else if (t == 1) {
            mcbsp_tx_run(p, at);
        } else if (t == 3) {
            i2c_step(p, at);
        } else if (t >= 4) {
            fs_rx_run(p, t - 4);
        } else {
            dma_element(p, dma_next_channel(p));
        }
    }
    if (wd_running(p) && now >= p->wd_due) {
        wd_count(p, now); /* else a read brings them up to date */
    }
    if (wd_running(p) && p->wd_due - now < next) {
        next = p->wd_due - now;
    }
    if (p->lock_at && p->lock_at - now < next) {
        next = p->lock_at - now;
    }
    {
        u64 m = mmc_sync(p, now);
        if (m < next) {
            next = m;
        }
    }
    return next;
}

u32 c5509_take_irqs(NgC5509 *p)
{
    u32 v = p->irq;
    p->irq = 0;
    return v;
}

/* A write to timer t's registers (offset 0-3). */
static int timer_write(NgC5509 *p, int t, int off, u16 v, char *why, int whylen);

static int refuse(char *why, int whylen, const char *what, u16 port)
{
    const char *n = c5509_name(port);
    snprintf(why, (size_t)whylen, "%s (port %04X, %s) not modelled", what, (unsigned)port,
             n ? n : "?");
    return C5509_UNMODELLED;
}

static int modelled(u8 periph)
{
    switch (periph) {
    case C5509_IDLE:
    case C5509_EMIF:
    case C5509_DMA:
    case C5509_CLKGEN:
    case C5509_TIMER:
    case C5509_MCBSP:
    case C5509_GPIO:
    case C5509_I2C:
    case C5509_EBSR:
    case C5509_WDT:
    case C5509_MMC:
    case C5509_REVID:
        return 1;
    default:
        return 0;
    }
}

int c5509_read(NgC5509 *p, u16 port, u64 now, u16 *v, char *why, int whylen)
{
    u8 per = p->periph[port];
    if (per == C5509_NONE) {
        return C5509_NO_REGISTER;
    }
    if (!modelled(per) || (per == C5509_CLKGEN && port != CLKMD)) {
        *v = p->reg[port];
        return refuse(why, whylen, "read", port);
    }
    if (port == CLKMD) {
        clkmd_update(p, now);
    }
    if (per == C5509_TIMER) {
        timer_count(p, port >= 0x2400, now);
    }
    if (per == C5509_WDT) {
        wd_count(p, now);
    }
    if (per == C5509_MMC) {
        mmc_sync(p, now);
    }
    if (port == I2CISRC) {
        p->reg[port] = i2c_isrc(p);
    }
    *v = per == C5509_MMC ? mmc_read(p, port, now) : p->reg[port];
    if (port == 0x3401) { /* IODATA: inputs read the pins' levels */
        *v = (u16)((*v & p->reg[0x3400]) | (p->gpio_pins & ~p->reg[0x3400] & 0xFFu));
    }
    if (per == C5509_MCBSP && (port & 0xFF) == 1) {
        p->reg[port + 4] = (u16)(p->reg[port + 4] & ~6u); /* DRR1 read: RRDY, RFULL off */
    }
    if (per == C5509_DMA && port < 0x0E00 && (port & 0x1F) == 3) {
        p->reg[port] &= DMA_CSR_SYNC; /* a read clears the event bits [SPRU587E 14.5] */
    }
    return C5509_OK;
}

int c5509_write(NgC5509 *p, u16 port, u16 v, u64 now, char *why, int whylen)
{
    u8 per = p->periph[port];
    u16 old;
    if (per == C5509_NONE) {
        return C5509_NO_REGISTER;
    }
    if (per == C5509_CLKGEN || per == C5509_MCBSP) {
        memset(p->rslot_end, 0, sizeof p->rslot_end); /* they may move the slots */
    }
    if (!modelled(per) || (per == C5509_CLKGEN && port != CLKMD)) {
        p->reg[port] = v;
        return refuse(why, whylen, "write", port);
    }
    if (port == CLKMD) {
        /* bit 15 reads 0; LOCK and BREAKLN are read only */
        u16 keep = (u16)(p->reg[CLKMD] & (CLKMD_LOCK | CLKMD_BRKLN));
        v = (u16)((v & 0x7FFC) | keep);
        if (v & CLKMD_PLLEN) {
            /* (re)start the phase-locking sequence in bypass mode */
            v = (u16)(v & ~CLKMD_LOCK);
            p->lock_at = now + (u64)C5509_CLKIN_HZ / bypass_div(v) / 1000000u * LOCK_US;
            if (!p->lock_at) {
                p->lock_at = 1;
            }
        } else {
            v = (u16)(v & ~CLKMD_LOCK);
            p->lock_at = 0;
        }
        p->reg[CLKMD] = v;
        return C5509_OK;
    }
    if (per == C5509_TIMER) {
        int t = port >= 0x2400;
        timer_count(p, t, now);
        p->timer_due[t] = 0;
        return timer_write(p, t, port & 3, v, why, whylen);
    }
    old = p->reg[port];
    p->reg[port] = v;
    switch (per) {
    case C5509_DMA:
        dma_write(p, port, old, now);
        if (p->failed) {
            p->failed = 0;
            snprintf(why, (size_t)whylen, "%s", p->why);
            return C5509_UNMODELLED;
        }
        break;
    case C5509_MCBSP:
    {
        /* SPCR1: RRDY, RFULL (1, 2) read only, RRST bit 0; SPCR2: XRDY,
         * XEMPTY (1, 2) read only, XRST bit 0, GRST bit 6, FRST bit 7
         * [SPRU592E 12] */
        int n = (port - 0x2800) >> 10, off = port & 0xFF;
        if (off == 5) {
            /* the receiver can leave reset: its clock is the pin or the
             * sample rate generator, which is refused, so it waits */
            p->reg[port] = (u16)((v & ~6u) | (old & 6u));
        } else if (off == 4) {
            p->reg[port] = (u16)((v & ~6u) | (old & 6u));
            if (!(old & SPCR2_XRST) && (v & SPCR2_XRST)) {
                /* out of reset: ready and empty [SPRU592E 4.5] */
                p->xsr_full[n] = 0;
                p->reg[port] = (u16)(p->reg[port] & ~SPCR2_XEMPTY);
                mcbsp_xrdy(p, n, now);
            } else if (!(v & SPCR2_XRST)) {
                p->xsr_full[n] = 0;
                p->xsr_done[n] = 0;
                p->reg[port] = (u16)(p->reg[port] & ~(SPCR2_XRDY | SPCR2_XEMPTY));
            }
        } else if (off == 3) {
            mcbsp_dxr1(p, n, now);
        }
        if (mcbsp_shifts(p, n)) {
            return refuse(why, whylen, mcbsp_shifts(p, n), port);
        }
        break;
    }
    case C5509_WDT:
    {
        const char *no;
        wd_count(p, now);
        no = wd_write(p, port, v, old, now);
        if (no) {
            return refuse(why, whylen, no, port);
        }
        break;
    }
    case C5509_REVID:
        p->reg[port] = old; /* read only */
        break;
    case C5509_MMC:
    {
        const char *no = mmc_write(p, port, v, old, now);
        if (no) {
            return refuse(why, whylen, no, port);
        }
        break;
    }
    case C5509_I2C:
    {
        const char *no = i2c_write(p, port, v, old, now);
        if (no) {
            return refuse(why, whylen, no, port);
        }
        break;
    }
    default:
        break;
    }
    return C5509_OK;
}

static int timer_write(NgC5509 *p, int t, int off, u16 v, char *why, int whylen)
{
    u16 b = timer_base[t];
    switch (off) {
    case 0: /* TIM: read only */
        return C5509_OK;
    case 1:
        p->reg[b + 1] = v;
        break;
    case 2:
        /* INTEXT and ERRTIM (14, 13) and bit 0 are read only */
        p->reg[b + 2] = (u16)((v & 0x9FFE) | (p->reg[b + 2] & 0x6001));
        break;
    default: /* PRSC: TDDR only */
        p->reg[b + 3] = (u16)((p->reg[b + 3] & 0x03C0) | (v & 15));
        break;
    }
    if (p->reg[b + 2] & TCR_TLB) {
        timer_load(p, t);
    }
    if (timer_running(p, t)) {
        if (!(p->reg[b + 2] & TCR_ARB)) {
            return refuse(why, whylen, "a timer without auto-reload", (u16)(b + 2));
        }
        if (((p->reg[b + 2] >> 11) & 3) == 3) {
            return refuse(why, whylen, "a timer clocked from its pin", (u16)(b + 2));
        }
    }
    return C5509_OK;
}

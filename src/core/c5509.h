/* The audio DSP's peripherals: the I/O space of TI's C5509 (the DA250 is
 * in its package and its firmware uses its ports, see docs/HARDWARE.md).
 *
 * Every register the C5509A data manual lists (SPRS205K Tables 3-22 to
 * 3-39) exists with its reset value. What is modelled beyond plain
 * registers is listed in c5509.c; an access that would start something not
 * modelled (a serial port clock, an I2C transfer) is refused with the
 * reason, as the rest of the emulator's strict mode does. */
#ifndef NG_C5509_H
#define NG_C5509_H

#include "ng_types.h"

enum
{
    C5509_NONE = 0,
    C5509_IDLE,
    C5509_EMIF,
    C5509_DMA,
    C5509_RTC,
    C5509_CLKGEN,
    C5509_TIMER,
    C5509_MCBSP,
    C5509_GPIO,
    C5509_REVID,
    C5509_I2C,
    C5509_WDT,
    C5509_MMC,
    C5509_USB,
    C5509_ADC,
    C5509_EBSR
};

#define C5509_CLKIN_HZ 12000000u /* the 12.000 MHz crystal next to the DSP [board] */

/* The DMA controller's access to data space, by word address; 0 when
 * nothing answers there. */
typedef int (*C5509MemRead)(void *ctx, u32 word, u16 *v);
typedef int (*C5509MemWrite)(void *ctx, u32 word, u16 v);
/* A byte the I2C master sends to the device at 7-bit address sar (byte -1
 * for the address byte itself, a write): 1 if the device acknowledges. */
typedef int (*C5509I2cByte)(void *ctx, u16 sar, int byte);
/* A command MMC controller n (0: MMC/SD1, 1: MMC/SD2) sends on its pins:
 * the card's response (index byte first, 6 bytes for R1/R3, 17 for R2)
 * into resp; returns its length, 0 when no card answers. */
typedef int (*C5509MmcCmd)(void *ctx, int n, unsigned idx, u32 arg, u8 resp[17]);
/* Up to len bytes of the data a card sends to MMC controller n after a
 * read command, into buf; returns how many it has (0: none). */
typedef int (*C5509MmcData)(void *ctx, int n, u8 *buf, int len);

/* A DMA channel's working registers [SPRU587E 2]. */
#define C5509_RXQ 1024 /* words on their way to the McBSP receivers */

typedef struct C5509Dma
{
    u32 src, dst;           /* byte addresses */
    u16 csdp, cen;          /* copies of DMA_CSDP and DMA_CEN */
    s16 sei, sfi, dei, dfi; /* element and frame indexes, in bytes */
    u16 elem_left;          /* elements left in the current frame */
    u16 frame_left;         /* frames left in the block, the current one included */
    u8 running;             /* enabled, with a block to move */
    u8 sync;                /* a synchronization event waits (DMA_CSR SYNC) */
    u8 drop;                /* an event was dropped: stop after this element */
    u8 endprog;             /* the block is done: waiting for ENDPROG */
    u32 todo;               /* elements the events so far allow, 0 = waiting */
    u64 due;                /* cycle at which the next element is moved */
} C5509Dma;

typedef struct NgC5509
{
    u16 reg[0x10000];
    u8 periph[0x10000]; /* C5509_*, C5509_NONE for no register */
    u64 lock_at;        /* cycle at which the PLL locks, 0 while not locking */
    u8 wd_state;        /* watchdog: 0 initial, 1 pre-active, 2 active, 3 serviced
                           (waiting for A7Eh), 4 timed out */
    u64 wd_at, wd_due;  /* cycle its counters were loaded, and it times out */
    u8 i2c_phase;       /* the I2C master, see c5509.c */
    u8 i2c_dxr_full;    /* I2CDXR written since it was last copied */
    u8 i2c_xsr;         /* the byte being shifted out */
    u32 i2c_cnt;        /* bytes left */
    u64 i2c_done;       /* cycle the current step ends */
    u64 timer_at[2];    /* cycle up to which each timer's PSC and TIM are counted */
    u64 timer_due[2];   /* cycle of its next TINT, U64 max for none; 0: not known */
    u32 irq;            /* interrupt vectors raised since c5509_take_irqs */
    C5509Dma dma[6];
    /* McBSP transmit shift registers */
    u8 xsr_full[3];  /* holds a word */
    u32 xsr[3];      /* the word */
    u64 xsr_done[3]; /* cycle its last bit has gone out; 0: no clock yet */
    u32 clkx_hz[3];  /* the clock on each CLKX pin; 0: none (set by the owner) */
    u32 tx_word[64]; /* words sent, for c5509_mcbsp_take */
    u8 tx_port[64];
    u8 tx_slot[64]; /* each one's place in its frame */
    u8 tx_head, tx_n;
    /* Frame syncs the device on the other end drives (c5509_mcbsp_frames) */
    u32 fs_bclk_hz[3]; /* its bit clock, on CLKX and CLKR */
    u32 fs_bclks[3];   /* bit clocks from one frame sync to the next; 0: none */
    u64 fs_at[3];      /* the cycle of a frame sync */
    u64 xslot[3];      /* the next transmit slot not yet used: frame * words + word */
    u8 xsr_slot[3];    /* the shift register's word: its place in the frame */
    u8 rx_fs_on[3];    /* the receiver takes words at the frame syncs */
    u64 rslot[3];      /* the next receive slot */
    u64 rslot_end[3];  /* the cycle its last bit is in; 0: not known */
    /* McBSP receive: words arriving on DR, in time order */
    u64 rx_at[C5509_RXQ];
    u16 rx_word[C5509_RXQ];
    u8 rx_port[C5509_RXQ];
    u16 rx_head, rx_n;
    /* MMC/SD controllers 1 and 2 */
    u64 mmc_done[2];    /* cycle the command in progress ends, 0: none */
    u16 mmc_st[2];      /* the MMCST0 bits it sets then */
    u8 mmc_resp[2][17]; /* the card's response it stores then */
    u8 mmc_resp_len[2];
    /* a block read in progress: bytes left of the block, the next word's
     * cycle (0: none), and whether it waits on a full MMCDRR */
    u32 mmc_rx_left[2];
    u64 mmc_rx_at[2];
    u8 mmc_rx[2], mmc_rx_full[2];
    /* Set by the owner after c5509_reset. */
    C5509MemRead mem_read;
    C5509MemWrite mem_write;
    void *mem_ctx;
    C5509I2cByte i2c_byte; /* the devices on the I2C bus (mem_ctx); none: no ACK */
    C5509MmcCmd mmc_cmd;   /* the cards on the MMC controllers' pins (mem_ctx); none: no card */
    C5509MmcData mmc_data; /* the card's read data (mem_ctx); none: no data */
    u16 gpio_pins;         /* levels on GPIO0-7 where the board drives them (set by the owner) */
    /* A DMA transfer met something not modelled: the reason. */
    int failed;
    char why[160];
} NgC5509;

/* The access results. */
enum
{
    C5509_OK = 1,
    C5509_NO_REGISTER = 0, /* no register at the port */
    C5509_UNMODELLED = -1  /* the register took the write, but what it starts is not modelled */
};

void c5509_reset(NgC5509 *p);
/* now: the DSP's cycle count; why gets the reason when the result is not OK. */
int c5509_read(NgC5509 *p, u16 port, u64 now, u16 *v, char *why, int whylen);
int c5509_write(NgC5509 *p, u16 port, u16 v, u64 now, char *why, int whylen);
const char *c5509_name(u16 port); /* the register's name, NULL for none */
/* Bring the counters and DMA transfers up to cycle now; returns the cycles
 * until the next peripheral event (U64 max for none). When a DMA transfer
 * meets something not modelled, failed is set and why says what. */
u64 c5509_sync(NgC5509 *p, u64 now);
/* The interrupt vectors raised (bit k = vector k), cleared by the call. */
u32 c5509_take_irqs(NgC5509 *p);
/* The CPU clock CLKMD selects, in Hz. */
u32 c5509_cpu_hz(const NgC5509 *p);

/* The McBSPs' pins, for the device on the other end. */
/* Takes the next word McBSP *port has shifted out, and its place in its
 * frame (0 without frame syncs; slot may be NULL); 0 for none. */
int c5509_mcbsp_take(NgC5509 *p, int *port, u32 *word, int *slot);
/* The device on McBSP port's other end drives its bit clock (bclk_hz, on
 * CLKX and CLKR) and a frame sync every bclks bit clocks (on FSX and FSR)
 * from cycle at on; bclks 0 stops them. With FSXM = 0 the transmitter
 * sends its words in the frames' slots, and a receiver out of reset with
 * FSRM = 0 takes a word at the end of each of its slots. */
void c5509_mcbsp_frames(NgC5509 *p, int port, u32 bclk_hz, u32 bclks, u64 at);
/* A word McBSP port receives, complete at cycle at (in time order; at
 * most C5509_RXQ waiting). Returns 0 when the queue is full. */
int c5509_mcbsp_receive(NgC5509 *p, int port, u64 at, u16 word);
/* CPU cycles a receive clock of McBSP port takes, 0 while it has none. */
u32 c5509_mcbsp_rclk(const NgC5509 *p, int port);

#endif

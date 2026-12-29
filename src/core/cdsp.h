/* ngage-emu: the cellular DSP, the TI C55x core (first revision) inside the
 * UPP_WD2 chip, running the program ENOS starts it with. See cdsp.c. */
#ifndef NG_CDSP_H
#define NG_CDSP_H

#include "c55x.h"
#include "ng_types.h"
#include "pcm.h"

/* Its memory in words. [IMG] On-chip RAM lies in words 60h-DFFFh, among it
 * the memory shared with the main processor from 6000h, and the 384 KB the
 * main processor sees at 0x0C010000 from word 400000h. From there on up to
 * the flash it sees the phone's SDRAM (main processor 0x0A000000 + X = byte
 * 0x800000 + X): the program takes the address of DevSound's samples so. */
#define NG_CDSP_RAM_WORDS 0x430000u
#define NG_CDSP_SRAM      0x400000u
#define NG_CDSP_MDI       0x6000u /* words of the shared memory (MDI) */
#define NG_CDSP_MDI_WORDS 0x2000u
#define NG_CDSP_MEM_PORT  0x5802u   /* the main processor's 0x0C14B004 */
#define NG_CDSP_FLASH     0x600000u /* the phone's flash, read only */

/* A bank of the interrupt controller. */
typedef struct NgCdspBank
{
    u16 mask, status;
} NgCdspBank;

/* One of the two sequencers that time the radio. */
typedef struct NgRfSeq
{
    int run;
    u32 wait; /* what for, else 0 */
    u32 pc;
    u64 at; /* cycle of its next instruction */
} NgRfSeq;

/* The radio interface (ports 8480h-84ADh). */
typedef struct NgRf
{
    u32 mem[128]; /* the instructions of both, 0 on receive, 40h on transmit */
    u16 half;     /* first halfword of an instruction being written */
    int second;   /* and whether it is the second one's turn */
    NgRfSeq seq[2];
    u16 code;    /* 84A7h: the event codes */
    u16 reg[32]; /* the radio chip's registers */
    int rx;      /* receiving */
    u64 rx_from; /* since this cycle */
    u32 rx_n;    /* pairs of samples taken over since then */
    u32 rx_got;  /* and the ones of the block under way in iq */
    s16 iq[32];
    u16 fifo[64];
    u32 fifo_r, fifo_n;
    int tx, sent; /* the modulator runs; has begun since the sequencer has */
    u64 tx_from;  /* since this cycle */
    u32 tx_n;     /* samples sent since then */
    u16 out[64];  /* its samples */
    u32 out_r, out_n;
} NgRf;

typedef struct NgCdsp
{
    C55x cpu;
    struct C55xFast *fast;
    u16 *ram;
    const u8 *flash; /* the phone's flash image (little-endian halfwords) */
    u32 flash_size;
    const u8 *no_flash; /* not 0: a DMA channel is stuck, and a read from the flash never ends */
    u8 hung;            /* that has happened */
    u8 *sdram;          /* the main processor's, NULL: none */
    u32 sdram_size;
    u16 io[0x10000];
    u8 io_warned[0x2000];
    int io_log;
    u32 hz; /* the core's clock */
    NgCdspBank bank[4];
    u64 frame_at; /* cycle the TDMA counter was last 0 */
    u64 audio_at; /* cycle of the next audio interrupt, 8 kHz */
    s16 out[5];   /* samples written since the last one */
    u32 out_n;
    int out_on; /* some came before the last interrupt */
    s16 out_last;
    NgPcm pcm;    /* on their way to the host */
    u16 gain;     /* the amplifier's behind it, Q15 */
    u16 fire[14]; /* the block code unit's words */
    u32 fire_at;
    NgRf rf;
    void *air; /* for rx */
    /* The samples the antenna receives from a cycle on, n pairs at two a bit. */
    void (*rx)(void *air, const NgRf *rf, u64 cycle, s16 *iq, int n);
    /* The samples the modulator sends, I and Q in a word, four a bit; n = 0:
     * the end of the burst. */
    void (*tx)(void *air, const NgRf *rf, u64 cycle, const u16 *iq, int n);
    u64 event_at; /* and of the last compare event */
    int to_mcu;   /* NG_CDSP_SENT, NG_CDSP_TOOK since they were last taken */
    u16 mdi_w, mdi_r;
    u16 chip_rev; /* what port 5800h reads: the chip's revision (model.h) */
} NgCdsp;

#define NG_CDSP_SENT 1 /* a message to the main processor is in the ring */
#define NG_CDSP_TOOK 2 /* messages from it were taken */

/* Starts it with what the main processor put in its memory (dspmem: the
 * 384 KB as the main processor sees them). 0 when out of memory. */
int ng_cdsp_start(NgCdsp *d, const u8 *dspmem, u32 size, const u8 *flash, u32 flash_size, u32 hz);
void ng_cdsp_free(NgCdsp *d);
C55xStop ng_cdsp_run(NgCdsp *d, u64 budget);

/* It is in its deep sleep, without a clock. */
int ng_cdsp_sleeps(const NgCdsp *d);

/* The main processor's accesses to the shared memory and to the SRAM;
 * offsets in bytes, size 1, 2 or 4. */
u32 ng_cdsp_mdi_read(NgCdsp *d, u32 off, int size);
void ng_cdsp_mdi_write(NgCdsp *d, u32 off, u32 v, int size);
u32 ng_cdsp_sram_read(NgCdsp *d, u32 off, int size);
void ng_cdsp_sram_write(NgCdsp *d, u32 off, u32 v, int size);

#endif

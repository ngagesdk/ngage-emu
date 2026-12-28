/* ngage-emu: the radio path between the simulated cell and the cellular DSP
 * running its real program. See air.c. */
#ifndef NG_AIR_H
#define NG_AIR_H

#include "cdsp.h"
#include "cell.h"
#include "gsm.h"

typedef struct NgAir
{
    NgCell *cell;
    u32 hz;   /* the DSP's clock */
    u64 slot; /* the timeslot in phase[], counted from the start; ~0 none */
    u16 phase[NG_GSM_SLOT];
    u8 block[8][4][NG_GSM_BURST]; /* the block each timeslot is sending */
    u64 block_at[8];              /* and the frame it started in, ~0 none */
    u8 up[4][NG_GSM_BURST];       /* the block the phone is sending */
    u64 up_at;                    /* the frame it began in */
    int up_n;                     /* and its bursts so far */
    u8 tch[8][NG_GSM_BURST];      /* the traffic channel's bursts of this block and the next */
    u8 tch_on[2];                 /* something of them is to be sent */
    u64 tch_n;                    /* this block, counted from the start; ~0 none */
    u8 tch_up[8][NG_GSM_BURST];   /* and the phone's, of the last block and this one */
    u64 tch_up_n;                 /* this one */
    u8 tch_got[2];                /* bursts of each */
    u16 tx[1024];                 /* what the phone is sending */
    u32 tx_n;
    u64 tx_at; /* since this tick of the air's clock */
} NgAir;

void ng_air_start(NgAir *a, NgCell *cell, u32 dsp_hz);

/* For NgCdsp.rx and NgCdsp.tx. */
void ng_air_rx(void *air, const NgRf *rf, u64 cycle, s16 *iq, int n);
void ng_air_tx(void *air, const NgRf *rf, u64 cycle, const u16 *iq, int n);

/* The carrier the receiver is tuned to, in kHz. */
u32 ng_air_tuned(const NgRf *rf);

/* And the gain it is set to, in dB. */
int ng_air_gain(const NgRf *rf);

#endif

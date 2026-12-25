/* ngage-emu: the network's side of GPRS in the simulated cell (cell.h).
 *
 * The phone's own modem firmware runs the whole mobile side: RLC/MAC, LLC,
 * SNDCP, GPRS mobility management and session management. NgGprs answers it
 * as a base station and its SGSN and GGSN would, on one packet data channel
 * of the cell, and has whole IP packets at its far end. What is behind them
 * is up to the frontend (NgGprsIpSend); with nothing there the phone can
 * attach and open a connection, and its packets are lost.
 *
 * The cell calls in once per radio block. All-zero state is a network that
 * has never seen the phone. */
#ifndef NG_GPRS_H
#define NG_GPRS_H

#include "ng_types.h"

#define NG_GPRS_TN     3u          /* the packet data channel's timeslot */
#define NG_GPRS_USF    3u          /* the phone's uplink state flag on it */
#define NG_GPRS_MTU    1500u       /* longest IP packet carried */
#define NG_GPRS_BLOCK  53u         /* longest radio block (CS-4) */
#define NG_GPRS_WINDOW 64u         /* RLC window, blocks */
#define NG_GPRS_FRAME  520u        /* longest LLC frame sent */
#define NG_GPRS_FRAMES 24u         /* downlink LLC frames that can wait */
#define NG_GPRS_ADDR   0x0A00020Fu /* the phone's address, 10.0.2.15 */
#define NG_GPRS_DNS    0x0A000203u /* its name server, 10.0.2.3 */

/* Takes an IP packet from the phone. */
typedef void NgGprsIpSend(void *ctx, const u8 *pkt, u32 n);

typedef struct NgGprs
{
    NgGprsIpSend *ip; /* where the phone's packets go; NULL for nowhere */
    void *ip_ctx;

    /* Mobility and session management. */
    u32 tlli;    /* the phone's address on the radio link, from its last block */
    u8 attached; /* 1 accepted, 2 completed */
    u8 pdp;      /* a PDP context is active */
    u8 nsapi;    /* its NSAPI */
    u8 sapi;     /* and LLC SAPI */
    u16 vu[16];  /* LLC: unconfirmed send state variable, by SAPI */
    u16 npdu;    /* SNDCP: next N-PDU number */
    u16 rx_n;    /* SNDCP: octets of the packet being put together */
    u8 rx_seg;   /* its next segment number; 0xFF: wait for a first segment */
    u8 rx[NG_GPRS_MTU];

    /* Downlink LLC frames waiting. */
    u8 q_head, q_n;
    u16 q_len[NG_GPRS_FRAMES];
    u8 q[NG_GPRS_FRAMES][NG_GPRS_FRAME];

    /* Uplink temporary block flow. */
    u8 ul;       /* 1 running, 2 all received */
    u8 ul_vr;    /* next block to put in order */
    u8 ul_vh;    /* one past the highest received */
    u8 ul_count; /* blocks since the last acknowledgement */
    u8 ul_ack;   /* an acknowledgement is due */
    u8 ul_poll;  /* the final one was sent and its answer is awaited */
    u8 ul_end;   /* the last block was received */
    u8 ul_last;  /* its sequence number */
    u8 ul_tlli;  /* contention: 1 the phone has yet to name itself, 2 it has */
    u8 ul_have[128];
    u8 ul_size[128];
    u8 ul_blk[128][NG_GPRS_BLOCK];
    u16 asm_n; /* LLC frame being put together */
    u8 asm_buf[1600];

    /* Downlink temporary block flow. */
    u8 dl;            /* 1 running, 2 last block made */
    u8 dl_vs;         /* next sequence number */
    u8 dl_va;         /* oldest not acknowledged */
    u8 dl_since;      /* data blocks since the last poll */
    u8 dl_state[128]; /* 0 free, 1 sent, 2 to send again, 3 acknowledged */
    u8 dl_blk[128][NG_GPRS_BLOCK];
    u16 dl_off;   /* octets of the queue's first frame already sent */
    u8 dl_wait;   /* blocks to leave the phone to act on an assignment */
    u8 dl_retry;  /* polls in a row without an answer */
    u8 ul_assign; /* the phone asked for an uplink flow meanwhile */

    u8 poll_on;   /* an uplink block is reserved for an answer */
    u8 on_air;    /* blocks come over the air, an uplink one after the downlink one beside it */
    u32 poll_fn;  /* its first frame */
    u8 poll_what; /* 1 downlink acknowledgement, 2 control acknowledgement */
    u8 usf_on;    /* the last downlink block gave the phone the next uplink one */

    u32 blocks_up, blocks_down, bad_frames; /* counters */
} NgGprs;

/* Turns blk, an immediate assignment with its request reference (octets
 * 7-9) in place, into one for an uplink or a downlink flow. */
void ng_gprs_assign_uplink(NgGprs *g, u8 blk[23], u32 arfcn, u32 bsic);
void ng_gprs_assign_downlink(NgGprs *g, u8 blk[23], u32 arfcn, u32 bsic);

/* The phone left the packet channel: its flows are over. */
void ng_gprs_idle(NgGprs *g);

/* Whether data waits for the phone. */
int ng_gprs_waiting(const NgGprs *g);

/* Makes the downlink block that starts at frame fn; returns its length, and
 * the coding scheme (1-4) in cs. */
u32 ng_gprs_downlink(NgGprs *g, u32 fn, u8 out[NG_GPRS_BLOCK], u8 *cs);

/* Whether the uplink block starting at frame fn is the phone's for a block of
 * its choice; the answer to a poll has its own. */
int ng_gprs_grant(const NgGprs *g, u32 fn);

/* An uplink radio block of n octets. */
void ng_gprs_uplink(NgGprs *g, const u8 *blk, u32 n);

/* An IP packet for the phone. Returns 1 when taken, 0 when there is no room
 * now, -1 when the phone has no connection or the packet cannot be sent. */
int ng_gprs_ip_in(NgGprs *g, const u8 *pkt, u32 n);

/* The LLC frame check sequence (44.064 5.5) of n octets. */
u32 ng_gprs_fcs(const u8 *p, u32 n);

#endif

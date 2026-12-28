/* ngage-emu: a simulated GSM cell, as the cellular DSP would receive it.
 *
 * What ENOS's layer 1 (Ph_ctrl.c and its helpers) asks of the DSP and
 * takes back, as far as it is known [run with the phone, with ENOS's
 * code]; ids are PhoNet resource 0xF0 message ids, payload bytes counted
 * from the first byte after the id:
 *
 *   F0/0x56 from ENOS: synchronise to a carrier; payload bytes 2-3 the
 *       ARFCN. ENOS sends it at start-up for the carrier it tries first,
 *       ARFCN 0 when it has no stored list. The DSP answers once with
 *       F0/0x86, payload 0x80 (taken as its start-up indication, handler
 *       0x515DD544), and, after the next synchronisation burst, with a
 *       frame message (F0/0x80) of sub-type 0x40: byte 2 bit 0 set for a
 *       failure, 3-5 the frame number, 6-7 the ARFCN (it must be the one
 *       asked for), 10-13 the SCH information (BSIC, T1, T2, T3'), which
 *       ENOS decodes at 0x515E1DEC. Bytes 1, 8 and 9 are not read.
 *   F0/0x57 from ENOS: scan whole bands for carriers, when the cell found
 *       is not of the SIM's home network. Payload byte 0 the bands, bit 0
 *       GSM 900, 1 GSM 1800, 2 GSM 1900 (0x515D1FB0; the bits' bands
 *       [HYP] from the most carriers ENOS keeps of each, 30, 40 and 40, as
 *       45.008 6.2 has them, 0x515E3F24). The DSP answers with F0/0x8B: from
 *       byte 2 on 40 entries of 4 bytes, strongest first [HYP], the ARFCN
 *       in 0-1, 2 not read, 3 the signed level in dBm; ENOS stops at one
 *       below -104 (0x515E3D8C). How long a DSP takes is not known. That
 *       the scan wants this answer was pointed out by Project ITERUM
 *       (RazvanG).
 *   F0/0x02 from ENOS: the serving cell's set-up, sent when it starts to
 *       camp and whenever it changes the cell's configuration. Payload
 *       byte 1 is the BSIC it took from the SCH information; byte 12 bit
 *       6 is a toggle that flips with every set-up (0x515D1CFC). ENOS
 *       waits for F0/0x89 whose payload byte 0 bit 0 is that toggle.
 *   Frame messages of sub-type 0x50 carry broadcast (BCCH) blocks and
 *       0x60 paging and access-grant (CCCH) blocks: byte 1 the BSIC, 2
 *       bit 0 a failed decode, 3-5 the block's first frame number, 6-7 the
 *       ARFCN, 8-9 not read, 10-32 the 23-byte block as sent on the air
 *       (pseudo-length, protocol discriminator, message type, body).
 *       0x515DCC0C passes broadcast blocks to RR's decoder.
 *   F0/0x1F from ENOS, before an access and with each set-up of a channel:
 *       byte 0 the timing advance, valid with byte 1 bit 0; bytes 2-9 the
 *       transmit power levels, 0xFF for none, valid with byte 1 bit 2
 *       ([HYP] one for each timeslot). Before an access byte 2 is the
 *       cell's limit from its system information. The cell has no use for
 *       them.
 *   F0/0x0C from ENOS: send an access burst; byte 1 is 0 for the first, 1
 *       for a retry, byte 2 the access value, byte 3 the random number of
 *       slots to wait, on top of a fixed 0x36 or 0x66. ENOS then waits
 *       for F0/0x84 (0x514C965C): byte
 *       0 the access value sent, 1-3 the burst's frame number. Layer 1
 *       passes them to RR as the request reference (0x515DC5B4), and RR
 *       keeps it only if the value's fixed bits are the cause it asked for.
 *   An immediate assignment answering the reference (on a 0x60 block) puts
 *       ENOS on the assigned channel: F0/0x1F, F0/0x3E and an F0/0x02 whose
 *       payload byte 8, the downlink block sub-type, is 0x80 (0x60 when
 *       idle). Blocks of sub-type 0x80 carry its downlink LAPDm frames to
 *       Lapdm.c. For every uplink block the DSP sends F0/0x86, byte 0 the
 *       sub-type (0x80); ENOS answers with F0/0x1B (0x515D1168): byte 1 the
 *       sub-type, 4-26 the uplink LAPDm frame, a fill frame when it has
 *       nothing to send. (The start-up indication is this same message.)
 *   F0/0xA0 to ENOS: the serving cell's measurements (Ph_ctrl.c's
 *       0x514CE070 passes it to Ph_mdh.c, 0x515CE610). Bytes 2 and 3 are
 *       signed received levels in dBm (-128: none), averaged over the last
 *       five reports; Cs.c reads the average of byte 3 as the cell's level
 *       (+111 for RXLEV) and Cs_net.c turns it into the signal bars, which
 *       it reports to the user interface only while registered (0x515FBCA8).
 *       The field test display shows byte 5 bits 0-2 ([HYP] the quality,
 *       RXQUAL). Bytes 0, 1, 4 and 6-7 are not understood; the cell sends 0.
 *
 * The packet data channel (GPRS) uses these too [run, except as noted]:
 *   An access value 0x7X asks for it (one-phase access). The immediate
 *       assignment is as on the air; ENOS then sends F0/0x02 with payload
 *       byte 8 0x91, and with 0x60 again when it leaves the channel.
 *   Downlink blocks are F0/0x80: byte 0 0x90 plus the coding scheme (1-4),
 *       1 the BSIC, 2 bit 0 a failed decode and bits 1-3 the timeslot
 *       counted from the first one assigned, 3-5 the frame number after
 *       the block, 10 on the block with its MAC header. Control blocks go
 *       to PhoNet object 0x03 as the rest of layer 1 does, data blocks to
 *       object 0x25, RLC's (0x514AF758).
 *   F0/0x82 to object 0x25: a downlink flow starts; byte 5 bits 0-2 the
 *       timeslot, counted as above. RLC drops data blocks before it
 *       (0x5155F0CC and on). [HYP] that the DSP sends it with the first
 *       block.
 *   F0/0x81 to object 0x25: the next uplink block is the phone's; byte 0
 *       0x91, 5 [HYP] the timeslot. ENOS answers with resource 0xFD, id
 *       0x01: byte 1 0x90 plus the coding scheme, 2 on the RLC data block.
 *   F0/0x24 from ENOS: a downlink block polled it, and it wants the
 *       channel's quality for its acknowledgement. The DSP answers with
 *       F0/0x82 to object 0x03 (0x515E7288): byte 0 bit 7 clear, bits 4-6
 *       RXQUAL, 1 bits 0-5 SIGN_VAR, 2 the level in dBm, 3 which timeslots
 *       have an interference level (bit 7 slot 0), 4-11 those levels.
 *   F0/0x1B from ENOS with sub-type 0x91: the answer to a poll; bytes 2-3
 *       the low half of the frame number it is to be sent at.
 * gprs.h has the network's side of what they carry.
 *
 * The cell broadcasts SI1-SI4 and SI13 of a test network (MCC 001, MNC 01, LAC 1,
 * cell 1) on ARFCN 0 with no neighbours, and empty paging blocks. With
 * them ENOS camps, finishes cell selection and starts a location update.
 * The cell answers its access with an SDCCH/8 (subchannel 0 on timeslot
 * 1: downlink blocks in frames 0-3 of the 51-multiframe, uplink requests
 * ahead of frames 15-18) and plays the network's side of LAPDm (44.006):
 * a UA to the SABM that carries the location updating request, the
 * location updating accept, the channel release once that is
 * acknowledged, and a UA to the DISC that follows. ENOS then camps again,
 * registered. While camped it reports the received level (ng_cell_level)
 * once per 51-multiframe. There is no SACCH yet.
 *
 * Voice calls (24.008 5.2, 7.3): the cell sends the phone on to a TCH/F on
 * timeslot 2, as ENOS reports a call it made as answered only on one [EMU].
 *   The assignment command brings F0/0x1F, F0/0x3E and an F0/0x02 with
 *       payload byte 8 0xC1. ENOS then sends its LAPDm frames for the
 *       channel's FACCH in F0/0x1B with sub-type 0xB0, without being asked,
 *       and takes the network's in frame messages (F0/0x80) of that
 *       sub-type.
 * The speech itself is missing, so a call has all its signalling but no
 * voice: the cell uses discontinuous transmission and never has any to send.
 * Whatever number the phone calls rings for three seconds and answers. */
#include "cell.h"

#include "log.h"

#include <string.h>

#define FRAME_NUM   3u /* a TDMA frame is 3/650 s (120/26 ms) */
#define FRAME_DEN   650u
#define BLOCK       23u
#define FILL        0x2Bu
#define SETUP_TCH   0xC1u /* F0/0x02, byte 8: a TCH/F for speech */
#define OBJ_PH      0x03u
#define OBJ_RLC     0x25u
#define SCAN_FRAMES 217u  /* 1 s [HYP] */
#define SCAN_NONE   0x80u /* -128 dBm: no carrier */
#define ACCESS_WAIT 217u  /* frames (1 s) an assigned uplink flow may take to start */

/* System information, 44.018 9.1.31-9.1.36, as broadcast. */
static const u8 si1[BLOCK] = {
    0x55, 0x06, 0x19,                                  /* pseudo-length 21, RR, SI1 */
    0x84, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* cell channels: range 1024, F0 (ARFCN 0) */
    0x00, 0x00, 0x00,                                  /* RACH control: 1 retransmission, 3 slots, all classes */
    FILL                                               /* rest octets */
};
static const u8 si2[BLOCK] = {
    0x59, 0x06, 0x1A,                               /* pseudo-length 22, RR, SI2 */
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* neighbours: bit map 0, none */
    0xFF,                                           /* NCC permitted: all */
    0x00, 0x00, 0x00                                /* RACH control */
};
static const u8 si3[BLOCK] = {
    0x49, 0x06, 0x1B,             /* pseudo-length 18, RR, SI3 */
    0x00, 0x01,                   /* cell identity 1 */
    0x00, 0xF1, 0x10, 0x00, 0x01, /* LAI: MCC 001, MNC 01, LAC 1 */
    0x48, 0x02, 0x00,             /* control channels: ATT, 1 AGCH block, 1 CCCH not combined,
                                     4 multiframes a paging cycle, no periodic updating */
    0x00,                         /* cell options */
    0x00, 0x00,                   /* cell selection: no hysteresis, minimum levels 0 */
    0x00, 0x00, 0x00,             /* RACH control */
    0x2C, FILL, FILL, FILL        /* rest octets: GPRS, RA colour 0, SI13 at TC 4 */
};
static const u8 si4[BLOCK] = {
    0x31, 0x06, 0x1C,                                          /* pseudo-length 12, RR, SI4 */
    0x00, 0xF1, 0x10, 0x00, 0x01,                              /* LAI */
    0x00, 0x00,                                                /* cell selection */
    0x00, 0x00, 0x00,                                          /* RACH control */
    0x01, FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL /* rest octets: GPRS as in SI3 */
};
static const u8 si13[BLOCK] = {
    0x01, 0x06, 0x00, /* pseudo-length 0, RR, SI13 */
    0x80, 0x00, 0x58, 0x58, 0xEF, 0x80, 0x00, 0x03,
    FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL
};
/* Paging request type 1 with no identity (9.1.22): an idle paging block. */
static const u8 page_none[BLOCK] = {
    0x15, 0x06, 0x21, 0x00, 0x01, 0xF0, FILL, FILL, FILL, FILL, FILL, FILL,
    FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL
};

/* Immediate assignment (9.1.18): an SDCCH/8, subchannel 0, on timeslot 1
 * of the cell's carrier, training sequence BCC; bytes 7-9 the request
 * reference, filled in. */
static const u8 imm_assign[BLOCK] = {
    0x2D, 0x06, 0x3F, /* pseudo-length 11, RR, immediate assignment */
    0x00,             /* page mode normal, dedicated mode */
    0x41, (u8)((NG_CELL_BSIC & 7u) << 5 | (NG_CELL_ARFCN >> 8)), (u8)NG_CELL_ARFCN,
    0, 0, 0, /* request reference */
    0x00,    /* timing advance */
    0x00,    /* mobile allocation: none */
    FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL
};

/* Blocks (20 ms) of the packet channel: how long the phone stays on it after
 * a downlink flow, and how long the cell waits for one it does not hear
 * (T3169, 5 s). */
#define PDCH_T3192  25u
#define PDCH_LOST   250u
#define SACCH_POWER 5u /* the phone's ordered power level, 33 dBm */

/* LAPDm fill frame: SAPI 0 command, UI, no information. */
static const u8 l2_fill[BLOCK] = { 0x01, 0x03, 0x01, FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL,
                                   FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL };

/* Queues a downlink LAPDm frame (44.006 2.3): address, control, length
 * indicator, n bytes of information, fill. */
static void l2_queue(NgCell *c, u8 addr, u8 ctrl, const u8 *info, u32 n)
{
    u8 *f;
    if (c->dl_n >= NG_CELL_DLQ || n > BLOCK - 3u) {
        return;
    }
    f = c->dl[(c->dl_head + c->dl_n) % NG_CELL_DLQ];
    f[0] = addr;
    f[1] = ctrl;
    f[2] = (u8)(n << 2 | 1u);
    if (n) {
        memcpy(f + 3, info, n);
    }
    memset(f + 3 + n, FILL, BLOCK - 3u - n);
    c->dl_n++;
}

/* Queues an I frame (SAPI 0, command) carrying a layer-3 message. */
static void l2_send_i(NgCell *c, const u8 *l3, u32 n)
{
    l2_queue(c, 0x03, (u8)(c->vr << 5 | c->vs << 1), l3, n);
    c->vs = (u8)((c->vs + 1u) & 7u);
    c->unacked = 1;
}

/* Sends a layer-3 message, after those that still wait: LAPDm's window on
 * the SDCCH is one frame (44.006 5.8.4). */
static void l3_send(NgCell *c, const u8 *m, u32 n)
{
    if (!c->unacked) {
        l2_send_i(c, m, n);
    } else if (c->l3_n < NG_CELL_L3Q && n <= sizeof c->l3[0]) {
        memcpy(c->l3[c->l3_n], m, n);
        c->l3_len[c->l3_n++] = (u8)n;
    }
}

/* Sends the first of the messages that wait, once it may. */
static void l3_next(NgCell *c)
{
    if (!c->unacked && c->l3_n) {
        l2_send_i(c, c->l3[0], c->l3_len[0]);
        c->l3_n--;
        memmove(c->l3[0], c->l3[1], sizeof c->l3 - sizeof c->l3[0]);
        memmove(c->l3_len, c->l3_len + 1, sizeof c->l3_len - 1u);
    }
}

/* The phone has acknowledged the network's frames before N(R) nr. */
static void l2_acked(NgCell *c, u8 nr)
{
    if (c->unacked && nr == c->vs) {
        c->unacked = 0;
        l3_next(c);
    }
}

/* A channel begins: nothing is left of the last one. */
static void l3_clear(NgCell *c)
{
    memset(&c->sl, 0, sizeof c->sl);
    c->dl_n = c->l3_n = c->ul_n = 0;
    c->unacked = c->lu = 0;
}

/* Channel release (44.018 9.1.7), cause normal event. */
static void channel_release(NgCell *c)
{
    static const u8 release[3] = { 0x06, 0x0D, 0x00 };
    l3_send(c, release, sizeof release);
}

/* Text messages: the control protocol (24.011 7.2) and the relay protocol
 * within its data (24.011 7.3). */
#define SMS_CP_DATA  0x01u
#define SMS_CP_ACK   0x04u
#define SMS_CP_ERROR 0x10u
#define SMS_RP_DATA  0x00u /* from the phone; one more to it */
#define SMS_RP_ACK   0x02u /* likewise */
#define SMS_RP_ERROR 0x04u
#define SMS_CENTRE   0x91, 0x51, 0x55, 0x10, 0x00 /* +15550100: made up, as on the SIM card */

/* The next piece of what waits, once the last one is acknowledged. */
static void sms_next(NgCell *c)
{
    NgSmsLink *l = &c->sl;
    u32 n = l->out_len[0] - (u32)l->out_at, more = 0;
    if (!l->up || l->unacked || c->dl_n >= NG_CELL_DLQ) {
        return;
    }
    if (!l->out_len[0]) {
        if (l->bye) {
            l->bye = 0;
            channel_release(c);
        }
        return;
    }
    if (n > BLOCK - 3u) {
        n = BLOCK - 3u;
        more = 2;
    }
    l2_queue(c, 0x0F, (u8)(l->vr << 5 | l->vs << 1), l->out + l->out_at, n);
    c->dl[(c->dl_head + c->dl_n - 1u) % NG_CELL_DLQ][2] |= (u8)more;
    l->vs = (u8)((l->vs + 1u) & 7u);
    l->unacked = 1;
    l->out_at = (u16)(l->out_at + n);
}

static void sms_acked(NgCell *c, u8 nr)
{
    NgSmsLink *l = &c->sl;
    if (l->unacked && nr == l->vs) {
        l->unacked = 0;
        if (l->out_at == l->out_len[0]) { /* that was the first message's end */
            l->out_n = (u16)(l->out_n - l->out_len[0]);
            memmove(l->out, l->out + l->out_len[0], l->out_n);
            l->out_len[0] = l->out_len[1];
            l->out_len[1] = l->out_len[2];
            l->out_len[2] = 0;
            l->out_at = 0;
        }
    }
}

static void sms_send(NgCell *c, const u8 *m, u32 n)
{
    NgSmsLink *l = &c->sl;
    u32 k;
    for (k = 0; k < 3u && l->out_len[k]; k++) {
    }
    if (k < 3u && l->out_n + n <= sizeof l->out) {
        memcpy(l->out + l->out_n, m, n);
        l->out_n = (u16)(l->out_n + n);
        l->out_len[k] = (u16)n;
    }
}

/* The message for the phone: RP-DATA in CP-DATA. */
static void sms_deliver(NgCell *c)
{
    static const u8 centre[] = { SMS_CENTRE };
    u8 m[NG_CELL_SMS_MAX];
    u32 n = 3;
    m[0] = 0x09;
    m[1] = SMS_CP_DATA;
    m[n++] = SMS_RP_DATA + 1u;
    m[n++] = ++c->sms_ref;
    m[n++] = sizeof centre;
    memcpy(m + n, centre, sizeof centre);
    n += (u32)sizeof centre;
    m[n++] = 0; /* no destination address */
    m[n++] = (u8)c->sms_n;
    memcpy(m + n, c->sms_pdu, c->sms_n);
    n += c->sms_n;
    m[2] = (u8)(n - 3u);
    sms_send(c, m, n);
}

/* A whole message from the phone on SAPI 3. */
static void sms_uplink(NgCell *c, const u8 *m, u32 n)
{
    u8 ti, a[5];
    if (n < 2u || (m[0] & 0x0Fu) != 0x09u) {
        return;
    }
    ti = m[0] ^ 0x80u;
    if (m[1] == SMS_CP_ERROR) {
        if (c->sms == NG_SMS_SENDING) {
            c->sms = NG_SMS_FAILED;
        }
        c->sl.bye = 1;
    } else if (m[1] == SMS_CP_ACK && c->sms != NG_SMS_SENDING) {
        c->sl.bye = 1; /* of the report: a message from the phone is through */
    } else if (m[1] == SMS_CP_DATA && n >= 5u) {
        a[0] = ti;
        a[1] = SMS_CP_ACK;
        sms_send(c, a, 2);
        if (m[3] == SMS_RP_DATA) { /* reference, no originator, centre, message */
            u32 at = 6u + (n > 5u ? m[5] : 0u);
            if (at < n) {
                at += 1u + m[at];
            }
            a[1] = SMS_CP_DATA;
            a[2] = 2;
            a[3] = SMS_RP_ACK + 1u;
            a[4] = m[4];
            if (at < n && at + 1u + m[at] <= n && ng_sms_submit(m + at + 1u, m[at], c->sms_number, c->sms_text)) {
                c->sms_got++;
                sms_send(c, a, 5);
            } else {
                u8 e[7];
                memcpy(e, a, 5);
                e[2] = 4;
                e[3] = SMS_RP_ERROR + 1u;
                e[5] = 1;
                e[6] = 0x6F; /* protocol error, unspecified */
                sms_send(c, e, 7);
            }
        } else if (c->sms == NG_SMS_SENDING) { /* the phone's report on one for it */
            c->sms = m[3] == SMS_RP_ACK ? NG_SMS_DONE : NG_SMS_FAILED;
            c->sl.bye = 1;
        }
    }
}

/* A frame from the phone on SAPI 3; as l2_uplink. */
static void sms_l2_uplink(NgCell *c, const u8 *f)
{
    NgSmsLink *l = &c->sl;
    u8 ctl = f[1], was = c->dl_n;
    u32 n = (u32)f[2] >> 2;
    if (n > BLOCK - 3u) {
        n = BLOCK - 3u;
    }
    if ((ctl & 0xEFu) == 0x2Fu) { /* SABM */
        memset(l, 0, sizeof *l);
        l->up = 1;
        l2_queue(c, 0x0D, (u8)(0x63u | (ctl & 0x10u)), NULL, 0);
    } else if ((ctl & 0xEFu) == 0x63u && !l->up) { /* UA to ours */
        l->up = 1;
        sms_next(c);
    } else if ((ctl & 1u) == 0 && l->up) { /* I */
        sms_acked(c, (u8)(ctl >> 5));
        if (((ctl >> 1) & 7u) == l->vr) {
            l->vr = (u8)((l->vr + 1u) & 7u);
            if (l->in_n + n <= sizeof l->in) {
                memcpy(l->in + l->in_n, f + 3, n);
                l->in_n = (u16)(l->in_n + n);
            }
            if (!(f[2] & 2u)) {
                sms_uplink(c, l->in, l->in_n);
                l->in_n = 0;
            }
        }
        sms_next(c);
        if (c->dl_n == was || c->dl[(c->dl_head + was) % NG_CELL_DLQ][0] != 0x0Fu) {
            l2_queue(c, 0x0D, (u8)((u32)l->vr << 5 | 0x01u), NULL, 0); /* RR */
        }
    } else if ((ctl & 3u) == 1u) { /* RR, RNR, REJ */
        sms_acked(c, (u8)(ctl >> 5));
        sms_next(c);
    } else if ((ctl & 0xEFu) == 0x43u) { /* DISC */
        l->up = 0;
        l2_queue(c, 0x0D, (u8)(0x63u | (ctl & 0x10u)), NULL, 0);
    }
}

/* Whether a message may page the phone now. */
static int sms_pages(const NgCell *c)
{
    return c->sms == NG_SMS_PAGING && c->call == NG_CALL_NONE;
}

int ng_cell_sms(NgCell *c, const char *number, const char *text, const u8 time[7])
{
    u8 pdu[NG_SMS_TPDU];
    u32 n = ng_sms_deliver(pdu, number, text, time);
    if (!n || c->sms == NG_SMS_PAGING || c->sms == NG_SMS_SENDING || !c->imsi_n) {
        return 0;
    }
    memcpy(c->sms_pdu, pdu, n);
    c->sms_n = (u16)n;
    c->sms = NG_SMS_PAGING;
    c->sms_t = 0;
    return 1;
}

/* Call control (24.008 9.3), message types. */
#define CC_ALERTING    0x01u
#define CC_PROCEEDING  0x02u
#define CC_SETUP       0x05u
#define CC_CONNECT     0x07u
#define CC_CONFIRMED   0x08u
#define CC_EMERGENCY   0x0Eu
#define CC_CONNECT_ACK 0x0Fu
#define CC_DISCONNECT  0x25u
#define CC_COMPLETE    0x2Au /* release complete */
#define CC_RELEASE     0x2Du

/* Assignment command (44.018 9.1.2): a TCH/F on timeslot 2, speech. */
static void assign_tch(NgCell *c)
{
    static const u8 m[8] = { 0x06, 0x2E, 0x0A, (u8)((NG_CELL_BSIC & 7u) << 5 | (NG_CELL_ARFCN >> 8)), (u8)NG_CELL_ARFCN,
                             SACCH_POWER, 0x63, 0x01 };
    if (c->has_tch) {
        l3_send(c, m, sizeof m);
        c->tch = 1;
    }
}

/* In 51-multiframes (235 ms) from the phone's set-up. */
#define CALL_RINGS   4u
#define CALL_ANSWERS 17u
#define PAGE_BLOCKS  400u /* paging goes on for some 10 s */

static const char bcd_digits[] = "0123456789*#abc";

static void cc_send(NgCell *c, u8 type)
{
    u8 m[2];
    m[0] = c->call_cc;
    m[1] = type;
    l3_send(c, m, sizeof m);
}

/* The number in a set-up from the phone: the called party's (10.5.4.7). */
static void cc_called(NgCell *c, const u8 *m, u32 n)
{
    u32 i = 2, k = 0, j;
    c->call_number[0] = 0;
    while (i + 1u < n) {
        if (m[i] & 0x80u) { /* an element of one octet */
            i++;
            continue;
        }
        if (m[i] == 0x5Eu) {
            for (j = i + 3u; j < n && j < i + 2u + m[i + 1u]; j++) {
                u32 d[2], h;
                d[0] = m[j] & 15u;
                d[1] = m[j] >> 4;
                for (h = 0; h < 2u && d[h] != 15u && k < NG_CELL_DIGITS; h++) {
                    c->call_number[k++] = bcd_digits[d[h]];
                }
            }
            c->call_number[k] = 0;
            return;
        }
        i += 2u + m[i + 1u];
    }
}

/* Set-up of a call for the phone: speech, a signal, the caller's number.
 * Without the signal element the phone rings only once it has a traffic
 * channel (24.008 5.2.2.3.2). */
static void cc_setup(NgCell *c)
{
    u8 m[20] = { 0x03, CC_SETUP, 0x04, 0x01, 0xA0, 0x34, 0x01 };
    u32 n = 7, i, len = (u32)strlen(c->call_number);
    if (len) {
        m[n++] = 0x5C; /* calling party's number (10.5.4.9) */
        m[n++] = (u8)(1u + (len + 1u) / 2u);
        m[n++] = 0x81; /* type unknown, telephone numbering plan */
        for (i = 0; i < len; i++) {
            u8 d = (u8)(strchr(bcd_digits, c->call_number[i]) - bcd_digits);
            if (i & 1u) {
                m[n++] |= (u8)(d << 4);
            } else {
                m[n] = d;
            }
        }
        if (len & 1u) {
            m[n++] |= 0xF0u;
        }
    }
    c->call_cc = m[0];
    c->call = NG_CALL_SETUP;
    l3_send(c, m, n);
}

/* A call control message from the phone. */
static void cc_uplink(NgCell *c, const u8 *m, u32 n)
{
    c->call_cc = m[0] ^ 0x80u; /* the same transaction, seen from here */
    switch (m[1] & 0x3Fu) {
    case CC_SETUP:
    case CC_EMERGENCY:
        cc_called(c, m, n);
        c->call = NG_CALL_SETUP;
        c->call_in = 0;
        c->call_t = 0;
        cc_send(c, CC_PROCEEDING);
        assign_tch(c);
        break;
    case CC_CONFIRMED:
        assign_tch(c);
        break;
    case CC_ALERTING:
        c->call = NG_CALL_RINGING;
        break;
    case CC_CONNECT:
        c->call = NG_CALL_ACTIVE;
        cc_send(c, CC_CONNECT_ACK);
        break;
    case CC_CONNECT_ACK:
        c->call = NG_CALL_ACTIVE;
        break;
    case CC_DISCONNECT:
        c->call = NG_CALL_ENDING;
        cc_send(c, CC_RELEASE);
        break;
    case CC_RELEASE:
        c->call = NG_CALL_ENDING;
        cc_send(c, CC_COMPLETE);
        channel_release(c);
        break;
    case CC_COMPLETE:
        c->call = NG_CALL_ENDING;
        channel_release(c);
        break;
    default:
        break;
    }
}

/* The network's part of a call the phone made, once a multiframe. */
static void cc_tick(NgCell *c)
{
    if (c->call_in || (c->call != NG_CALL_SETUP && c->call != NG_CALL_RINGING)) {
        return;
    }
    c->call_t++;
    if (c->call_t == CALL_RINGS) {
        c->call = NG_CALL_RINGING;
        cc_send(c, CC_ALERTING);
    } else if (c->call_t == CALL_ANSWERS) {
        cc_send(c, CC_CONNECT);
    }
}

int ng_cell_call(NgCell *c, const char *number)
{
    size_t n = strlen(number);
    if (n > NG_CELL_DIGITS || strspn(number, "0123456789*#") != n || c->call != NG_CALL_NONE || !c->imsi_n) {
        return 0;
    }
    memcpy(c->call_number, number, n + 1u);
    c->call = NG_CALL_PAGING;
    c->call_in = 1;
    c->call_t = 0;
    return 1;
}

int ng_cell_hang_up(NgCell *c)
{
    u8 m[5] = { 0, CC_DISCONNECT, 0x02, 0xE0, 0x90 }; /* cause: normal clearing */
    if (c->call == NG_CALL_PAGING) {
        c->call = NG_CALL_NONE;
        return 1;
    }
    if (c->call == NG_CALL_NONE || c->call == NG_CALL_ENDING) {
        return 0;
    }
    m[0] = c->call_cc;
    c->call = NG_CALL_ENDING;
    l3_send(c, m, sizeof m);
    return 1;
}

/* A layer-3 message from the phone. */
static void l3_uplink(NgCell *c, const u8 *m, u32 n)
{
    /* Location updating accept (24.008 9.2.13): the cell's LAI. */
    static const u8 lu_accept[7] = { 0x05, 0x02, 0x00, 0xF1, 0x10, 0x00, 0x01 };
    static const u8 cm_accept[2] = { 0x05, 0x21 };
    static const u8 cm_reject[3] = { 0x05, 0x22, 0x20 }; /* service option not supported */
    u32 pd, type;
    if (n < 2) {
        return;
    }
    pd = m[0] & 0x0Fu;
    type = m[1] & 0x3Fu;
    if (pd == 0x05u && type == 0x08u && !c->lu) {
        c->lu = 1;
        if (n > 10u && m[9] && m[9] <= sizeof c->imsi && 10u + m[9] <= n && (m[10] & 7u) == 1u) {
            c->imsi_n = m[9];
            memcpy(c->imsi, m + 10, m[9]);
        }
        l3_send(c, lu_accept, sizeof lu_accept);
        channel_release(c);
    } else if (pd == 0x05u && type == 0x24u && n >= 3) {    /* CM service request */
        if ((m[2] & 0x0Fu) == 1u || (m[2] & 0x0Fu) == 2u) { /* a call, an emergency call */
            l3_send(c, cm_accept, sizeof cm_accept);
        } else if ((m[2] & 0x0Fu) == 4u && c->call == NG_CALL_NONE) { /* text messages */
            l3_send(c, cm_accept, sizeof cm_accept);
        } else {
            l3_send(c, cm_reject, sizeof cm_reject);
            if (c->call == NG_CALL_NONE) {
                channel_release(c);
            }
        }
    } else if (pd == 0x06u && m[1] == 0x27u) { /* paging response */
        if (c->call == NG_CALL_PAGING) {
            cc_setup(c);
        } else if (sms_pages(c)) {
            c->sms = NG_SMS_SENDING;
            sms_deliver(c);
            l2_queue(c, 0x0F, 0x3F, NULL, 0); /* SABM: its connection first */
        } else {
            channel_release(c);
        }
    } else if (pd == 0x06u && (m[1] == 0x29u || m[1] == 0x2Fu)) { /* assignment complete, or failed */
        l3_next(c);
    } else if (pd == 0x03u) {
        cc_uplink(c, m, n);
    }
}

/* An uplink LAPDm frame on the SDCCH. */
static void l2_uplink(NgCell *c, const u8 *f)
{
    u8 ctl = f[1];
    u32 n = (u32)f[2] >> 2;
    if ((f[0] & 0x1Cu) == 0x0Cu) {
        sms_l2_uplink(c, f);
        return;
    }
    if ((f[0] & 0x1Cu) != 0) { /* SAPI 0 and 3 only */
        return;
    }
    if (n > BLOCK - 3u) {
        n = BLOCK - 3u;
    }
    if ((ctl & 0xEFu) == 0x2Fu) { /* SABM: UA echoes the information */
        c->vs = c->vr = c->unacked = 0;
        l2_queue(c, 0x01, (u8)(0x63u | (ctl & 0x10u)), f + 3, n);
        l3_uplink(c, f + 3, n);
    } else if ((ctl & 1u) == 0) { /* I */
        if (((ctl >> 1) & 7u) == c->vr) {
            u8 sent = c->dl_n;
            c->vr = (u8)((c->vr + 1u) & 7u);
            l2_acked(c, (u8)(ctl >> 5));
            if (c->ul_n + n <= sizeof c->ul) {
                memcpy(c->ul + c->ul_n, f + 3, n);
                c->ul_n = (u8)(c->ul_n + n);
            }
            if (!(f[2] & 2u)) { /* no more pieces */
                l3_uplink(c, c->ul, c->ul_n);
                c->ul_n = 0;
            }
            if (c->dl_n == sent) {
                l2_queue(c, 0x01, (u8)((u32)c->vr << 5 | 0x01u), NULL, 0); /* RR */
            }
        } else {
            l2_acked(c, (u8)(ctl >> 5));
        }
    } else if ((ctl & 3u) == 1u) { /* RR, RNR, REJ */
        l2_acked(c, (u8)(ctl >> 5));
    } else if ((ctl & 0xEFu) == 0x43u) { /* DISC */
        l2_queue(c, 0x01, (u8)(0x63u | (ctl & 0x10u)), NULL, 0);
        if (c->call != NG_CALL_PAGING) {
            c->call = NG_CALL_NONE;
        }
        if (c->sms == NG_SMS_SENDING) {
            c->sms = NG_SMS_FAILED; /* the channel went before the report came */
        }
    }
}

/* The next downlink frame, if one waits. */
static int l2_next(NgCell *c, u8 blk[BLOCK])
{
    if (!c->dl_n) {
        return 0;
    }
    memcpy(blk, c->dl[c->dl_head], BLOCK);
    c->dl_head = (u8)((c->dl_head + 1u) % NG_CELL_DLQ);
    c->dl_n--;
    return 1;
}

/* The SDCCH's next block: it always has one. */
static void l2_downlink(NgCell *c, u8 blk[BLOCK])
{
    cc_tick(c);
    if (!l2_next(c, blk)) {
        memcpy(blk, l2_fill, BLOCK);
    }
}

static u64 frame_at(const NgCell *c, u64 k)
{
    return c->base_at + ((k - c->base_frame) * FRAME_NUM * c->hz + FRAME_DEN - 1u) / FRAME_DEN;
}

void ng_cell_sch(u8 out[4], u8 bsic, u32 fn)
{
    u32 t1 = fn / (26u * 51u), t2 = fn % 26u, t3p = (fn % 51u) / 10u;
    out[0] = (u8)((bsic & 0x3Fu) << 2 | ((t1 >> 9) & 3u));
    out[1] = (u8)(t1 >> 1);
    out[2] = (u8)((t1 & 1u) << 7 | t2 << 2 | (t3p >> 1));
    out[3] = (u8)(t3p & 1u);
}

/* The broadcast block for frame fn's multiframe (45.002 6.3.1.3: SI1 at
 * TC 0, SI2 at 1, SI3 at 2 and 6, SI4 at 3 and 7; the optional types of
 * TC 4 and 5 are SI3 here). */
static const u8 *bcch_block(u32 fn)
{
    static const u8 *const by_tc[8] = { si1, si2, si3, si4, si13, si3, si3, si4 };
    return by_tc[(fn / 51u) % 8u];
}

static void send_block(NgCell *c, u8 sub, u32 fn, const u8 *blk, NgCellSend *send, void *ctx)
{
    u8 pl[10 + BLOCK];
    pl[0] = sub;
    pl[1] = NG_CELL_BSIC;
    pl[2] = 0;
    pl[3] = (u8)(fn >> 16);
    pl[4] = (u8)(fn >> 8);
    pl[5] = (u8)fn;
    pl[6] = (u8)(NG_CELL_ARFCN >> 8);
    pl[7] = (u8)NG_CELL_ARFCN;
    pl[8] = pl[9] = 0;
    memcpy(pl + 10, blk, BLOCK);
    c->sent++;
    send(ctx, OBJ_PH, 0x80u, pl, sizeof pl);
}

/* Whether frame fn ends a block of a packet data or traffic channel: three
 * blocks of four frames in every 13 (45.002 clause 7, table 6). */
static int pdch_end(u32 fn)
{
    u32 t = fn % 13u;
    return t != 12u && t % 4u == 3u;
}

/* Whether frame fn ends something the DSP reports. */
static int frame_work(const NgCell *c, u32 fn)
{
    u32 t51 = fn % 51u;
    if (c->pdch && pdch_end(fn)) {
        return 1;
    }
    if (c->access_want) {
        return 1;
    }
    if (c->sync_want && t51 % 10u == 1u && t51 < 50u) {
        return 1;
    }
    /* Broadcast block 2-5; paging blocks 6-9, 12-15, ... 46-49. */
    if (c->dedicated == 2u) {
        return t51 == 3u || (c->dl_n && pdch_end(fn));
    }
    if (c->dedicated) {
        return t51 == 3u || t51 == 12u;
    }
    return c->camped && (t51 == 5u || t51 == 20u || (t51 >= 9u && t51 <= 49u && (t51 % 10u == 9u || t51 % 10u == 5u)));
}

/* A radio block of the packet data channel ends with frame fn: what the DSP
 * received in it, and the call for the next uplink block. */
static void packet_block(NgCell *c, u32 fn, NgCellSend *send, void *ctx)
{
    u8 pl[10 + NG_GPRS_BLOCK], cs;
    u32 at = (fn + NG_CELL_HYPER - 3u) % NG_CELL_HYPER, next = (fn + 1u) % NG_CELL_HYPER;
    u32 len, end;
    int grant;
    if (c->answer_on && (u16)at == c->answer_fn) { /* sent in this block */
        c->answer_on = 0;
        ng_gprs_uplink(&c->gprs, c->answer, BLOCK);
    }
    len = ng_gprs_downlink(&c->gprs, at, pl + 10, &cs);
    pl[0] = (u8)(0x90u + cs);
    pl[1] = NG_CELL_BSIC;
    pl[2] = 0;  /* bits 1-3: timeslot, counted from the first assigned */
    end = next; /* ENOS answers a poll 9 frames after it: 13 after the block's first */
    pl[3] = (u8)(end >> 16);
    pl[4] = (u8)(end >> 8);
    pl[5] = (u8)end;
    pl[6] = pl[7] = pl[8] = pl[9] = 0;
    c->sent++;
    if (pl[10] & 0xC0u) {
        if (pl[11] >> 2 == 0x02u) { /* packet downlink assignment: a new flow */
            c->dl_begun = 0;
        }
    } else if (!c->dl_begun) {
        static const u8 begin[6] = { 0x91, 0, 0, 0, 0, 0 };
        c->dl_begun = 1;
        c->sent++;
        send(ctx, OBJ_RLC, 0x82u, begin, sizeof begin);
    }
    /* Control blocks go to layer 1, data blocks to RLC. */
    send(ctx, pl[10] & 0xC0u ? OBJ_PH : OBJ_RLC, 0x80u, pl, 10u + len);
    if (next % 13u == 12u) {
        next = (next + 1u) % NG_CELL_HYPER; /* the idle or timing advance frame */
    }
    grant = ng_gprs_grant(&c->gprs, next);
    if (grant) {
        static const u8 call[6] = { 0x91, 0, 0, 0, 0, NG_GPRS_TN };
        c->sent++;
        send(ctx, OBJ_RLC, 0x81u, call, sizeof call);
    }
}

/* The paging or access-grant block that ends with frame fn. */
static void paging_block(NgCell *c, u32 fn, u8 blk[BLOCK])
{
    memcpy(blk, page_none, BLOCK);
    if (c->assign_want) {
        u32 rf = c->access_fn;
        memcpy(blk, imm_assign, BLOCK);
        if ((c->ra & 0xF0u) == 0x70u) { /* one-phase packet access */
            ng_gprs_assign_uplink(&c->gprs, blk, NG_CELL_ARFCN, NG_CELL_BSIC);
        }
        blk[7] = c->ra;
        blk[8] = (u8)(((rf / 1326u) % 32u) << 3 | ((rf % 51u) >> 3));
        blk[9] = (u8)(((rf % 51u) & 7u) << 5 | (rf % 26u));
        c->assign_want = 0;
    } else if ((c->call == NG_CALL_PAGING || sms_pages(c)) && !c->pdch && !c->access_want &&
               (!(c->call == NG_CALL_PAGING ? c->call_t : c->sms_t) || (fn + NG_CELL_HYPER - c->access_fn) % NG_CELL_HYPER > ACCESS_WAIT)) {
        /* Paging request type 1 (44.018 9.1.22) with the phone's IMSI, any channel. */
        memset(blk, FILL, BLOCK);
        blk[0] = (u8)((4u + c->imsi_n) << 2 | 1u);
        blk[1] = 0x06;
        blk[2] = 0x21;
        blk[3] = 0x00;
        blk[4] = c->imsi_n;
        memcpy(blk + 5, c->imsi, c->imsi_n);
        if (c->call != NG_CALL_PAGING) {
            if (++c->sms_t > PAGE_BLOCKS) {
                c->sms = NG_SMS_FAILED;
            }
        } else if (++c->call_t > PAGE_BLOCKS) {
            c->call = NG_CALL_NONE;
        }
    } else if (ng_gprs_waiting(&c->gprs) && !c->pdch && !c->access_want &&
               (!c->gprs.ul || (fn + NG_CELL_HYPER - c->access_fn) % NG_CELL_HYPER > ACCESS_WAIT)) {
        /* Data for a phone that is idle. */
        memcpy(blk, imm_assign, BLOCK);
        ng_gprs_assign_downlink(&c->gprs, blk, NG_CELL_ARFCN, NG_CELL_BSIC);
    }
}

/* The slow associated channel's block (44.018 9.1.37 and 9.1.40): the
 * ordered power level and timing advance, then system information 5 or 6 in
 * a LAPDm UI frame. */
static void sacch_block(u32 fn, u8 blk[BLOCK])
{
    static const u8 si5[21] = { 0x03, 0x03, 18u << 2 | 1u, 0x06, 0x1D }; /* no neighbours, as SI 2 */
    static const u8 si6[14] = {
        0x03, 0x03, 11u << 2 | 1u, 0x06, 0x1E, 0x00, 0x01, /* cell identity as SI 3 */
        0x00, 0xF1, 0x10, 0x00, 0x01,                      /* and location area */
        0x2F, 0xFF                                         /* no DTX, radio link timeout 64; all NCCs */
    };
    int six = (fn / 102u) & 1;
    memset(blk, FILL, BLOCK);
    blk[0] = SACCH_POWER;
    blk[1] = 0;
    memcpy(blk + 2, six ? si6 : si5, six ? sizeof si6 : sizeof si5);
}

/* The packet channel's block from frame fn on; 0 once the cell has taken the
 * channel back. The phone waits for a new downlink flow for a time after the
 * last one (T3192), but leaves at once after its own. */
static int pdch_block(NgCell *c, u32 fn, u8 blk[BLOCK])
{
    u8 b[NG_GPRS_BLOCK], cs;
    NgGprs *g = &c->gprs;
    if (g->dl) {
        c->pdch_was_dl = 1;
    } else if (g->ul) {
        c->pdch_was_dl = 0;
    } else if (!g->q_n && c->pdch_left > PDCH_T3192) {
        c->pdch_left = PDCH_T3192;
    }
    if (!g->dl && !g->ul && !c->pdch_was_dl) {
        c->pdch_left = 0;
    }
    if (!c->pdch_left) {
        c->pdch = 0;
        ng_gprs_idle(g);
        return 0;
    }
    c->pdch_left--;
    (void)ng_gprs_downlink(g, fn, b, &cs); /* CS-1 */
    memcpy(blk, b, BLOCK);
    return 1;
}

/* The frame the packet channel's next block starts in, from frame fn on. */
static u32 pdch_next(u32 fn)
{
    u32 t13 = fn % 13u;
    return (fn + (t13 > 8u ? 13u - t13 : (4u - t13 % 4u) % 4u)) % NG_CELL_HYPER;
}

/* The cell sends the packet channel's blocks whether the phone listens or
 * not, but is asked only for those it hears: this sends the others up to
 * frame fn. */
static void pdch_unheard(NgCell *c, u32 fn)
{
    u8 blk[BLOCK];
    while (c->pdch && c->gprs.on_air && (fn + NG_CELL_HYPER - c->pdch_fn - 1u) % NG_CELL_HYPER < NG_CELL_HYPER / 2u) {
        u32 at = c->pdch_fn;
        c->pdch_fn = pdch_next(at + 1u);
        (void)pdch_block(c, at, blk);
    }
}

int ng_cell_block(NgCell *c, u32 fn, u32 tn, u8 blk[23])
{
    u32 t51 = fn % 51u;
    pdch_unheard(c, fn);
    if (tn == 0 && t51 == 2u) {
        memcpy(blk, bcch_block(fn), BLOCK);
        return 1;
    }
    if (tn == 0 && t51 >= 6u && t51 < 50u && (t51 % 10u == 2u || t51 % 10u == 6u)) {
        paging_block(c, fn + 3u, blk);
        if (blk[2] == 0x3Fu && blk[3] & 0x10u) { /* assigns the packet channel */
            c->pdch = 1;
            c->pdch_left = PDCH_LOST;
            c->pdch_fn = pdch_next(fn + 4u);
            c->gprs.on_air = 1;
        }
        return 1;
    }
    if (tn == NG_GPRS_TN && c->pdch && fn % 13u % 4u == 0 && fn % 13u != 12u) {
        c->pdch_fn = pdch_next(fn + 1u);
        return pdch_block(c, fn, blk);
    }
    if (tn == 1 && t51 == 0u) { /* subchannel 0 of the SDCCH/8 */
        if (c->tch == 2u) {
            memcpy(blk, l2_fill, BLOCK);
        } else {
            l2_downlink(c, blk);
        }
        return 1;
    }
    if (tn == NG_CELL_TCH_TN && c->tch && fn % 104u == 38u) { /* 45.002 table 1: its SACCH */
        sacch_block(fn, blk);
        return 1;
    }
    if (tn == 1 && fn % 102u == 32u) {
        sacch_block(fn, blk);
        return 1;
    }
    return 0;
}

void ng_cell_access(NgCell *c, u32 fn, u8 ra)
{
    c->ra = ra;
    c->access_fn = fn;
    c->assign_want = 1;
    c->tch = 0;
    l3_clear(c);
}

int ng_cell_facch(NgCell *c, u8 blk[23])
{
    if (c->tch != 2u) {
        return 0;
    }
    if (++c->tch_t == 12u) { /* near enough a multiframe of the SDCCH */
        c->tch_t = 0;
        cc_tick(c);
    }
    return l2_next(c, blk);
}

void ng_cell_facch_uplink(NgCell *c, const u8 blk[23])
{
    if (c->tch == 1u) { /* the phone has changed over: the SDCCH's frames are void */
        ng_log(NG_LOG_INFO, "cell: the phone is on the traffic channel");
        c->tch = 2;
        c->tch_t = 0;
        c->dl_n = 0;
    }
    if (c->tch) {
        l2_uplink(c, blk);
    }
}

int ng_cell_uplink_burst(const NgCell *c, u32 fn, u32 tn)
{
    u32 t51 = fn % 51u, t13 = fn % 13u;
    if (tn == NG_GPRS_TN && c->pdch && t13 != 12u) {
        return (int)(t13 % 4u);
    }
    if (tn == 1 && t51 >= 15u && t51 < 19u) {
        return (int)(t51 - 15u);
    }
    return -1;
}

void ng_cell_uplink(NgCell *c, u32 tn, const u8 blk[23])
{
    if (tn == NG_GPRS_TN) {
        c->pdch_left = PDCH_LOST;
        ng_gprs_uplink(&c->gprs, blk, BLOCK);
    } else {
        l2_uplink(c, blk);
    }
}

int ng_cell_level(const NgCell *c) { return c->level ? c->level : NG_CELL_LEVEL; }

/* Frame fn has ended: report what the DSP received in it. */
static void frame_end(NgCell *c, u32 fn, NgCellSend *send, void *ctx)
{
    u32 t51 = fn % 51u;
    if (c->access_want) {
        u8 pl[4];
        pl[0] = c->ra;
        pl[1] = (u8)(fn >> 16);
        pl[2] = (u8)(fn >> 8);
        pl[3] = (u8)fn;
        c->access_want = 0;
        c->access_fn = fn;
        c->assign_want = 1;
        c->sent++;
        send(ctx, OBJ_PH, 0x84u, pl, sizeof pl);
    }
    if (c->sync_want && t51 % 10u == 1u && t51 < 50u) {
        u8 pl[14];
        int ok = c->sync_arfcn == NG_CELL_ARFCN;
        pl[0] = 0x40;
        pl[1] = 0;
        pl[2] = ok ? 0 : 1;
        pl[3] = (u8)(fn >> 16);
        pl[4] = (u8)(fn >> 8);
        pl[5] = (u8)fn;
        pl[6] = (u8)(c->sync_arfcn >> 8);
        pl[7] = (u8)c->sync_arfcn;
        pl[8] = pl[9] = 0;
        ng_cell_sch(pl + 10, NG_CELL_BSIC, fn);
        c->sync_want = 0;
        c->sent++;
        send(ctx, OBJ_PH, 0x80u, pl, sizeof pl);
    }
    if (c->pdch && pdch_end(fn)) {
        packet_block(c, fn, send, ctx);
    }
    if (c->dedicated == 2u) {
        u8 blk[BLOCK];
        if (t51 == 3u) {
            cc_tick(c);
        }
        if (pdch_end(fn) && l2_next(c, blk)) { /* the FACCH takes speech's place */
            send_block(c, 0xB0, (fn + NG_CELL_HYPER - 3u) % NG_CELL_HYPER, blk, send, ctx);
        }
    } else if (c->dedicated) {
        if (t51 == 3u) {
            u8 blk[BLOCK];
            l2_downlink(c, blk);
            send_block(c, 0x80, fn - 3u, blk, send, ctx);
        } else if (t51 == 12u) {
            static const u8 rts[1] = { 0x80 };
            c->sent++;
            send(ctx, OBJ_PH, 0x86u, rts, sizeof rts);
        }
    } else if (c->camped) {
        if (t51 == 5u) {
            send_block(c, 0x50, fn - 3u, bcch_block(fn), send, ctx);
        } else if (t51 == 20u) {
            /* [HYP] once per multiframe: a real DSP's measuring period is
               not known. */
            u8 pl[8] = { 0 };
            pl[2] = pl[3] = (u8)(s8)ng_cell_level(c);
            c->sent++;
            send(ctx, OBJ_PH, 0xA0u, pl, sizeof pl);
        } else if (t51 >= 9u && t51 <= 49u && (t51 % 10u == 9u || t51 % 10u == 5u)) {
            u8 blk[BLOCK];
            paging_block(c, fn, blk);
            send_block(c, 0x60, fn - 3u, blk, send, ctx);
        }
    }
}

/* The band scan has ended: the one cell, if its band was asked for. */
static void scan_end(NgCell *c, NgCellSend *send, void *ctx)
{
    u8 pl[NG_CELL_SEND_MAX] = { 0 };
    u32 i;
    for (i = 0; i < NG_CELL_SCAN_MAX; i++) {
        pl[2u + 4u * i + 3u] = SCAN_NONE;
    }
    if (c->scan_bands & 1u) {
        pl[2] = (u8)(NG_CELL_ARFCN >> 8);
        pl[3] = (u8)NG_CELL_ARFCN;
        pl[5] = (u8)(s8)ng_cell_level(c);
    }
    c->scan_want = 0;
    c->sent++;
    send(ctx, OBJ_PH, 0x8Bu, pl, sizeof pl);
}

void ng_cell_start(NgCell *c, u64 now, u32 cpu_hz)
{
    NgGprsIpSend *ip = c->gprs.ip;
    void *ip_ctx = c->gprs.ip_ctx;
    s8 level = c->level;
    memset(c, 0, sizeof *c);
    c->level = level;
    c->gprs.ip = ip;
    c->gprs.ip_ctx = ip_ctx;
    c->on = 1;
    c->hz = cpu_hz;
    c->base_at = now;
}

static int idle(const NgCell *c)
{
    return !c->pdch && !c->camped && !c->dedicated && !c->sync_want && !c->access_want;
}

void ng_cell_run(NgCell *c, u64 now, u32 cpu_hz, NgCellSend *send, void *ctx)
{
    if (!c->on || now < c->base_at) {
        return;
    }
    if (cpu_hz != c->hz && cpu_hz) {
        /* The clock changes: frames from here on at the new rate. */
        c->base_at = frame_at(c, c->frame);
        c->base_frame = c->frame;
        c->hz = cpu_hz;
        if (now < c->base_at) {
            return;
        }
    }
    if (idle(c)) {
        /* Nothing to report: move the clock on without visiting frames. */
        u64 k = c->base_frame + (now - c->base_at) * FRAME_DEN / ((u64)FRAME_NUM * c->hz);
        if (c->scan_want && k > c->scan_at + 1u) {
            k = c->scan_at + 1u; /* the scan's last frame is one to visit */
        }
        if (k > c->frame + 1u) {
            c->frame = k - 1u;
        }
    }
    while (frame_at(c, c->frame + 1u) <= now) {
        u32 fn = (u32)(c->frame % NG_CELL_HYPER);
        if (c->scan_want && c->frame >= c->scan_at) {
            scan_end(c, send, ctx);
        }
        if (!idle(c)) {
            frame_end(c, fn, send, ctx);
        }
        c->frame++;
    }
}

void ng_cell_command(NgCell *c, u64 now, u32 cpu_hz, u8 id, const u8 *pl, u32 n,
                     NgCellSend *send, void *ctx)
{
    if (!c->on) {
        return;
    }
    ng_cell_run(c, now, cpu_hz, send, ctx);
    switch (id) {
    case 0x56: /* synchronise to a carrier */
        if (!c->started) {
            static const u8 up[1] = { 0x80 };
            c->started = 1;
            c->sent++;
            send(ctx, OBJ_PH, 0x86u, up, sizeof up);
        }
        if (n >= 4) {
            c->sync_arfcn = (u16)(pl[2] << 8 | pl[3]);
            c->sync_want = 1;
            c->camped = 0;
        }
        break;
    case 0x57: /* scan bands */
        if (n >= 1) {
            c->scan_want = 1;
            c->scan_bands = pl[0];
            c->scan_at = c->frame + SCAN_FRAMES;
            c->camped = 0;
            c->sync_want = 0;
        }
        break;
    case 0x02: /* serving cell set-up */
        if (n >= 13) {
            u8 ack = (u8)((pl[12] >> 6) & 1u);
            c->camped = 1;
            if (pl[8] == 0x80u && !c->dedicated) {
                l3_clear(c);
            } else if (pl[8] == SETUP_TCH) {
                c->dl_n = 0;
            } else if (pl[8] != 0x80u && c->dedicated && c->call != NG_CALL_PAGING) {
                c->call = NG_CALL_NONE; /* the phone left the channel */
            }
            c->dedicated = pl[8] == 0x80u ? 1u : pl[8] == SETUP_TCH ? 2u
                                                                    : 0u;
            c->has_tch = 1;
            if (c->pdch && pl[8] != 0x91u) {
                ng_gprs_idle(&c->gprs);
                c->answer_on = c->dl_begun = 0;
            }
            c->pdch = pl[8] == 0x91u;
            c->sent++;
            send(ctx, OBJ_PH, 0x89u, &ack, 1);
        }
        break;
    case 0x1B: /* an uplink block: byte 1 the channel, 4-26 the frame */
        if (n >= 4u + BLOCK && ((c->dedicated == 1u && pl[1] == 0x80u) || (c->dedicated == 2u && pl[1] == 0xB0u))) {
            l2_uplink(c, pl + 4);
        } else if (n >= 4u + BLOCK && c->pdch && pl[1] == 0x91u) {
            /* The answer to a poll, for the block at the frame in bytes 2-3. */
            c->answer_on = 1;
            c->answer_fn = (u16)(pl[2] << 8 | pl[3]);
            memcpy(c->answer, pl + 4, BLOCK);
        }
        break;
    case 0x24:
    {                     /* a poll asks for the channel's quality: answered before the downlink ack */
        u8 q[12] = { 0 }; /* byte 0 bits 4-6 RXQUAL, 1 bits 0-5 SIGN_VAR, 3 no interference levels */
        q[2] = (u8)(s8)ng_cell_level(c);
        c->sent++;
        send(ctx, OBJ_PH, 0x82u, q, sizeof q);
        break;
    }
    case 0x0C: /* access burst */
        if (n >= 3) {
            c->ra = pl[2];
            c->access_want = 1;
        }
        break;
    default:
        break;
    }
}

void ng_cell_data(NgCell *c, u64 now, u32 cpu_hz, u8 id, const u8 *pl, u32 n, NgCellSend *send,
                  void *ctx)
{
    static const u8 size[5] = { 0, 23, 33, 39, 53 }; /* octets of a CS-1 to CS-4 block */
    if (!c->on) {
        return;
    }
    ng_cell_run(c, now, cpu_hz, send, ctx);
    if (id == 0x01 && n >= 2 && c->pdch) {
        u32 cs = pl[1] - 0x90u;
        if (cs >= 1 && cs <= 4 && n >= 2u + size[cs]) {
            ng_gprs_uplink(&c->gprs, pl + 2, size[cs]);
        }
    }
}

u64 ng_cell_next(const NgCell *c)
{
    u64 k, scan = ~(u64)0;
    if (!c->on) {
        return scan;
    }
    if (c->scan_want) {
        scan = frame_at(c, c->scan_at + 1u);
    }
    if (idle(c)) {
        return scan;
    }
    for (k = c->frame; k < c->frame + 52u; k++) {
        if (frame_work(c, (u32)(k % NG_CELL_HYPER))) {
            u64 at = frame_at(c, k + 1u);
            return at < scan ? at : scan;
        }
    }
    return frame_at(c, c->frame + 1u);
}

u32 ng_cell_fn(const NgCell *c)
{
    return (u32)(c->frame % NG_CELL_HYPER);
}

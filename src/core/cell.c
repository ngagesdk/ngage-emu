/* ngage-emu: a simulated GSM cell and its network.
 *
 * What the phone hears on the air of one cell, and what the cell's network
 * makes of what the phone sends: air.c turns the blocks into bursts for the
 * cellular DSP, which runs its real program. The messages that ENOS's layer
 * 1 and the DSP exchange are in docs/HARDWARE.md, "Cellular DSP".
 *
 * The cell broadcasts SI1-SI4 and SI13 of a test network (MCC 001, MNC 01, or
 * another by ng_cell_set_network; LAC 1,
 * cell 1) on ARFCN 0 with no neighbours, and empty paging blocks. With
 * them ENOS camps, finishes cell selection and starts a location update.
 * The cell answers its access with an SDCCH/8 (subchannel 0 on timeslot
 * 1: downlink blocks in frames 0-3 of the 51-multiframe, uplink requests
 * ahead of frames 15-18) and plays the network's side of LAPDm (44.006):
 * a UA to the SABM that carries the location updating request, the
 * location updating accept, the channel release once that is
 * acknowledged, and a UA to the DISC that follows. ENOS then camps again,
 * registered.
 *
 * Voice calls (24.008 5.2, 7.3): the cell sends the phone on to a TCH/F on
 * timeslot 2, as ENOS reports a call it made as answered only on one [EMU].
 * The speech itself is missing, so a call has all its signalling but no
 * voice: the cell uses discontinuous transmission and never has any to send.
 * Whatever number the phone calls rings for three seconds and answers. */
#include "cell.h"

#include "log.h"

#include <string.h>

#define BLOCK       23u
#define FILL        0x2Bu
#define ACCESS_WAIT 217u /* frames (1 s) an assigned uplink flow may take to start */

/* System information, 44.018 9.1.31-9.1.36, as broadcast but for the
 * network's code. */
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
    c->sms_out = c->dtmf_n = c->call_end = 0;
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
    u8 m[NG_CELL_SMS_MAX];
    u32 n = 3;
    m[0] = 0x09;
    m[1] = SMS_CP_DATA;
    m[n++] = SMS_RP_DATA + 1u;
    m[n++] = ++c->sms_ref;
    memcpy(m + n, c->sms_centre, 1u + c->sms_centre[0]);
    n += 1u + c->sms_centre[0];
    m[n++] = 0; /* no destination address */
    m[n++] = (u8)c->sms_n;
    memcpy(m + n, c->sms_pdu, c->sms_n);
    n += c->sms_n;
    m[2] = (u8)(n - 3u);
    sms_send(c, m, n);
}

/* The network's report on a message from the phone. */
static void sms_report(NgCell *c, u8 ti, u8 ref, u8 cause)
{
    u8 m[7] = { 0, SMS_CP_DATA, 2, SMS_RP_ACK + 1u, 0, 1, 0 };
    m[0] = ti;
    m[4] = ref;
    if (cause) {
        m[2] = 4;
        m[3] = SMS_RP_ERROR + 1u;
        m[6] = cause;
    }
    sms_send(c, m, cause ? 7 : 5);
}

void ng_cell_sms_sent(NgCell *c, u8 cause)
{
    if (c->sms_out) {
        c->sms_out = 0;
        sms_report(c, c->sms_out_ti, c->sms_out_ref, cause);
        sms_next(c);
    }
}

/* A whole message from the phone on SAPI 3. */
static void sms_uplink(NgCell *c, const u8 *m, u32 n)
{
    u8 ti, a[2];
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
            if (at < n && at + 1u + m[at] <= n && ng_sms_submit(m + at + 1u, m[at], c->sms_number, c->sms_text)) {
                c->sms_got++;
                if (c->real && m[at] && m[at] <= sizeof c->sms_submit) {
                    memcpy(c->sms_submit, m + at + 1u, m[at]);
                    c->sms_out = m[at];
                    c->sms_out_ti = ti;
                    c->sms_out_ref = m[4];
                } else {
                    sms_report(c, ti, m[4], 0);
                }
            } else {
                sms_report(c, ti, m[4], 0x6F); /* protocol error, unspecified */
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
    return ng_cell_sms_pdu(c, NULL, pdu, ng_sms_deliver(pdu, number, text, time));
}

int ng_cell_sms_pdu(NgCell *c, const u8 *centre, const u8 *pdu, u32 n)
{
    static const u8 own[] = { 5, SMS_CENTRE };
    if (!centre) {
        centre = own;
    }
    if (!n || n > sizeof c->sms_pdu || (pdu[0] & 3u) || centre[0] >= sizeof c->sms_centre || c->sms == NG_SMS_PAGING ||
        c->sms == NG_SMS_SENDING || !c->imsi_n) {
        return 0;
    }
    memcpy(c->sms_centre, centre, 1u + centre[0]);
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
#define CC_STOP_DTMF   0x31u /* one more: its acknowledgement */
#define CC_START_DTMF  0x35u

/* Assignment command (44.018 9.1.2): a TCH/F on timeslot 2, speech. */
static void assign_tch(NgCell *c)
{
    static const u8 m[8] = { 0x06, 0x2E, 0x0A, (u8)((NG_CELL_BSIC & 7u) << 5 | (NG_CELL_ARFCN >> 8)), (u8)NG_CELL_ARFCN,
                             SACCH_POWER, 0x63, 0x01 };
    l3_send(c, m, sizeof m);
    c->tch = 1;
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
            if (i + 2u < n && (m[i + 2u] & 0x70u) == 0x10u) {
                c->call_number[k++] = '+'; /* international */
            }
            for (j = i + 3u; j < n && j < i + 2u + m[i + 1u]; j++) {
                u32 d[2], h;
                d[0] = m[j] & 15u;
                d[1] = m[j] >> 4;
                for (h = 0; h < 2u && d[h] != 15u && k < NG_CELL_DIGITS + (c->call_number[0] == '+'); h++) {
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
    const char *number = c->call_number + (c->call_number[0] == '+');
    u32 n = 7, i, len = (u32)strlen(number);
    if (len) {
        m[n++] = 0x5C; /* calling party's number (10.5.4.9) */
        m[n++] = (u8)(1u + (len + 1u) / 2u);
        m[n++] = number != c->call_number ? 0x91 : 0x81; /* international or unknown, telephone numbering plan */
        for (i = 0; i < len; i++) {
            u8 d = (u8)(strchr(bcd_digits, number[i]) - bcd_digits);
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
        if (c->call != NG_CALL_ENDING) {
            assign_tch(c);
        }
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
    case CC_START_DTMF: /* with its key (10.5.4.17), which the acknowledgement repeats */
        if (n >= 4u && m[2] == 0x2Cu) {
            const u8 ack[4] = { c->call_cc, CC_START_DTMF + 1u, 0x2C, m[3] };
            if (c->dtmf_n < sizeof c->dtmf) {
                c->dtmf[c->dtmf_n++] = (char)(m[3] & 0x7Fu);
            }
            l3_send(c, ack, sizeof ack);
        }
        break;
    case CC_STOP_DTMF:
        cc_send(c, CC_STOP_DTMF + 1u);
        break;
    default:
        break;
    }
}

/* The network's part of a call the phone made, once a multiframe. */
static void cc_tick(NgCell *c)
{
    if (c->call_in || c->real || (c->call != NG_CALL_SETUP && c->call != NG_CALL_RINGING)) {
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
    size_t n = strlen(number), plus = number[0] == '+';
    if (n - plus > NG_CELL_DIGITS || strspn(number + plus, "0123456789*#") != n - plus || c->call != NG_CALL_NONE || !c->imsi_n) {
        return 0;
    }
    memcpy(c->call_number, number, n + 1u);
    c->call = NG_CALL_PAGING;
    c->call_in = 1;
    c->call_t = 0;
    return 1;
}

int ng_cell_alert(NgCell *c)
{
    if (c->call != NG_CALL_SETUP || c->call_in || c->tch != 2u) {
        return 0;
    }
    c->call = NG_CALL_RINGING;
    cc_send(c, CC_ALERTING);
    return 1;
}

int ng_cell_connect(NgCell *c)
{
    if ((c->call != NG_CALL_SETUP && c->call != NG_CALL_RINGING) || c->call_in || c->tch != 2u) {
        return 0;
    }
    cc_send(c, CC_CONNECT); /* active once the phone acknowledges it */
    return 1;
}

int ng_cell_hang_up(NgCell *c) { return ng_cell_end(c, 16); } /* normal clearing */

int ng_cell_end(NgCell *c, u8 cause)
{
    u8 m[5] = { 0, CC_DISCONNECT, 0x02, 0xE0, 0 };
    if (c->call == NG_CALL_PAGING) {
        c->call = NG_CALL_NONE;
        return 1;
    }
    if (c->call == NG_CALL_NONE || c->call == NG_CALL_ENDING) {
        return 0;
    }
    m[0] = c->call_cc;
    m[4] = (u8)(0x80u | cause);
    c->call = NG_CALL_ENDING;
    if (c->tch == 1u) { /* it is changing channels, and would miss this */
        c->call_end = m[4];
        return 1;
    }
    l3_send(c, m, sizeof m);
    return 1;
}

/* MM information (24.008 9.2.15a) with the network's full name (10.5.3.5a):
 * the 7-bit alphabet, and how many bits of the last octet are spare. */
static void mm_information(NgCell *c)
{
    u8 m[5 + (NG_CELL_NAME * 7 + 7) / 8] = { 0x05, 0x32, 0x43 };
    u32 n = (u32)strlen(c->name), octets = (n * 7u + 7u) / 8u, i;
    if (!n) {
        return;
    }
    m[3] = (u8)(1u + octets);
    m[4] = (u8)(0x80u | (octets * 8u - n * 7u));
    for (i = 0; i < n * 7u; i++) {
        m[5u + i / 8u] |= (u8)((((u8)c->name[i / 7u] >> (i % 7u)) & 1u) << (i % 8u));
    }
    l3_send(c, m, 5u + octets);
}

/* A layer-3 message from the phone. */
static void l3_uplink(NgCell *c, const u8 *m, u32 n)
{
    /* Location updating accept (24.008 9.2.13): the cell's LAI. */
    u8 lu_accept[7] = { 0x05, 0x02, 0, 0, 0, 0x00, 0x01 };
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
        memcpy(lu_accept + 2, c->gprs.plmn, 3);
        l3_send(c, lu_accept, sizeof lu_accept);
        mm_information(c);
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
        if (c->call_end) {
            const u8 end[5] = { c->call_cc, CC_DISCONNECT, 0x02, 0xE0, c->call_end };
            c->call_end = 0;
            l3_send(c, end, sizeof end);
        }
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
    } else if ((c->call == NG_CALL_PAGING || sms_pages(c)) && !c->pdch &&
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
    } else if (ng_gprs_waiting(&c->gprs) && !c->pdch &&
               (!c->gprs.ul || (fn + NG_CELL_HYPER - c->access_fn) % NG_CELL_HYPER > ACCESS_WAIT)) {
        /* Data for a phone that is idle. */
        memcpy(blk, imm_assign, BLOCK);
        ng_gprs_assign_downlink(&c->gprs, blk, NG_CELL_ARFCN, NG_CELL_BSIC);
    }
}

/* The slow associated channel's block (44.018 9.1.37 and 9.1.40): the
 * ordered power level and timing advance, then system information 5 or 6 in
 * a LAPDm UI frame. */
static void sacch_block(const NgCell *c, u32 fn, u8 blk[BLOCK])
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
    if (six) {
        memcpy(blk + 9, c->gprs.plmn, 3);
    }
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
    while (c->pdch && (fn + NG_CELL_HYPER - c->pdch_fn - 1u) % NG_CELL_HYPER < NG_CELL_HYPER / 2u) {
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
        if (blk[2] == 0x1Bu || blk[2] == 0x1Cu) { /* the location area in SI3 and SI4 */
            memcpy(blk + (blk[2] == 0x1Bu ? 5 : 3), c->gprs.plmn, 3);
        }
        return 1;
    }
    if (tn == 0 && t51 >= 6u && t51 < 50u && (t51 % 10u == 2u || t51 % 10u == 6u)) {
        paging_block(c, fn + 3u, blk);
        if (blk[2] == 0x3Fu && blk[3] & 0x10u) { /* assigns the packet channel */
            c->pdch = 1;
            c->pdch_left = PDCH_LOST;
            c->pdch_fn = pdch_next(fn + 4u);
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
        sacch_block(c, fn, blk);
        return 1;
    }
    if (tn == 1 && fn % 102u == 32u) {
        sacch_block(c, fn, blk);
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

/* As in a location area, 24.008 10.5.1.3. */
void ng_cell_set_network(NgCell *c, const char *digits)
{
    u8 *p = c->gprs.plmn;
    p[0] = (u8)((digits[1] - '0') << 4 | (digits[0] - '0'));
    p[1] = (u8)((digits[5] ? digits[5] - '0' : 0x0F) << 4 | (digits[2] - '0'));
    p[2] = (u8)((digits[4] - '0') << 4 | (digits[3] - '0'));
}

void ng_cell_set_name(NgCell *c, const char *name)
{
    size_t n = strlen(name);
    n = n < NG_CELL_NAME ? n : NG_CELL_NAME;
    memset(c->name, 0, sizeof c->name);
    memcpy(c->name, name, n);
}

void ng_cell_start(NgCell *c)
{
    NgGprsIpSend *ip = c->gprs.ip;
    void *ip_ctx = c->gprs.ip_ctx;
    static const u8 none[3] = { 0, 0, 0 };
    u8 plmn[3];
    s8 level = c->level;
    u8 real = c->real;
    char name[sizeof c->name];
    memcpy(name, c->name, sizeof name);
    memcpy(plmn, c->gprs.plmn, sizeof plmn);
    memset(c, 0, sizeof *c);
    memcpy(c->name, name, sizeof name);
    c->level = level;
    c->real = real;
    c->gprs.ip = ip;
    c->gprs.ip_ctx = ip_ctx;
    if (memcmp(plmn, none, sizeof plmn)) {
        memcpy(c->gprs.plmn, plmn, sizeof plmn);
    } else {
        ng_cell_set_network(c, "00101");
    }
}

/* ngage-emu: a simulated GSM cell, near which the phone is.
 *
 * It broadcasts, pages, takes access bursts, and plays the network's side
 * of the location update, calls, text messages and packet data. NgCell has
 * the 23-octet blocks of its channels; air.c sends them as bursts to the
 * cellular DSP and brings the phone's back. All-zero state is a cell that
 * nobody has used yet. */
#ifndef NG_CELL_H
#define NG_CELL_H

#include "gprs.h"
#include "ng_types.h"
#include "sms.h"

#define NG_CELL_ARFCN     0u     /* the carrier: the one ENOS tries first with no stored list */
#define NG_CELL_BSIC      0x13u  /* NCC 2, BCC 3 */
#define NG_CELL_LEVEL     (-60)  /* received level in dBm: a strong signal, full bars */
#define NG_CELL_LEVEL_MIN (-110) /* RXLEV 0 and 63 (45.008 8.1.4) */
#define NG_CELL_LEVEL_MAX (-47)
#define NG_CELL_HYPER     2715648u /* frame numbers wrap here */
#define NG_CELL_DLQ       4u       /* downlink frames that can wait */
#define NG_CELL_L3Q       4u       /* messages that wait for the phone's acknowledgement */
#define NG_CELL_DIGITS    20u      /* the longest telephone number */
#define NG_CELL_NAME      16       /* its message then fits one frame */
#define NG_CELL_CENTRE    12u      /* a message centre's address with its length */

/* The one voice call there can be. */
typedef enum NgCall
{
    NG_CALL_NONE,
    NG_CALL_PAGING,  /* for the phone, which has not answered the paging yet */
    NG_CALL_SETUP,   /* set up, neither side rings yet */
    NG_CALL_RINGING, /* at the phone, or at the number it called */
    NG_CALL_ACTIVE,
    NG_CALL_ENDING
} NgCall;

/* A text message on its way to the phone; from the phone they just come. */
typedef enum NgSmsState
{
    NG_SMS_NONE,
    NG_SMS_PAGING, /* also waits while there is a call */
    NG_SMS_SENDING,
    NG_SMS_DONE,  /* the phone has taken it */
    NG_SMS_FAILED /* it did not answer, or refused it */
} NgSmsState;

/* LAPDm's second connection on the SDCCH, SAPI 3, which carries them. */
#define NG_CELL_SMS_MAX (NG_SMS_TPDU + 24u) /* with the headers of the layers between */

typedef struct NgSmsLink
{
    u8 up, vs, vr, unacked;
    u8 out[NG_CELL_SMS_MAX + 8u];  /* messages that wait, one after the other */
    u16 out_len[3], out_n, out_at; /* how much of the first has gone */
    u16 in_n;
    u8 in[NG_CELL_SMS_MAX + 64u];
    u8 bye; /* release the channel when all is out */
} NgSmsLink;

typedef struct NgCell
{
    s8 level;       /* received level in dBm, 0: NG_CELL_LEVEL; stays through ng_cell_start */
    u8 ra;          /* the access burst's value */
    u32 access_fn;  /* frame the last burst went out in */
    u8 tch;         /* on the air: 1 assigned, 2 the phone is on it */
    u8 tch_t;       /* its blocks, to time calls with */
    u8 assign_want; /* answer it at the next paging block */
    u8 vs, vr;      /* the network's LAPDm send and receive state variables */
    u8 lu;          /* the location update was accepted */
    u8 unacked;     /* an I frame waits for its acknowledgement: only one may */
    u8 l3_n, l3_len[NG_CELL_L3Q];
    u8 l3[NG_CELL_L3Q][20];                /* messages for the I frames after it */
    u8 ul_n, ul[128];                      /* the phone's message so far, sent in pieces */
    u8 imsi_n, imsi[9];                    /* whom to page: the identity of the last location update */
    u8 call;                               /* NgCall */
    u8 call_cc;                            /* the first octet of the network's messages on it */
    u8 real;                               /* the frontend passes calls and messages on; stays through ng_cell_start */
    u8 call_in;                            /* it is for the phone */
    u8 call_end;                           /* the reason, for a phone that is changing channels when the call is ended */
    u16 call_t;                            /* its age: multiframes on the channel, blocks while paging */
    char call_number[NG_CELL_DIGITS + 2u]; /* a + before it: international */
    u8 sms;                                /* NgSmsState */
    u8 sms_ref;                            /* the last message's reference */
    u16 sms_t;                             /* paging blocks */
    u16 sms_n;
    u8 sms_pdu[NG_SMS_TPDU];
    u8 sms_centre[NG_CELL_CENTRE]; /* where it comes from: length, type and digits */
    u32 sms_got;                   /* messages from the phone, and the last one */
    char sms_number[NG_SMS_DIGITS + 2u], sms_text[NG_SMS_TEXT + 1u];
    u8 sms_out, sms_out_ti, sms_out_ref; /* with real: one from the phone waits */
    u8 sms_submit[NG_SMS_TPDU];
    char dtmf[NG_CELL_DIGITS]; /* keys pressed in a call, for whoever passes them on */
    u8 dtmf_n;
    NgSmsLink sl;
    u8 dl_head, dl_n;
    u8 dl[NG_CELL_DLQ][23]; /* LAPDm frames waiting for the SDCCH */
    u8 pdch;                /* on a packet data channel */
    u8 pdch_was_dl;         /* its last flow was a downlink one */
    u16 pdch_left;          /* on the air: blocks until the cell takes it back */
    u32 pdch_fn;            /* and the frame its next block starts in */
    NgGprs gprs;            /* the network on it; its plmn is the cell's too */
    char name[NG_CELL_NAME + 1];
} NgCell;

/* A cell from the beginning, as when the DSP starts; the level and where
 * the phone's packets go stay. */
void ng_cell_start(NgCell *c);

/* The received level, dBm. */
int ng_cell_level(const NgCell *c);

/* The network's code: 3 digits of the country's, then 2 or 3. Stays through
 * ng_cell_start; without it the test network's, 00101. ENOS knows many
 * networks' names by it. */
void ng_cell_set_network(NgCell *c, const char *digits);

/* The network's name, which the phone hears when it registers: up to
 * NG_CELL_NAME characters that ASCII and GSM's alphabet share. Stays through
 * ng_cell_start; empty, as at the beginning: the phone shows 001 01. */
void ng_cell_set_name(NgCell *c, const char *name);

/* Calls the phone from this number (digits, * and #, a + before them or not; may be empty). 0 if the
 * number is no good, a call is on already or the phone is not registered. */
int ng_cell_call(NgCell *c, const char *number);

/* The other side ends the call; 0 if there is none that can be ended. */
int ng_cell_hang_up(NgCell *c);

/* Sends the phone a text message, see ng_sms_deliver. 0 if number or text are
 * no good, one is on its way already or the phone is not registered. */
int ng_cell_sms(NgCell *c, const char *number, const char *text, const u8 time[7]);

/* The same with a message as a real network sent it: n octets of its
 * SMS-DELIVER, and its centre's address, the length first (24.011 8.2.5.1);
 * NULL: the cell's own. 0 also if it is none. */
int ng_cell_sms_pdu(NgCell *c, const u8 *centre, const u8 *pdu, u32 n);

/* With real set, calls and messages from the phone are not played by the cell
 * but wait for a real network's answer. A call from the phone is then in
 * NG_CALL_SETUP with call_in 0 until ng_cell_alert, ng_cell_connect or
 * ng_cell_end; these return 0 when there is no such call, and the first two
 * until it has its traffic channel. */
int ng_cell_alert(NgCell *c);
int ng_cell_connect(NgCell *c);
/* As ng_cell_hang_up, with the reason (24.008 10.5.4.11). */
int ng_cell_end(NgCell *c, u8 cause);
/* The network has taken the message that waits (sms_out is its length, its
 * SMS-SUBMIT is in sms_submit), cause 0, or refuses it (24.011 8.2.5.4). */
void ng_cell_sms_sent(NgCell *c, u8 cause);

/* The 23 octets of the control channel block that starts in frame fn on
 * timeslot tn; 0 if none does. To be asked once for each. */
int ng_cell_block(NgCell *c, u32 fn, u32 tn, u8 blk[23]);

/* An access burst with this value arrived in frame fn. */
void ng_cell_access(NgCell *c, u32 fn, u8 ra);

/* Which burst of a block the phone sends in frame fn on timeslot tn, 0 to
 * 3; -1 where the cell listens to nothing. And the block, once whole. */
int ng_cell_uplink_burst(const NgCell *c, u32 fn, u32 tn);

/* The traffic channel's fast associated channel, which takes speech's place:
 * its next block, 0 when there is none, and one from the phone. */
#define NG_CELL_TCH_TN 2u
int ng_cell_facch(NgCell *c, u8 blk[23]);
void ng_cell_facch_uplink(NgCell *c, const u8 blk[23]);
void ng_cell_uplink(NgCell *c, u32 tn, const u8 blk[23]);

/* SCH information for frame fn: BSIC, T1, T2 and T3' (44.018 9.1.30). */
void ng_cell_sch(u8 out[4], u8 bsic, u32 fn);

#endif

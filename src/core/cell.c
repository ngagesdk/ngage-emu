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
 *   F0/0x1F from ENOS, before an access: byte 0 the random access
 *       value's fixed bits (its establishment cause), byte 2 how many low
 *       bits the DSP is to draw at random.
 *   F0/0x0C from ENOS: send an access burst; byte 1 is 0 for the first, 1
 *       for a retry, byte 3 the random number of slots to wait (it is not
 *       the access value). ENOS then waits for F0/0x84 (0x514C965C): byte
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
 * The cell broadcasts SI1-SI4 of a test network (MCC 001, MNC 01, LAC 1,
 * cell 1) on ARFCN 0 with no neighbours, and empty paging blocks. With
 * them ENOS camps, finishes cell selection and starts a location update.
 * The cell answers its access with an SDCCH/8 (subchannel 0 on timeslot
 * 1: downlink blocks in frames 0-3 of the 51-multiframe, uplink requests
 * ahead of frames 15-18) and plays the network's side of LAPDm (44.006):
 * a UA to the SABM that carries the location updating request, the
 * location updating accept, the channel release once that is
 * acknowledged, and a UA to the DISC that follows. ENOS then camps again,
 * registered. While camped it reports the received level (NG_CELL_LEVEL)
 * once per 51-multiframe. There is no SACCH yet. */
#include "cell.h"

#include <string.h>

#define FRAME_NUM 3u /* a TDMA frame is 3/650 s (120/26 ms) */
#define FRAME_DEN 650u
#define BLOCK     23u
#define FILL      0x2Bu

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
    FILL, FILL, FILL, FILL        /* rest octets */
};
static const u8 si4[BLOCK] = {
    0x31, 0x06, 0x1C,                                          /* pseudo-length 12, RR, SI4 */
    0x00, 0xF1, 0x10, 0x00, 0x01,                              /* LAI */
    0x00, 0x00,                                                /* cell selection */
    0x00, 0x00, 0x00,                                          /* RACH control */
    FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL, FILL /* rest octets */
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
}

/* A layer-3 message from the phone. */
static void l3_uplink(NgCell *c, const u8 *m, u32 n)
{
    /* Location updating accept (24.008 9.2.13): the cell's LAI. */
    static const u8 lu_accept[7] = { 0x05, 0x02, 0x00, 0xF1, 0x10, 0x00, 0x01 };
    if (n >= 2 && (m[0] & 0x0Fu) == 0x05u && (m[1] & 0x3Fu) == 0x08u && !c->lu) {
        c->lu = 1;
        l2_send_i(c, lu_accept, sizeof lu_accept);
    }
}

/* The phone has acknowledged the network's frames before N(R) nr. */
static void l2_acked(NgCell *c, u8 nr)
{
    /* Channel release (44.018 9.1.7), cause normal event. */
    static const u8 release[3] = { 0x06, 0x0D, 0x00 };
    if (c->lu == 1 && nr == c->vs) {
        c->lu = 2;
        l2_send_i(c, release, sizeof release);
    }
}

/* An uplink LAPDm frame on the SDCCH. */
static void l2_uplink(NgCell *c, const u8 *f)
{
    u8 ctl = f[1];
    u32 n = (u32)f[2] >> 2;
    if ((f[0] & 0x1Cu) != 0) { /* SAPI 0 only */
        return;
    }
    if (n > BLOCK - 3u) {
        n = BLOCK - 3u;
    }
    if ((ctl & 0xEFu) == 0x2Fu) { /* SABM: UA echoes the information */
        c->vs = c->vr = 0;
        l2_queue(c, 0x01, (u8)(0x63u | (ctl & 0x10u)), f + 3, n);
        l3_uplink(c, f + 3, n);
    } else if ((ctl & 1u) == 0) { /* I */
        l2_acked(c, (u8)(ctl >> 5));
        if (((ctl >> 1) & 7u) == c->vr) {
            u8 sent = c->dl_n;
            c->vr = (u8)((c->vr + 1u) & 7u);
            l3_uplink(c, f + 3, n);
            if (c->dl_n == sent) {
                l2_queue(c, 0x01, (u8)(c->vr << 5 | 0x01u), NULL, 0); /* RR */
            }
        }
    } else if ((ctl & 3u) == 1u) { /* RR, RNR, REJ */
        l2_acked(c, (u8)(ctl >> 5));
    } else if ((ctl & 0xEFu) == 0x43u) { /* DISC */
        l2_queue(c, 0x01, (u8)(0x63u | (ctl & 0x10u)), NULL, 0);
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
    static const u8 *const by_tc[8] = { si1, si2, si3, si4, si3, si3, si3, si4 };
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
    send(ctx, 0x80u, pl, sizeof pl);
}

/* Whether frame fn ends something the DSP reports. */
static int frame_work(const NgCell *c, u32 fn)
{
    u32 t51 = fn % 51u;
    if (c->access_want) {
        return 1;
    }
    if (c->sync_want && t51 % 10u == 1u && t51 < 50u) {
        return 1;
    }
    /* Broadcast block 2-5; paging blocks 6-9, 12-15, ... 46-49. */
    if (c->dedicated) {
        return t51 == 3u || t51 == 12u;
    }
    return c->camped && (t51 == 5u || t51 == 20u || (t51 >= 9u && t51 <= 49u && (t51 % 10u == 9u || t51 % 10u == 5u)));
}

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
        send(ctx, 0x84u, pl, sizeof pl);
    }
    if (c->sync_want && t51 % 10u == 1u && t51 < 50u) {
        u8 pl[14];
        int ok = c->sync_arfcn == NG_CELL_ARFCN;
        pl[0] = 0x40;
        pl[1] = 0;
        pl[2] = ok ? 0u : 1u;
        pl[3] = (u8)(fn >> 16);
        pl[4] = (u8)(fn >> 8);
        pl[5] = (u8)fn;
        pl[6] = (u8)(c->sync_arfcn >> 8);
        pl[7] = (u8)c->sync_arfcn;
        pl[8] = pl[9] = 0;
        ng_cell_sch(pl + 10, NG_CELL_BSIC, fn);
        c->sync_want = 0;
        c->sent++;
        send(ctx, 0x80u, pl, sizeof pl);
    }
    if (c->dedicated) {
        if (t51 == 3u) {
            if (c->dl_n) {
                send_block(c, 0x80, fn - 3u, c->dl[c->dl_head], send, ctx);
                c->dl_head = (u8)((c->dl_head + 1u) % NG_CELL_DLQ);
                c->dl_n--;
            } else {
                send_block(c, 0x80, fn - 3u, l2_fill, send, ctx);
            }
        } else if (t51 == 12u) {
            static const u8 rts[1] = { 0x80 };
            c->sent++;
            send(ctx, 0x86u, rts, sizeof rts);
        }
    } else if (c->camped) {
        if (t51 == 5u) {
            send_block(c, 0x50, fn - 3u, bcch_block(fn), send, ctx);
        } else if (t51 == 20u) {
            /* [HYP] once per multiframe: a real DSP's measuring period is
               not known. */
            u8 pl[8] = { 0 };
            pl[2] = pl[3] = (u8)(s8)NG_CELL_LEVEL;
            c->sent++;
            send(ctx, 0xA0u, pl, sizeof pl);
        } else if (t51 >= 9u && t51 <= 49u && (t51 % 10u == 9u || t51 % 10u == 5u)) {
            if (c->assign_want) {
                u8 ia[BLOCK];
                u32 rf = c->access_fn;
                memcpy(ia, imm_assign, BLOCK);
                ia[7] = c->ra;
                ia[8] = (u8)(((rf / 1326u) % 32u) << 3 | ((rf % 51u) >> 3));
                ia[9] = (u8)(((rf % 51u) & 7u) << 5 | (rf % 26u));
                c->assign_want = 0;
                send_block(c, 0x60, fn - 3u, ia, send, ctx);
            } else {
                send_block(c, 0x60, fn - 3u, page_none, send, ctx);
            }
        }
    }
}

void ng_cell_start(NgCell *c, u64 now, u32 cpu_hz)
{
    memset(c, 0, sizeof *c);
    c->on = 1;
    c->hz = cpu_hz;
    c->base_at = now;
}

static int idle(const NgCell *c)
{
    return !c->camped && !c->dedicated && !c->sync_want && !c->access_want;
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
        if (k > c->frame + 1u) {
            c->frame = k - 1u;
        }
    }
    while (frame_at(c, c->frame + 1u) <= now) {
        u32 fn = (u32)(c->frame % NG_CELL_HYPER);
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
            send(ctx, 0x86u, up, sizeof up);
        }
        if (n >= 4) {
            c->sync_arfcn = (u16)(pl[2] << 8 | pl[3]);
            c->sync_want = 1;
            c->camped = 0;
        }
        break;
    case 0x02: /* serving cell set-up */
        if (n >= 13) {
            u8 ack = (u8)((pl[12] >> 6) & 1u);
            c->camped = 1;
            if (pl[8] == 0x80u && !c->dedicated) {
                c->dl_n = 0;
                c->lu = 0;
            }
            c->dedicated = pl[8] == 0x80u;
            c->sent++;
            send(ctx, 0x89u, &ack, 1);
        }
        break;
    case 0x1B: /* an uplink block: byte 1 the channel, 4-26 the frame */
        if (n >= 4u + BLOCK && c->dedicated && pl[1] == 0x80u) {
            l2_uplink(c, pl + 4);
        }
        break;
    case 0x1F: /* random access parameters */
        if (n >= 3) {
            c->ra_base = pl[0];
            c->ra_bits = pl[2] > 8u ? 8u : pl[2];
        }
        break;
    case 0x0C: /* access burst: the DSP draws the random bits */
        c->seed = c->seed * 1103515245u + 12345u;
        c->ra = (u8)(c->ra_base |
                     ((c->seed >> 16) & ((1u << c->ra_bits) - 1u)));
        c->access_want = 1;
        break;
    default:
        break;
    }
}

u64 ng_cell_next(const NgCell *c)
{
    u64 k;
    if (!c->on || idle(c)) {
        return ~(u64)0;
    }
    for (k = c->frame; k < c->frame + 52u; k++) {
        if (frame_work(c, (u32)(k % NG_CELL_HYPER))) {
            return frame_at(c, k + 1u);
        }
    }
    return frame_at(c, c->frame + 1u);
}

u32 ng_cell_fn(const NgCell *c)
{
    return (u32)(c->frame % NG_CELL_HYPER);
}

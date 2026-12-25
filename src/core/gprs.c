/* ngage-emu: the network's side of GPRS in the simulated cell.
 *
 * From the bottom up (3GPP numbers of what the phone's firmware follows):
 *
 *   RLC/MAC (44.060)  one uplink and one downlink temporary block flow in
 *       acknowledged mode, with dynamic allocation: the phone sends when a
 *       downlink block carries its uplink state flag, or in the block a
 *       poll reserves 13 frames later.
 *   LLC (44.064)      unconfirmed frames without ciphering, and the answer
 *       to an XID negotiation.
 *   GMM, SM (24.008)  attach, routing area update, detach; activation and
 *       deactivation of one PDP context with a fixed address.
 *   SNDCP (44.065)    unacknowledged N-PDUs in segments, no compression.
 *
 * Any phone and any access point name is accepted, as with the location
 * update in cell.c. */
#include "gprs.h"

#include "log.h"

#include <string.h>

#define FILL     0x2Bu
#define CTRL     23u /* a control block's length (CS-1) */
#define UL_TFI   5u
#define DL_TFI   9u
#define NO_USF   7u
#define PTMSI    0xC0000001u /* the identity the phone is given */
#define POLL_AT  16u         /* data blocks between acknowledgements */
#define SN       127u        /* sequence numbers are modulo 128 */
#define SAPI_GMM 1u
#define N201     500u /* longest information field of a UI frame, default */
#define HYPER    2715648u

/* Bits, most significant first, over a block filled with the padding
 * pattern. */
typedef struct Bits
{
    u8 *p;
    u32 at;
} Bits;

static void put(Bits *b, u32 v, u32 n)
{
    while (n--) {
        u8 m = (u8)(0x80u >> (b->at & 7u));
        if ((v >> n) & 1u) {
            b->p[b->at >> 3] |= m;
        } else {
            b->p[b->at >> 3] &= (u8)~m;
        }
        b->at++;
    }
}

/* A bit coded H: the opposite of the padding (44.018, rest octets). */
static void put_h(Bits *b)
{
    put(b, ((FILL >> (7u - (b->at & 7u))) & 1u) ^ 1u, 1);
}

static u32 get(const u8 *p, u32 *at, u32 n)
{
    u32 v = 0;
    while (n--) {
        v = v << 1 | (((u32)p[*at >> 3] >> (7u - (*at & 7u))) & 1u);
        (*at)++;
    }
    return v;
}

static u32 be32(const u8 *p)
{
    return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
}

static void put32(u8 *p, u32 v)
{
    p[0] = (u8)(v >> 24);
    p[1] = (u8)(v >> 16);
    p[2] = (u8)(v >> 8);
    p[3] = (u8)v;
}

static void log_hex(const char *what, const u8 *p, u32 n)
{
    static const char digit[] = "0123456789ABCDEF";
    char hex[3 * 80 + 1];
    u32 k;
    if (!ng_log_enabled(NG_LOG_DEBUG)) {
        return;
    }
    for (k = 0; k < n && k < 80u; k++) {
        hex[3u * k] = digit[p[k] >> 4];
        hex[3u * k + 1u] = digit[p[k] & 15u];
        hex[3u * k + 2u] = ' ';
    }
    hex[3u * k] = 0;
    ng_log(NG_LOG_DEBUG, "gprs: %s (%u): %s", what, (unsigned)n, hex);
}

/* ---- LLC ---------------------------------------------------------------- */

u32 ng_gprs_fcs(const u8 *p, u32 n)
{
    /* x^24+x^23+x^21+x^20+x^19+x^17+x^16+x^15+x^13+x^8+x^7+x^5+x^4+x^2+1,
       least significant bit first. */
    u32 crc = 0xFFFFFFu;
    while (n--) {
        int i;
        crc ^= *p++;
        for (i = 0; i < 8; i++) {
            crc = (crc & 1u) ? (crc >> 1) ^ 0xAD85DDu : crc >> 1;
        }
    }
    return ~crc & 0xFFFFFFu;
}

/* Queues an LLC frame: hn octets of header, n of information. */
static int llc_queue(NgGprs *g, const u8 *head, u32 hn, const u8 *info, u32 n)
{
    u32 k = (g->q_head + g->q_n) % NG_GPRS_FRAMES, crc;
    u8 *f = g->q[k];
    if (g->q_n >= NG_GPRS_FRAMES || hn + n + 3u > NG_GPRS_FRAME) {
        return 0;
    }
    memcpy(f, head, hn);
    if (n) {
        memcpy(f + hn, info, n);
    }
    crc = ng_gprs_fcs(f, hn + n);
    f[hn + n] = (u8)crc;
    f[hn + n + 1u] = (u8)(crc >> 8);
    f[hn + n + 2u] = (u8)(crc >> 16);
    g->q_len[k] = (u16)(hn + n + 3u);
    g->q_n++;
    return 1;
}

/* Sends information in an unconfirmed frame (UI, a command). */
static void llc_ui(NgGprs *g, u32 sapi, const u8 *info, u32 n)
{
    u8 h[3];
    u32 nu = g->vu[sapi & 15u];
    h[0] = (u8)(0x40u | sapi);
    h[1] = (u8)(0xC0u | nu >> 6);
    h[2] = (u8)(nu << 2 | 1u); /* not ciphered, whole frame protected */
    if (llc_queue(g, h, 3, info, n)) {
        g->vu[sapi & 15u] = (u16)((nu + 1u) & 511u);
    }
}

/* ---- GMM and SM --------------------------------------------------------- */

/* The routing area: the cell's location area, RAC 1. */
static const u8 rai[6] = { 0x00, 0xF1, 0x10, 0x00, 0x01, 0x01 };

static u32 put_ptmsi(u8 *r, u32 k)
{
    r[k] = 0x18;
    r[k + 1u] = 0x05;
    r[k + 2u] = 0xF4;
    put32(r + k + 3, PTMSI);
    return k + 7u;
}

static void gmm_uplink(NgGprs *g, const u8 *m, u32 n)
{
    u8 r[40];
    u32 k = 0;
    if (n < 2) {
        return;
    }
    ng_log(NG_LOG_INFO, "gprs: mobility message 0x%02X from the phone", (unsigned)m[1]);
    r[k++] = 0x08;
    switch (m[1]) {
    case 0x01: /* attach request */
        g->attached = 1;
        g->pdp = 0;
        memset(g->vu, 0, sizeof g->vu);
        r[k++] = 0x02;
        r[k++] = 0x01; /* GPRS only attached, no forced standby */
        r[k++] = 0x49; /* periodic update: 54 minutes */
        r[k++] = 0x04; /* radio priority for SMS */
        memcpy(r + k, rai, 6);
        k = put_ptmsi(r, k + 6u);
        break;
    case 0x03: /* attach complete */
        g->attached = 2;
        return;
    case 0x05: /* detach request */
        g->attached = 0;
        g->pdp = 0;
        if (n < 3 || (m[2] & 0x08u)) {
            return; /* switching off: no answer */
        }
        r[k++] = 0x06;
        r[k++] = 0x00;
        break;
    case 0x08: /* routing area update request */
        if (!g->attached) {
            r[k++] = 0x0B; /* reject: implicitly detached, so it attaches again */
            r[k++] = 0x0A;
            r[k++] = 0x00;
            break;
        }
        r[k++] = 0x09;
        r[k++] = 0x00; /* routing area updated */
        r[k++] = 0x49;
        memcpy(r + k, rai, 6);
        k = put_ptmsi(r, k + 6u);
        break;
    default:
        return;
    }
    llc_ui(g, SAPI_GMM, r, k);
}

/* Protocol configuration options (24.008 10.5.6.3) for the accept: the name
 * servers, in the answer to the phone's IPCP request. */
static u32 put_pco(u8 *o, const u8 *in, u32 n)
{
    u32 i = 1, k = 0, end;
    u8 id = 1;
    while (i + 3u <= n) {
        u32 len = in[i + 2];
        if (in[i] == 0x80u && in[i + 1] == 0x21u && len >= 4 && i + 3u + len <= n) {
            id = in[i + 4];
        }
        i += 3u + len;
    }
    o[k++] = 0x27;
    k++;
    o[k++] = 0x80;
    o[k++] = 0x80; /* IPCP */
    o[k++] = 0x21;
    o[k++] = 16;
    o[k++] = 0x03; /* configure-nak: these are the values to use */
    o[k++] = id;
    o[k++] = 0;
    o[k++] = 16;
    o[k++] = 129; /* primary name server */
    o[k++] = 6;
    put32(o + k, NG_GPRS_DNS);
    k += 4;
    o[k++] = 131; /* secondary */
    o[k++] = 6;
    put32(o + k, NG_GPRS_DNS);
    end = k + 4u;
    o[1] = (u8)(end - 2u);
    return end;
}

/* Activate PDP context request: accept it with the quality of service asked
 * for. */
static void sm_activate(NgGprs *g, const u8 *m, u32 n)
{
    u8 r[80], *q;
    const u8 *opt = NULL;
    u32 optn = 0, qn, i, k = 0;
    if (n < 6) {
        return;
    }
    qn = m[4];
    i = 5u + qn;
    if (qn < 3 || qn > 16 || i >= n) {
        return;
    }
    i += 1u + m[i]; /* the address asked for */
    while (i + 2u <= n) {
        if (m[i] == 0x27u && i + 2u + m[i + 1] <= n) {
            opt = m + i + 2;
            optn = m[i + 1];
        }
        i += 2u + m[i + 1];
    }
    g->nsapi = (u8)(m[2] & 15u);
    g->sapi = (u8)(m[3] & 15u);
    g->pdp = 1;
    g->rx_n = 0;
    g->rx_seg = 0xFF;
    r[k++] = (u8)(m[0] ^ 0x80u);
    r[k++] = 0x42;
    r[k++] = g->sapi;
    r[k++] = (u8)qn;
    q = r + k;
    memcpy(q, m + 5, qn);
    k += qn;
    /* Values for what the phone left to the network. */
    if (!(q[0] & 0x38u)) {
        q[0] |= 0x20u; /* delay class 4, best effort */
    }
    if (!(q[0] & 0x07u)) {
        q[0] |= 0x03u; /* unacknowledged LLC, acknowledged RLC */
    }
    if (!(q[1] & 0xF0u)) {
        q[1] |= 0x40u; /* peak throughput 8000 octets/s */
    }
    if (!(q[1] & 0x07u)) {
        q[1] |= 0x02u; /* normal priority */
    }
    if (!(q[2] & 0x1Fu)) {
        q[2] |= 0x1Fu; /* mean throughput: best effort */
    }
    r[k++] = 0x01; /* radio priority */
    r[k++] = 0x2B; /* PDP address: IPv4 */
    r[k++] = 6;
    r[k++] = 0x01;
    r[k++] = 0x21;
    put32(r + k, NG_GPRS_ADDR);
    k += 4;
    if (opt) {
        k += put_pco(r + k, opt, optn);
    }
    llc_ui(g, SAPI_GMM, r, k);
}

static void sm_uplink(NgGprs *g, const u8 *m, u32 n)
{
    if (n < 2) {
        return;
    }
    ng_log(NG_LOG_INFO, "gprs: session message 0x%02X from the phone", (unsigned)m[1]);
    if (m[1] == 0x41) {
        sm_activate(g, m, n);
    } else if (m[1] == 0x46) { /* deactivate PDP context request */
        u8 r[2];
        g->pdp = 0;
        r[0] = (u8)(m[0] ^ 0x80u); /* the same transaction, from the other end */
        r[1] = 0x47;
        llc_ui(g, SAPI_GMM, r, 2);
    }
}

/* ---- SNDCP -------------------------------------------------------------- */

static void sndcp_uplink(NgGprs *g, const u8 *p, u32 n)
{
    u32 i = 1;
    if (n < 4 || !g->pdp || (p[0] & 15u) != g->nsapi || !(p[0] & 0x20u)) {
        return;
    }
    if (p[0] & 0x40u) {
        i = 2; /* first segment: names the compression in use, none */
        g->rx_n = 0;
        g->rx_seg = 0;
    }
    if ((p[i] >> 4) != g->rx_seg || i + 2u > n || g->rx_n + (n - i - 2u) > sizeof g->rx) {
        g->rx_seg = 0xFF; /* lost a segment: drop the packet */
        return;
    }
    i += 2;
    memcpy(g->rx + g->rx_n, p + i, n - i);
    g->rx_n = (u16)(g->rx_n + (n - i));
    g->rx_seg = (u8)((g->rx_seg + 1u) & 15u);
    if (!(p[0] & 0x10u)) {
        g->rx_seg = 0xFF;
        if (g->ip) {
            g->ip(g->ip_ctx, g->rx, g->rx_n);
        }
    }
}

int ng_gprs_ip_in(NgGprs *g, const u8 *pkt, u32 n)
{
    u32 off = 0, seg = 0;
    if (!g->pdp || !n || n > NG_GPRS_MTU) {
        return -1;
    }
    if (g->q_n + n / (N201 - 4u) + 3u > NG_GPRS_FRAMES) {
        return 0;
    }
    while (off < n) {
        u8 f[N201];
        u32 h = off ? 3u : 4u, k = n - off, i = 0;
        int more = k > N201 - h;
        if (more) {
            k = N201 - h;
        }
        f[i++] = (u8)((off ? 0u : 0x40u) | 0x20u | (more ? 0x10u : 0u) | g->nsapi);
        if (!off) {
            f[i++] = 0;
        }
        f[i++] = (u8)(seg << 4 | ((g->npdu >> 8) & 15u));
        f[i++] = (u8)g->npdu;
        memcpy(f + i, pkt + off, k);
        llc_ui(g, g->sapi, f, i + k);
        off += k;
        seg++;
    }
    g->npdu = (u16)((g->npdu + 1u) & 4095u);
    return 1;
}

/* A whole LLC frame from the phone. */
static void llc_uplink(NgGprs *g, const u8 *f, u32 n)
{
    u32 sapi;
    log_hex("LLC up", f, n);
    if (n < 5) {
        return;
    }
    n -= 3;
    if (ng_gprs_fcs(f, n) != ((u32)f[n] | (u32)f[n + 1u] << 8 | (u32)f[n + 2u] << 16)) {
        g->bad_frames++;
        ng_log(NG_LOG_INFO, "gprs: frame of %u octets with a wrong check sequence", (unsigned)n);
        return;
    }
    sapi = f[0] & 15u;
    if ((f[1] & 0xE0u) == 0xC0u && n > 3) { /* UI */
        if (sapi != SAPI_GMM) {
            if (sapi == g->sapi) {
                sndcp_uplink(g, f + 3, n - 3u);
            }
        } else if ((f[3] & 15u) == 0x08u) {
            gmm_uplink(g, f + 3, n - 3u);
        } else if ((f[3] & 15u) == 0x0Au) {
            sm_uplink(g, f + 3, n - 3u);
        }
    } else if ((f[1] & 0xEFu) == 0xEBu && !(f[0] & 0x40u)) { /* XID command: agree */
        u8 h[2];
        h[0] = (u8)sapi;
        h[1] = f[1];
        (void)llc_queue(g, h, 2, f + 2, n - 2u);
    }
}

/* ---- RLC/MAC: uplink ---------------------------------------------------- */

static void asm_add(NgGprs *g, const u8 *p, u32 n)
{
    if (g->asm_n + n > sizeof g->asm_buf) {
        g->asm_n = 0;
        return;
    }
    memcpy(g->asm_buf + g->asm_n, p, n);
    g->asm_n = (u16)(g->asm_n + n);
}

static void asm_end(NgGprs *g)
{
    if (g->asm_n) {
        llc_uplink(g, g->asm_buf, g->asm_n);
    }
    g->asm_n = 0;
}

/* An uplink data block in its turn: puts its LLC segments together
 * (44.060 10.4.13-10.4.14, length indicators). */
static void ul_take(NgGprs *g, const u8 *b, u32 n, int last)
{
    u32 i = 3, k, cnt = 0;
    int e = b[2] & 1;
    while (!e && i < n) {
        e = b[i++] & 1;
        cnt++;
    }
    if (b[1] & 1u) { /* TI: the TLLI */
        i += 4;
    }
    for (k = 0; k < cnt && i <= n; k++) {
        u32 li = b[3u + k] >> 2;
        if (!li) {
            break; /* the frame fills the block and goes on in the next */
        }
        if (i + li > n) {
            g->asm_n = 0;
            return;
        }
        asm_add(g, b + i, li);
        asm_end(g);
        i += li;
        if (!(b[3u + k] & 2u)) {
            return; /* no more frames in this block */
        }
    }
    if (i < n) {
        asm_add(g, b + i, n - i);
    }
    if (last) {
        asm_end(g);
    }
}

static void ul_data(NgGprs *g, const u8 *b, u32 n)
{
    u32 cv = (b[0] >> 2) & 15u, bsn = b[2] >> 1;
    if (!g->ul || ((b[1] >> 1) & 31u) != UL_TFI) {
        return;
    }
    if (b[1] & 1u) {
        u32 i = 3;
        int e = b[2] & 1;
        while (!e && i < n) {
            e = b[i++] & 1;
        }
        if (i + 4u <= n) {
            if (g->ul_tlli == 1) {
                g->ul_ack = 1; /* resolve the contention at once */
            }
            g->tlli = be32(b + i);
            g->ul_tlli = 2;
        }
    }
    if (((bsn - g->ul_vr) & SN) < NG_GPRS_WINDOW && !g->ul_have[bsn] && g->ul == 1) {
        g->ul_have[bsn] = 1;
        g->ul_size[bsn] = (u8)n;
        memcpy(g->ul_blk[bsn], b, n);
        if (((bsn - g->ul_vh) & SN) < NG_GPRS_WINDOW) {
            g->ul_vh = (u8)((bsn + 1u) & SN);
        }
        if (cv == 0) {
            g->ul_end = 1;
            g->ul_last = (u8)bsn;
        }
        while (g->ul == 1 && g->ul_have[g->ul_vr]) {
            u32 v = g->ul_vr;
            int last = g->ul_end && g->ul_last == v;
            g->ul_have[(v - NG_GPRS_WINDOW) & SN] = 0;
            g->ul_vr = (u8)((v + 1u) & SN);
            if (last) {
                g->ul = 2;
                g->ul_ack = 1;
            }
            ul_take(g, g->ul_blk[v], g->ul_size[v], last);
        }
    }
    if (++g->ul_count >= POLL_AT || (cv == 0 && g->ul == 1)) {
        g->ul_ack = 1;
    }
}

static void dl_finish(NgGprs *g)
{
    g->dl = g->dl_vs = g->dl_va = 0;
    g->dl_since = g->dl_retry = 0;
    memset(g->dl_state, 0, sizeof g->dl_state);
}

/* Packet downlink ack/nack (44.060 11.2.6), from its TFI on. */
static void dl_acked(NgGprs *g, const u8 *b, u32 at)
{
    u32 final, ssn, i;
    if (get(b, &at, 5) != DL_TFI) {
        return;
    }
    final = get(b, &at, 1);
    ssn = get(b, &at, 7);
    g->dl_retry = 0;
    for (i = 0; i < 64u; i++) {
        u32 sn = (ssn - 64u + i) & SN, got = get(b, &at, 1);
        if (g->dl && ((sn - g->dl_va) & SN) < ((g->dl_vs - (u32)g->dl_va) & SN) &&
            g->dl_state[sn] != 3) {
            g->dl_state[sn] = got ? 3 : 2;
        }
    }
    while (g->dl_va != g->dl_vs && g->dl_state[g->dl_va] == 3) {
        g->dl_state[g->dl_va] = 0;
        g->dl_va = (u8)((g->dl_va + 1u) & SN);
    }
    if (final && g->dl == 2) {
        dl_finish(g);
    }
    if (get(b, &at, 1) && !g->ul) { /* channel request description */
        g->ul_assign = 1;
    }
}

void ng_gprs_uplink(NgGprs *g, const u8 *b, u32 n)
{
    u32 at = 8;
    if (n < CTRL || n > NG_GPRS_BLOCK) {
        return;
    }
    g->blocks_up++;
    if (!(b[0] & 0xC0u)) {
        ul_data(g, b, n);
        return;
    }
    if (g->poll_on) {
        g->poll_on = 0; /* the answer */
    }
    switch (get(b, &at, 6)) {
    case 1: /* packet control acknowledgement */
        if (g->ul_poll) {
            g->ul = 0;
            g->ul_poll = 0;
        }
        break;
    case 2:
        dl_acked(g, b, at);
        break;
    default:
        log_hex("control up", b, n);
        break;
    }
}

static void ul_start(NgGprs *g, u8 contention)
{
    g->ul = 1;
    g->ul_vr = g->ul_vh = g->ul_count = 0;
    g->ul_ack = g->ul_poll = g->ul_end = 0;
    g->ul_tlli = contention;
    g->ul_assign = 0;
    g->asm_n = 0;
    memset(g->ul_have, 0, sizeof g->ul_have);
}

/* ---- RLC/MAC: assignments ----------------------------------------------- */

static Bits assign_head(u8 blk[23], u8 mode, u32 arfcn, u32 bsic)
{
    Bits b;
    memset(blk + 12, FILL, 11);
    blk[3] = mode;
    blk[4] = (u8)(1u << 3 | NG_GPRS_TN); /* packet channel description */
    blk[5] = (u8)((bsic & 7u) << 5 | (arfcn >> 8));
    blk[6] = (u8)arfcn;
    blk[10] = 0; /* timing advance */
    blk[11] = 0; /* no mobile allocation */
    b.p = blk;
    b.at = 12 * 8;
    put_h(&b);
    put_h(&b);
    return b;
}

void ng_gprs_assign_uplink(NgGprs *g, u8 blk[23], u32 arfcn, u32 bsic)
{
    Bits b = assign_head(blk, 0x10, arfcn, bsic);
    put(&b, 0, 2); /* packet uplink assignment */
    put(&b, 1, 1);
    put(&b, UL_TFI, 5);
    put(&b, 0, 1); /* no polling */
    put(&b, 0, 1); /* dynamic allocation */
    put(&b, NG_GPRS_USF, 3);
    put(&b, 0, 1); /* the flag is good for one block */
    put(&b, 0, 1); /* no power control parameters */
    put(&b, 0, 2); /* CS-1 */
    put(&b, 0, 1);
    put(&b, 0, 1); /* no alpha */
    put(&b, 0, 5); /* gamma */
    put(&b, 0, 2); /* no timing advance index, no starting time */
    ng_gprs_idle(g);
    ul_start(g, 1);
}

void ng_gprs_assign_downlink(NgGprs *g, u8 blk[23], u32 arfcn, u32 bsic)
{
    Bits b = assign_head(blk, 0x30, arfcn, bsic);
    put(&b, 1, 2); /* packet downlink assignment */
    put(&b, g->tlli, 32);
    put(&b, 1, 1);
    put(&b, DL_TFI, 5);
    put(&b, 0, 1); /* acknowledged mode */
    put(&b, 0, 1); /* no alpha */
    put(&b, 0, 5); /* gamma */
    put(&b, 0, 1); /* no polling */
    put(&b, 1, 1); /* the timing advance is valid */
    put(&b, 0, 3);
    ng_gprs_idle(g);
    g->dl = 1;
    g->dl_wait = 4;
}

void ng_gprs_idle(NgGprs *g)
{
    dl_finish(g);
    g->dl_off = 0; /* a frame that was cut off is sent from its start */
    g->ul = g->ul_ack = g->ul_poll = g->ul_assign = 0;
    g->poll_on = g->usf_on = 0;
}

int ng_gprs_waiting(const NgGprs *g)
{
    return g->q_n != 0;
}

/* ---- RLC/MAC: downlink -------------------------------------------------- */

/* Makes the next data block from the queue. */
static void dl_make(NgGprs *g)
{
    u32 i = 3, h = 2, dn = 0, sn = g->dl_vs;
    u8 *b = g->dl_blk[sn], data[NG_GPRS_BLOCK];
    memset(b, FILL, NG_GPRS_BLOCK);
    b[0] = 0;
    b[1] = (u8)(DL_TFI << 1);
    b[2] = (u8)(sn << 1);
    /* Length indicators come before the data, so the segments are collected
       apart; h is the octet whose extension bit is still open. */
    for (;;) {
        const u8 *f = g->q[g->q_head] + g->dl_off;
        u32 room = CTRL - i - dn, left = (u32)g->q_len[g->q_head] - g->dl_off, k = left;
        int done = 1;
        if (left > room || (left == room && g->q_n == 1u)) {
            k = room; /* to the end of the block, no indicator */
        } else {
            /* A frame that would just fit but for its indicator says 0 and
               goes on in the next block. */
            b[i] = left == room ? 0u : (u8)(left << 2);
            h = i++;
            k = left == room ? left - 1u : left;
            done = left == room;
        }
        memcpy(data + dn, f, k);
        dn += k;
        g->dl_off = (u16)(g->dl_off + k);
        if (k == left) {
            g->q_head = (u8)((g->q_head + 1u) % NG_GPRS_FRAMES);
            g->q_n--;
            g->dl_off = 0;
        }
        if (done || !g->q_n || CTRL - i - dn < 2u) {
            b[h] |= 1u;
            break;
        }
        b[h] |= 2u; /* another frame follows */
    }
    memcpy(b + i, data, dn);
    if (!g->q_n) {
        b[1] |= 1u; /* final block */
        g->dl = 2;
    }
    g->dl_vs = (u8)((sn + 1u) & SN);
}

/* Reserves the uplink block 13 frames on for an answer; returns the bit
 * that says so in the block at frame fn. */
static u8 poll(NgGprs *g, u32 fn, u8 what)
{
    if (g->poll_on) {
        return 0;
    }
    g->poll_on = 1;
    g->poll_fn = (fn + 13u) % HYPER;
    g->poll_what = what;
    return 0x08;
}

/* Starts a control block: its type, then page mode normal. */
static Bits control(u8 *out, u32 type)
{
    Bits b;
    memset(out, FILL, CTRL);
    out[0] = 0x40;
    b.p = out;
    b.at = 8;
    put(&b, type, 6);
    put(&b, 0, 2);
    return b;
}

/* Packet uplink ack/nack (44.060 11.2.28). */
static void make_ul_ack(NgGprs *g, u32 fn, u8 *out)
{
    Bits b = control(out, 0x09);
    u32 i, ssn = g->ul_vh;
    int final = g->ul == 2;
    put(&b, 0, 2); /* no persistence level; what follows is the TFI */
    put(&b, UL_TFI, 5);
    put(&b, 0, 1);
    put(&b, 0, 2); /* CS-1 */
    put(&b, final ? 1u : 0u, 1);
    put(&b, ssn, 7);
    for (i = 0; i < 64u; i++) {
        put(&b, g->ul_have[(ssn - 64u + i) & SN], 1);
    }
    if (g->ul_tlli) {
        put(&b, 1, 1);
        put(&b, g->tlli, 32);
    } else {
        put(&b, 0, 1);
    }
    put(&b, 0, 4);
    g->ul_ack = 0;
    g->ul_count = 0;
    if (final) {
        out[0] |= poll(g, fn, 2);
        g->ul_poll = 1;
    }
}

/* Packet downlink assignment (44.060 11.2.7). */
static void make_dl_assign(NgGprs *g, u8 *out)
{
    Bits b = control(out, 0x02);
    put(&b, 0, 1); /* no persistence level */
    put(&b, 2, 2); /* the phone's TLLI */
    put(&b, g->tlli, 32);
    put(&b, 0, 1);
    put(&b, 0, 2); /* dynamic allocation */
    put(&b, 0, 1); /* acknowledged mode */
    put(&b, 1, 1); /* the last flow is over */
    put(&b, 0x80u >> NG_GPRS_TN, 8);
    put(&b, 1, 1);
    put(&b, 0, 6); /* timing advance 0 */
    put(&b, 0, 1);
    put(&b, 0, 1); /* no power control mode */
    put(&b, 0, 1); /* same frequency */
    put(&b, 1, 1);
    put(&b, DL_TFI, 5);
    put(&b, 0, 4);
    g->dl = 1;
    g->dl_wait = 4;
}

/* Packet uplink assignment (44.060 11.2.29). */
static void make_ul_assign(NgGprs *g, u8 *out)
{
    Bits b = control(out, 0x0A);
    put(&b, 0, 1);
    put(&b, 2, 2); /* the phone's TLLI */
    put(&b, g->tlli, 32);
    put(&b, 0, 1);
    put(&b, 0, 2); /* CS-1 */
    put(&b, 0, 1);
    put(&b, 1, 1);
    put(&b, 0, 6); /* timing advance 0 */
    put(&b, 0, 1);
    put(&b, 0, 1); /* same frequency */
    put(&b, 1, 2); /* dynamic allocation */
    put(&b, 0, 1);
    put(&b, 0, 1);
    put(&b, 0, 1); /* the flag is good for one block */
    put(&b, 1, 1);
    put(&b, UL_TFI, 5);
    put(&b, 0, 1);
    put(&b, 0, 1);
    put(&b, 0, 1);
    put(&b, 0, NG_GPRS_TN);
    put(&b, 1, 1);
    put(&b, NG_GPRS_USF, 3);
    put(&b, 0, 7u - NG_GPRS_TN);
    ul_start(g, 0);
}

/* The data block to send now: one the phone missed, else a new one, else,
 * with nothing new, the oldest it has not acknowledged. -1 for none. */
static int dl_pick(NgGprs *g)
{
    u32 i, used = (g->dl_vs - (u32)g->dl_va) & SN;
    for (i = 0; i < used; i++) {
        u32 sn = (g->dl_va + i) & SN;
        if (g->dl_state[sn] == 2) {
            return (int)sn;
        }
    }
    if (g->dl == 1 && used < NG_GPRS_WINDOW && g->q_n) {
        dl_make(g);
        return (int)((g->dl_va + used) & SN);
    }
    return used && !g->poll_on ? (int)g->dl_va : -1;
}

u32 ng_gprs_downlink(NgGprs *g, u32 fn, u8 out[NG_GPRS_BLOCK], u8 *cs)
{
    int sn = -1;
    *cs = 1;
    if (g->poll_on && (fn + HYPER - g->on_air - g->poll_fn) % HYPER < HYPER / 2u) {
        /* The answer did not come. */
        g->poll_on = 0;
        if (g->poll_what == 2) {
            g->ul_poll = 0;
            g->ul_ack = g->ul == 2;
        } else if (++g->dl_retry > 8u) {
            dl_finish(g);
        }
    }
    if (g->ul_ack && (g->ul == 1 || !g->poll_on)) {
        make_ul_ack(g, fn, out);
    } else if (g->ul_assign) {
        make_ul_assign(g, out);
    } else if (!g->dl && g->q_n && g->ul_tlli != 1 && !(g->on_air && g->ul == 2)) {
        /* On the air not between the phone's last block and its answer to the
           last acknowledgement: it takes that for the end of the channel and
           looks for the next assignment on the common channel. */
        make_dl_assign(g, out);
    } else {
        if (g->dl && g->dl_wait) {
            g->dl_wait--;
        } else if (g->dl) {
            sn = dl_pick(g);
        }
        if (sn >= 0) {
            g->dl_state[sn] = 1;
            memcpy(out, g->dl_blk[sn], CTRL);
            if (++g->dl_since >= POLL_AT || g->dl == 2) {
                u8 p = poll(g, fn, 1);
                out[0] |= p;
                if (p) {
                    g->dl_since = 0;
                }
            }
        } else {
            (void)control(out, 0x25); /* packet downlink dummy control block */
        }
    }
    /* Give the phone the next uplink block. */
    g->usf_on = g->ul == 1;
    out[0] |= g->usf_on ? NG_GPRS_USF : NO_USF;
    g->blocks_down++;
    return CTRL;
}

int ng_gprs_grant(const NgGprs *g, u32 fn)
{
    return g->usf_on && !(g->poll_on && g->poll_fn == fn);
}

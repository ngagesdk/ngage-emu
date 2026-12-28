/* The network's side of GPRS (gprs.h), driven with radio blocks the phone's
 * modem firmware sent. */
#include "gprs.h"
#include "test.h"

#include <string.h>

#define BLK 23u

static NgGprs g_g;
static u8 g_ip[NG_GPRS_MTU];
static u32 g_ip_n;

static void on_ip(void *ctx, const u8 *pkt, u32 n)
{
    (void)ctx;
    memcpy(g_ip, pkt, n);
    g_ip_n = n;
}

/* An uplink flow from its assignment to its acknowledgement. */
static void send_up(NgGprs *g, u32 *fn, const u8 (*b)[BLK], u32 n)
{
    u8 ia[BLK] = { 0 }, out[NG_GPRS_BLOCK], cs;
    u32 i, granted = 0, final = 0;
    ng_gprs_assign_uplink(g, ia, 0, 0);
    CHECK_EQ("assigned timeslot", ia[4], 1u << 3 | NG_GPRS_TN);
    for (i = 0; i < 40u && !final; i++) {
        CHECK_EQ("CS-1 blocks", ng_gprs_downlink(g, *fn, out, &cs), BLK);
        CHECK_EQ("and their scheme", cs, 1);
        if (out[0] >> 6 == 1 && (out[1] >> 2) == 0x09u && (out[0] & 8u)) {
            final = 1; /* the final acknowledgement, polled */
        }
        *fn += *fn % 13u == 8u ? 5u : 4u;
        if (granted < n && (out[0] & 7u) == NG_GPRS_USF && !(g->poll_on && g->poll_fn == *fn)) {
            ng_gprs_uplink(g, b[granted++], BLK);
        }
    }
    CHECK_EQ("every block was called for", granted, n);
    CHECK_EQ("the flow is acknowledged", final, 1);
    ng_gprs_idle(g);
}

/* Takes a downlink flow and puts its one LLC frame together; acknowledges
 * it as the phone does. Returns the frame's length. */
static u32 take_down(NgGprs *g, u32 *fn, u8 *f)
{
    static const u8 ack[BLK] = { 0x41, 0x09, 0x30, 0x7F, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xEC,
                                 0xC0, 0x00, 0x0B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B };
    u8 ia[BLK] = { 0 }, out[NG_GPRS_BLOCK], cs;
    u32 i, n = 0;
    if (!ng_gprs_waiting(g)) {
        return 0;
    }
    ng_gprs_assign_downlink(g, ia, 0, 0);
    for (i = 0; i < 60u; i++) {
        ng_gprs_downlink(g, *fn, out, &cs);
        *fn += *fn % 13u == 8u ? 5u : 4u;
        if (out[0] >> 6) {
            continue;
        }
        if (out[2] & 1u) { /* no length: all of it */
            memcpy(f + n, out + 3, 20);
            n += 20;
        } else {
            memcpy(f + n, out + 4, out[3] >> 2);
            n += out[3] >> 2;
        }
        if (out[1] & 1u) {
            CHECK_EQ("the last block is polled", out[0] & 8u, 8);
            ng_gprs_uplink(g, ack, BLK);
            break;
        }
    }
    CHECK_EQ("the flow ended", g->dl, 0);
    ng_gprs_idle(g);
    return n;
}

void test_gprs(void)
{
    static const u8 attach[3][BLK] = {
        { 0x05, 0x0B, 0x01, 0x78, 0x00, 0x30, 0x39, 0x01, 0xC0, 0x01, 0x08, 0x01,
          0x01, 0xE4, 0x71, 0x07, 0x02, 0x08, 0x09, 0x10, 0x10, 0x10, 0x32 },
        { 0x05, 0x0B, 0x03, 0x78, 0x00, 0x30, 0x39, 0x54, 0x76, 0x98, 0x00, 0xF0,
          0x00, 0x00, 0xFF, 0x00, 0x08, 0x13, 0xD3, 0x82, 0x33, 0x4C, 0x4C },
        { 0x01, 0x0A, 0x04, 0x1D, 0x49, 0x40, 0x17, 0x16, 0x97, 0xA4, 0x34, 0x2B,
          0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B },
    };
    static const u8 complete[1][BLK] = {
        { 0x01, 0x0B, 0x00, 0x21, 0xC0, 0x00, 0x00, 0x01, 0x01, 0xC0, 0x05, 0x08,
          0x03, 0x8D, 0x8A, 0x47, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B },
    };
    static const u8 activate[4][BLK] = {
        { 0x05, 0x0B, 0x01, 0xC0, 0x00, 0x00, 0x01, 0x01, 0xC0, 0x09, 0x0A, 0x41,
          0x05, 0x03, 0x03, 0x00, 0x00, 0x00, 0x02, 0x01, 0x21, 0x28, 0x09 },
        { 0x05, 0x0B, 0x03, 0xC0, 0x00, 0x00, 0x01, 0x08, 0x69, 0x6E, 0x74, 0x65,
          0x72, 0x6E, 0x65, 0x74, 0x27, 0x1D, 0x80, 0xC0, 0x23, 0x06, 0x01 },
        { 0x05, 0x0A, 0x05, 0x01, 0x00, 0x06, 0x00, 0x00, 0x80, 0x21, 0x10, 0x01,
          0x01, 0x00, 0x10, 0x81, 0x06, 0x00, 0x00, 0x00, 0x00, 0x83, 0x06 },
        { 0x01, 0x0A, 0x06, 0x1D, 0x00, 0x00, 0x00, 0x00, 0xD8, 0x50, 0x07, 0x2B,
          0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B },
    };
    static const u8 syn[4][BLK] = {
        { 0x04, 0x0B, 0x01, 0xC0, 0x00, 0x00, 0x01, 0x03, 0xC0, 0x01, 0x65, 0x00,
          0x00, 0x00, 0x45, 0x00, 0x00, 0x2C, 0x00, 0x02, 0x00, 0x00, 0xFF },
        { 0x04, 0x0B, 0x03, 0xC0, 0x00, 0x00, 0x01, 0x06, 0xA5, 0xBA, 0x0A, 0x00,
          0x02, 0x0F, 0x0A, 0x00, 0x00, 0x01, 0x0F, 0x56, 0x00, 0x50, 0xB8 },
        { 0x04, 0x0A, 0x05, 0x32, 0x03, 0xFE, 0x00, 0x00, 0x00, 0x00, 0x60, 0x02,
          0x20, 0x00, 0x96, 0x40, 0x00, 0x00, 0x02, 0x04, 0x05, 0xB4, 0xBF },
        { 0x00, 0x0A, 0x06, 0x09, 0x4E, 0x0D, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B,
          0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B },
    };
    static const u8 check[5] = { 0x01, 0xC0, 0x05, 0x08, 0x03 };
    NgGprs *g = &g_g;
    u8 f[600], pkt[700], all[1200];
    u32 fn = 0, n, i;

    CHECK_EQ("LLC check sequence of the phone's frame", ng_gprs_fcs(check, 5), 0x478A8Du);

    memset(g, 0, sizeof *g);
    g->ip = on_ip;
    CHECK_EQ("no packets before a connection", (u32)ng_gprs_ip_in(g, f, 40), (u32)-1);

    send_up(g, &fn, attach, 3);
    CHECK_EQ("the attach request was whole", g->bad_frames, 0);
    CHECK_EQ("attach accepted", g->attached, 1);
    n = take_down(g, &fn, f);
    CHECK_EQ("attach accept", n > 8 && f[0] == 0x41 && f[3] == 0x08 && f[4] == 0x02, 1);
    CHECK_EQ("with its check sequence", ng_gprs_fcs(f, n - 3u), (u32)f[n - 3u] | (u32)f[n - 2u] << 8 | (u32)f[n - 1u] << 16);
    send_up(g, &fn, complete, 1);
    CHECK_EQ("attached", g->attached, 2);

    send_up(g, &fn, activate, 4);
    CHECK_EQ("a connection", g->pdp, 1);
    CHECK_EQ("its NSAPI", g->nsapi, 5);
    n = take_down(g, &fn, f);
    CHECK_EQ("activation accepted", n > 8 && f[3] == 0x8A && f[4] == 0x42, 1);

    g_ip_n = 0;
    send_up(g, &fn, syn, 4);
    CHECK_EQ("the phone's IP packet arrives", g_ip_n, 44);
    CHECK_EQ("whole", g_ip[0] == 0x45 && g_ip[20] == 0x0F && g_ip[43] == 0xB4, 1);

    /* One for the phone, in two SNDCP segments. */
    for (i = 0; i < sizeof pkt; i++) {
        pkt[i] = (u8)(i * 7u);
    }
    CHECK_EQ("a packet for the phone", (u32)ng_gprs_ip_in(g, pkt, sizeof pkt), 1);
    n = take_down(g, &fn, all);
    CHECK_EQ("its frames in one flow", n > sizeof pkt, 1);
    CHECK_EQ("NSAPI, first segment, more to come", all[3], 0x75);
    CHECK_EQ("the packet's octets", memcmp(all + 7, pkt, 400), 0);
    CHECK_EQ("nothing left", (u32)ng_gprs_waiting(g), 0);
    for (i = 0, n = 1; i < 50u && n == 1; i++) {
        n = (u32)ng_gprs_ip_in(g, pkt, sizeof pkt);
    }
    CHECK_EQ("until there is no room", n, 0);
}

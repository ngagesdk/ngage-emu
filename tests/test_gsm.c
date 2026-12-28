/* The radio side of the cellular DSP running its real program: the GSM air
 * interface (gsm.h), the simulated cell's channels on it (cell.h), the block
 * code unit and the interrupt controller (cdsp.h). */
#include "cdsp.h"
#include "cell.h"
#include "gsm.h"
#include "test.h"

#include <math.h>
#include <string.h>

#define SAMPLES (4u * (NG_GSM_BURST + 6u))

/* What the phone's modulator sends for a burst: the air's waveform, turning
 * the other way round, four samples a bit. */
static void modulator(u16 iq[SAMPLES], const u8 b[NG_GSM_BURST])
{
    u16 phase[NG_GSM_SLOT];
    u32 i;
    ng_gsm_modulate(phase, b);
    for (i = 0; i < SAMPLES; i++) {
        double p = phase[i] * (2.0 * 3.14159265358979323846 / 65536.0);
        int x = (int)floor(100.0 * cos(p) + 0.5), y = (int)floor(-100.0 * sin(p) + 0.5);
        iq[i] = (u16)((u32)(u8)x << 8 | (u8)y);
    }
}

static void test_bursts(void)
{
    u8 blk[NG_GSM_BLOCK], back[NG_GSM_BLOCK], b[4][NG_GSM_BURST], got[4][NG_GSM_BURST];
    u32 i, k;
    for (i = 0; i < sizeof blk; i++) {
        blk[i] = (u8)(37u * i + 5u);
    }
    ng_gsm_block_bursts(b, blk, 3);
    CHECK_EQ("block decoded", ng_gsm_block_decode(back, b), 1);
    CHECK_EQ("the block sent", memcmp(blk, back, sizeof blk), 0);
    for (k = 0; k < 4; k++) {
        u16 iq[SAMPLES];
        u8 bits[SAMPLES / 4];
        u32 first, n;
        int at;
        modulator(iq, b[k]);
        n = ng_gsm_demodulate(bits, &first, iq, SAMPLES);
        CHECK_EQ("no burst with another training sequence", (u32)ng_gsm_find_normal(bits, n, 5), (u32)-1);
        at = ng_gsm_find_normal(bits, n, 3);
        CHECK_EQ("burst found within a bit of its place", at >= -1 && at <= 1, 1);
        if (at < 0) {
            return;
        }
        memset(got[k], 0, sizeof got[k]);
        memcpy(got[k], bits + at, NG_GSM_BURST);
    }
    CHECK_EQ("block decoded from the samples", ng_gsm_block_decode(back, got), 1);
    CHECK_EQ("the block sent as samples", memcmp(blk, back, sizeof blk), 0);
    b[2][20] ^= 1;
    CHECK_EQ("a wrong bit noticed", ng_gsm_block_decode(back, b), 0);
}

/* Two blocks after each other on a traffic channel share four bursts. */
static void test_facch(void)
{
    u8 one[NG_GSM_BLOCK], two[NG_GSM_BLOCK], back[NG_GSM_BLOCK], b[12][NG_GSM_BURST];
    u32 i, ones = 0;
    for (i = 0; i < sizeof one; i++) {
        one[i] = (u8)(37u * i + 5u);
        two[i] = (u8)(91u * i + 2u);
    }
    for (i = 0; i < 12; i++) {
        ng_gsm_normal_burst(b[i], 3);
    }
    ng_gsm_facch_bursts(b, one);
    CHECK_EQ("facch: one block alone", ng_gsm_facch_decode(back, b), 1);
    CHECK_EQ("facch: half a block is none", ng_gsm_facch_decode(back, b + 4), 0);
    ng_gsm_facch_bursts(b + 4, two);
    CHECK_EQ("facch: the first of two", ng_gsm_facch_decode(back, b) && !memcmp(one, back, sizeof one), 1);
    CHECK_EQ("facch: the second", ng_gsm_facch_decode(back, b + 4) && !memcmp(two, back, sizeof two), 1);
    for (i = 0; i < 12; i++) {
        ones += (u32)(b[i][60] + b[i][87]);
    }
    CHECK_EQ("facch: stealing flags", ones, 16);
}

/* An access burst after 45.002 5.2.7 and 45.003 4.6, put together here. */
static void access_burst(u8 b[NG_GSM_BURST], u8 ra, u32 bsic)
{
    static const char head[] = "00111010"
                               "01001011011111111001100110101010001111000";
    u8 in[18] = { 0 };
    u32 i, r = 0;
    memset(b, 0, NG_GSM_BURST);
    for (i = 0; i < 8; i++) {
        in[i] = ra >> i & 1;
        r = (r << 1 & 63u) ^ ((r >> 5 ^ in[i]) & 1u ? 0x2Fu : 0);
    }
    r ^= 63u ^ bsic; /* the remainder's complement */
    for (i = 0; i < 6; i++) {
        in[8 + i] = r >> (5 - i) & 1;
    }
    for (i = 0; i < 49; i++) {
        b[i] = (u8)(head[i] - '0');
    }
    for (i = 0; i < 18; i++) {
        u8 u1 = i >= 1 ? in[i - 1] : 0, u3 = i >= 3 ? in[i - 3] : 0, u4 = i >= 4 ? in[i - 4] : 0;
        b[49 + 2 * i] = in[i] ^ u3 ^ u4;
        b[50 + 2 * i] = in[i] ^ u1 ^ u3 ^ u4;
    }
}

static void test_access(void)
{
    u8 b[NG_GSM_BURST], bits[SAMPLES / 4], ra = 0;
    u16 iq[SAMPLES];
    u32 first, n;
    int at;
    access_burst(b, 0x0B, 0x13);
    modulator(iq, b);
    n = ng_gsm_demodulate(bits, &first, iq, SAMPLES);
    CHECK_EQ("not a normal burst", (u32)ng_gsm_find_normal(bits, n, 3), (u32)-1);
    at = ng_gsm_find_access(bits, n);
    CHECK_EQ("access burst found", at >= 48 && at <= 50, 1);
    if (at < 0) {
        return;
    }
    CHECK_EQ("access burst decoded", ng_gsm_access_decode(&ra, bits + at, 0x13), 1);
    CHECK_EQ("its value", ra, 0x0B);
    CHECK_EQ("not for another cell", ng_gsm_access_decode(&ra, bits + at, 0x14), 0);
}

/* The cell's blocks on the air: an access burst brings an immediate
 * assignment once, a SABM on the SDCCH its UA, the SACCH its system
 * information. */
static void test_channels(void)
{
    static NgCell c;
    static const u8 sabm[23] = { 0x01, 0x3F, 0x0D, 0x05, 0x01, 0x31 }; /* an IMSI detach: no answer */
    u8 blk[23];
    u32 fn, assigned = 0, ua = 0, si = 0, fill = 0;
    memset(&c, 0, sizeof c);
    ng_cell_start(&c, 0, 104000000u);
    CHECK_EQ("BCCH block on timeslot 0", ng_cell_block(&c, 2, 0, blk), 1);
    CHECK_EQ("none in between", ng_cell_block(&c, 3, 0, blk), 0);
    CHECK_EQ("none on timeslot 2", ng_cell_block(&c, 2, 2, blk), 0);
    ng_cell_access(&c, 1000, 0x0B);
    for (fn = 1003; fn < 1003u + 102u; fn++) {
        if (ng_cell_block(&c, fn, 0, blk) && blk[2] == 0x3F) {
            assigned++;
            CHECK_EQ("the access value", blk[7], 0x0B);
            CHECK_EQ("its frame: T1' and T3", blk[8], (u8)(((1000u / 1326u) % 32u) << 3 | ((1000u % 51u) >> 3)));
            CHECK_EQ("its frame: T3 and T2", blk[9], (u8)(((1000u % 51u) & 7u) << 5 | (1000u % 26u)));
        }
    }
    CHECK_EQ("one immediate assignment", assigned, 1);
    CHECK_EQ("uplink SDCCH, first burst", (u32)ng_cell_uplink_burst(&c, 51u * 20u + 15u, 1), 0);
    CHECK_EQ("uplink SDCCH, last burst", (u32)ng_cell_uplink_burst(&c, 51u * 20u + 18u, 1), 3);
    CHECK_EQ("not another subchannel", (u32)ng_cell_uplink_burst(&c, 51u * 20u + 19u, 1), (u32)-1);
    CHECK_EQ("not another timeslot", (u32)ng_cell_uplink_burst(&c, 51u * 20u + 15u, 0), (u32)-1);
    ng_cell_uplink(&c, 1, sabm);
    for (fn = 1200; fn < 1200u + 4u * 51u; fn++) {
        if (!ng_cell_block(&c, fn, 1, blk)) {
            continue;
        }
        if (fn % 102u == 32u) {
            CHECK_EQ("SACCH: SI5 or SI6", blk[5] == 0x06 && (blk[6] == 0x1D || blk[6] == 0x1E), 1);
            si++;
        } else if (blk[1] == 0x73) {
            ua++;
        } else {
            CHECK_EQ("else fill frames", blk[1], 0x03);
            fill++;
        }
    }
    CHECK_EQ("one UA", ua, 1);
    CHECK_EQ("fill frames", fill, 3);
    CHECK_EQ("SACCH blocks", si, 2);
}

/* The next frame a block of the packet channel starts in. */
static u32 packet_frame(u32 fn)
{
    do {
        fn++;
    } while (fn % 13u % 4u || fn % 13u == 12u);
    return fn;
}

/* Reads the common control channel from frame *fn on until it assigns the
 * packet channel; the octet that says for which way, 0 if it does not come. */
static u32 assigned(NgCell *c, u32 *fn)
{
    u8 blk[23];
    u32 end = *fn + 102u;
    for (; *fn < end; ++*fn) {
        if (ng_cell_block(c, *fn, 0, blk) && blk[2] == 0x3F) {
            return blk[3];
        }
    }
    return 0;
}

/* The packet channel as the phone's DSP meets it: a sign-on, with the phone
 * listening only where it would. */
static void test_packet_channel(void)
{
    static const u8 attach[3][23] = {
        { 0x08, 0x0B, 0x01, 0x78, 0x00, 0xBC, 0x42, 0x01, 0xC0, 0x01, 0x08, 0x01,
          0x01, 0xE4, 0x71, 0x07, 0x02, 0x08, 0x09, 0x10, 0x10, 0x10, 0x32 },
        { 0x04, 0x0B, 0x03, 0x78, 0x00, 0xBC, 0x42, 0x54, 0x76, 0x98, 0x00, 0xF0,
          0x00, 0x00, 0xFF, 0x00, 0x08, 0x13, 0xD3, 0x82, 0x33, 0x4C, 0x4C },
        { 0x00, 0x0B, 0x04, 0x1D, 0x78, 0x00, 0xBC, 0x42, 0x49, 0x40, 0x17, 0x16,
          0x97, 0xA4, 0x34, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B, 0x2B },
    };
    static const u8 done[23] = { 0x40, 0x05, 0xE0, 0x02, 0xF1, 0x0B, 0x2B, 0x2B };
    static const u8 took[23] = { 0x40, 0x09, 0x30, 0x7F, 0xFF, 0xFF, 0xFF, 0xFF,
                                 0xFF, 0xFF, 0xFF, 0xEC, 0xC0, 0x00, 0x0B, 0x2B };
    static NgCell c;
    u8 blk[23];
    u32 fn = 2000, i, n, start;

    CHECK_EQ("no packet channel at first", ng_cell_block(&c, 2002, NG_GPRS_TN, blk), 0);
    ng_cell_access(&c, fn, 0x78);
    CHECK_EQ("an uplink assignment", assigned(&c, &fn) & 0x30u, 0x10);
    CHECK_EQ("first burst of a block", (u32)ng_cell_uplink_burst(&c, 13u * 200u + 4u, NG_GPRS_TN), 0);
    CHECK_EQ("last burst of a block", (u32)ng_cell_uplink_burst(&c, 13u * 200u + 11u, NG_GPRS_TN), 3);
    CHECK_EQ("the idle frame", (u32)ng_cell_uplink_burst(&c, 13u * 200u + 12u, NG_GPRS_TN), (u32)-1);

    fn = packet_frame(fn + 4u);
    CHECK_EQ("the packet channel is there", ng_cell_block(&c, fn, NG_GPRS_TN, blk), 1);
    CHECK_EQ("and calls for the phone", blk[0] & 7u, NG_GPRS_USF);
    CHECK_EQ("nothing between its blocks", ng_cell_block(&c, fn + 1u, NG_GPRS_TN, blk), 0);
    for (i = 0; i < 3u; i++) {
        fn = packet_frame(fn);
        (void)ng_cell_block(&c, fn, NG_GPRS_TN, blk);
        ng_cell_uplink(&c, NG_GPRS_TN, attach[i]);
    }
    fn = packet_frame(fn);
    (void)ng_cell_block(&c, fn, NG_GPRS_TN, blk);
    CHECK_EQ("the final acknowledgement", blk[1] >> 2, 0x09);
    CHECK_EQ("polled", blk[0] & 8u, 8);
    for (i = 0; i < 2u; i++) {
        fn = packet_frame(fn);
        (void)ng_cell_block(&c, fn, NG_GPRS_TN, blk);
        CHECK_EQ("no assignment before the answer", blk[1] >> 2, 0x25);
    }
    ng_cell_uplink(&c, NG_GPRS_TN, done);

    /* From here on the phone listens to the common channel only. */
    CHECK_EQ("a downlink assignment there", assigned(&c, &fn) & 0x30u, 0x30);
    fn += 4u;
    for (i = 0, n = 0; i < 20u && !n; i++) {
        fn = packet_frame(fn);
        (void)ng_cell_block(&c, fn, NG_GPRS_TN, blk);
        n = !(blk[0] >> 6) && blk[1] & 1u;
    }
    CHECK_EQ("the answer to the sign-on", n, 1);
    ng_cell_uplink(&c, NG_GPRS_TN, took);

    /* The phone waits half a second (T3192) for more, and so does the cell. */
    for (start = fn, i = 0; i < 100u && ng_cell_block(&c, packet_frame(fn), NG_GPRS_TN, blk); i++) {
        fn = packet_frame(fn);
    }
    CHECK_EQ("kept for T3192", fn - start >= 100u && fn - start <= 112u, 1);

    /* A phone that never comes. */
    ng_cell_access(&c, fn, 0x78);
    CHECK_EQ("another assignment", assigned(&c, &fn) & 0x30u, 0x10);
    (void)ng_cell_block(&c, fn + 1000u, 0, blk);
    CHECK_EQ("the cell waits for the phone", c.pdch, 1);
    (void)ng_cell_block(&c, fn + 1100u, 0, blk);
    CHECK_EQ("but not for ever", c.pdch, 0);
}

static NgCdsp g_dsp;

static void out(u16 port, u16 v) { CHECK_EQ("port written", g_dsp.cpu.io_write(&g_dsp, port, v), 1); }

static u16 in(u16 port)
{
    u16 v = 0;
    CHECK_EQ("port read", g_dsp.cpu.io_read(&g_dsp, port, &v), 1);
    return v;
}

static void words(const u16 *w, u32 n)
{
    u32 i;
    out(0x8184, 0x0100); /* from the first word on */
    for (i = 0; i < n; i++) {
        out(0x8181, w[i]);
    }
}

/* The block code unit against the coder of gsm.c, whose first burst bits
 * tell the parity only after the convolutional code: here its round trip
 * and its correction. */
static void test_block_code(void)
{
    u16 w[14] = { 0x0601, 0x1234, 0x5678, 0x9ABC, 0xDEF0, 0x2B2B, 0x2B2B, 0x2B2B, 0x0102, 0x0304, 0x0506, 0x002B };
    u16 p[3];
    u32 i, at, pattern;
    words(w, 12);
    out(0x8180, 0x1106);
    out(0x8184, 0x0200);
    for (i = 0; i < 3; i++) {
        p[i] = in(0x8181);
    }
    CHECK_EQ("some parity", (p[0] | p[1] | p[2]) != 0 && !(p[2] & 0xFF), 1);
    /* it follows the 184 bits at once, the unit takes bit 0 first */
    w[11] = (u16)((w[11] & 0xFF) | p[0] << 8);
    w[12] = (u16)(p[0] >> 8 | p[1] << 8);
    w[13] = (u16)(p[1] >> 8 | (p[2] & 0xFF00));
    words(w, 14);
    out(0x8180, 0x1205);
    CHECK_EQ("block right", in(0x8180) >> 13 & 3, 0);
    w[3] ^= 0x0480; /* bits 55 and 58 of the block */
    words(w, 14);
    out(0x8180, 0x1205);
    CHECK_EQ("block corrected", in(0x8180) >> 13 & 3, 2);
    at = 212u - in(0x8182);
    pattern = in(0x8183);
    CHECK_EQ("where, and which bits", (u64)pattern << at == ((u64)1 << 55 | (u64)1 << 58), 1);
    w[8] ^= 0x8000;
    words(w, 14);
    out(0x8180, 0x1205);
    CHECK_EQ("too many errors", in(0x8180) >> 13 & 3, 3);
}

/* A line that is on already asks for no second interrupt. */
static void test_interrupts(void)
{
    u16 *ifr = &g_dsp.cpu.mmr[C55X_IFR0];
    *ifr = 0;
    out(0x802B, 0xFFFF);
    out(0x805D, 0xFFFF);
    g_dsp.bank[0].status = 1;
    CHECK_EQ("masked source", *ifr, 0);
    out(0x802C, 3);
    CHECK_EQ("enabled: raised", *ifr, 1u << 12);
    *ifr = 0;
    g_dsp.bank[0].status |= 2;
    out(0x802C, 2);
    CHECK_EQ("a second source on the line", *ifr, 0);
    CHECK_EQ("mask read back", in(0x802C), 3);
    CHECK_EQ("and inverted", in(0x802B), 0xFFFC);
    out(0x805D, 3);
    CHECK_EQ("acknowledged", in(0x805D), 0);
}

/* Behind its own SRAM the DSP sees the main processor's SDRAM. */
static void test_sdram(void)
{
    static u8 ram[0x60004];
    u16 v = 0;
    C55x *c = &g_dsp.cpu;
    CHECK_EQ("no SDRAM", c->ext_read(&g_dsp, 0x430000, &v), 0);
    g_dsp.sdram = ram;
    g_dsp.sdram_size = sizeof ram;
    ram[0x60002] = 0x34;
    ram[0x60003] = 0x12;
    CHECK_EQ("SDRAM read", c->ext_read(&g_dsp, 0x430001, &v) && v == 0x1234, 1);
    CHECK_EQ("SDRAM written", c->ext_write(&g_dsp, 0x430000, 0xABCD) && ram[0x60000] == 0xCD && ram[0x60001] == 0xAB, 1);
    CHECK_EQ("its end", c->ext_read(&g_dsp, 0x430002, &v), 0);
    CHECK_EQ("nothing behind the SRAM for the ARM9", ng_cdsp_sram_read(&g_dsp, 0x60000, 4), 0);
}

void test_gsm(void)
{
    static const u8 mem[4] = { 0 };
    test_bursts();
    test_facch();
    test_access();
    test_channels();
    test_packet_channel();
    if (!ng_cdsp_start(&g_dsp, mem, sizeof mem, mem, sizeof mem, 117000000u)) {
        CHECK_EQ("cellular DSP started", 0, 1);
        return;
    }
    test_block_code();
    test_interrupts();
    test_sdram();
    ng_cdsp_free(&g_dsp);
}

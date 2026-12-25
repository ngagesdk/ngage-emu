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
    static const u8 sabm[23] = { 0x01, 0x3F, 0x0D, 0x05, 0x24, 0x31 };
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
    CHECK_EQ("uplink SDCCH, first burst", (u32)ng_cell_uplink_burst(51u * 20u + 15u, 1), 0);
    CHECK_EQ("uplink SDCCH, last burst", (u32)ng_cell_uplink_burst(51u * 20u + 18u, 1), 3);
    CHECK_EQ("not another subchannel", (u32)ng_cell_uplink_burst(51u * 20u + 19u, 1), (u32)-1);
    CHECK_EQ("not another timeslot", (u32)ng_cell_uplink_burst(51u * 20u + 15u, 0), (u32)-1);
    ng_cell_uplink(&c, sabm);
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
}

void test_gsm(void)
{
    static const u8 mem[4] = { 0 };
    test_bursts();
    test_access();
    test_channels();
    if (!ng_cdsp_start(&g_dsp, mem, sizeof mem, mem, sizeof mem, 117000000u)) {
        CHECK_EQ("cellular DSP started", 0, 1);
        return;
    }
    test_block_code();
    test_interrupts();
    test_sdram();
    ng_cdsp_free(&g_dsp);
}

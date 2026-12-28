/* ngage-emu: GSM channel coding and modulation.
 *
 * What a base station sends in one timeslot, after 3GPP TS 45.002 (bursts
 * and training sequences), 45.003 (channel coding) and 45.004 (GMSK). Only
 * what the simulated cell sends and hears is here: the frequency,
 * synchronisation, dummy and normal bursts and the control channels' block
 * code. The received side gets the bits the phone's modulator is given, so
 * decoding has no errors to correct: it inverts the code and checks the
 * parity. */
#include "gsm.h"

#include <math.h>
#include <string.h>

#define PARITY     40u
#define INFO       184u
#define CODED_IN   228u /* information, parity and 4 tail bits */
#define CODED      456u
#define HALF       57u /* data bits on each side of the training sequence */
#define STEAL_ODD  60u /* 45.002 5.2.3: the stealing flags, of the odd data bits */
#define STEAL_EVEN 87u /* and of the even ones */
#define SCH_INFO   25u
#define SCH_PARITY 10u
#define SCH_IN     39u

/* 45.002 5.2.3: training sequences of the normal burst, first bit leftmost. */
static const char *const training[8] = {
    "00100101110000100010010111", "00101101110111100010110111", "01000011101110100100001110",
    "01000111101101000100011110", "00011010111001000001101011", "01001110101100000100111010",
    "10100111110110001010011111", "11101111000100101110111100"
};

/* 45.002 5.2.5: the synchronisation burst's extended training sequence. */
static const char sync_training[] =
    "1011100101100010000001000000111100101101010001010111011000011011";

/* 45.002 5.2.6: the dummy burst between its tail bits. */
static const char dummy[] =
    "1111101101110110000010100100111000001001000100000001111100011100010111000101110001010111"
    "010010100011001100111001111010011111000100101111101010";

/* 45.002 5.2.7: the access burst's synchronisation sequence. */
static const char access_training[] = "01001011011111111001100110101010001111000";

static void put_text(u8 *b, const char *s)
{
    while (*s) {
        *b++ = (u8)(*s++ - '0');
    }
}

void ng_gsm_frequency_burst(u8 b[NG_GSM_BURST]) { memset(b, 0, NG_GSM_BURST); }

void ng_gsm_dummy_burst(u8 b[NG_GSM_BURST])
{
    memset(b, 0, NG_GSM_BURST);
    put_text(b + 3, dummy);
}

/* The parity of n bits for a generator polynomial of degree deg (its lower
 * coefficients, D^0 in bit 0), complemented as 45.003 has it, first the
 * highest power. */
static void parity(u8 *out, const u8 *in, u32 n, u64 poly, u32 deg)
{
    u64 r = 0, top = (u64)1 << (deg - 1);
    u32 i;
    for (i = 0; i < n; i++) {
        u64 fb = ((r & top) != 0) ^ in[i];
        r = (r << 1) ^ (fb ? poly : 0);
    }
    for (i = 0; i < deg; i++) {
        out[i] = (u8)(~(r >> (deg - 1 - i)) & 1);
    }
}

/* The rate 1/2 code: 1 + D^3 + D^4 and 1 + D + D^3 + D^4. */
static void convolve(u8 *out, const u8 *in, u32 n)
{
    u32 i, s = 0; /* in[i - 1] in bit 0 */
    for (i = 0; i < n; i++) {
        u32 g = in[i] ^ (s >> 2 & 1) ^ (s >> 3 & 1);
        out[2 * i] = (u8)g;
        out[2 * i + 1] = (u8)(g ^ (s & 1));
        s = s << 1 | in[i];
    }
}

static void fire(u8 *out, const u8 *in)
{
    /* (D^23 + 1)(D^17 + D^3 + 1) */
    parity(out, in, INFO, (u64)1 << 26 | 1u << 23 | 1u << 17 | 1u << 3 | 1u, PARITY);
}

void ng_gsm_sync_burst(u8 b[NG_GSM_BURST], const u8 sch[4])
{
    u8 in[SCH_IN] = { 0 }, e[2 * SCH_IN];
    u32 i;
    for (i = 0; i < SCH_INFO; i++) {
        in[i] = (u8)(sch[i / 8] >> (i % 8) & 1);
    }
    /* D^10 + D^8 + D^6 + D^5 + D^4 + D^2 + 1 */
    parity(in + SCH_INFO, in, SCH_INFO, 0x175, SCH_PARITY);
    convolve(e, in, SCH_IN);
    memset(b, 0, NG_GSM_BURST);
    memcpy(b + 3, e, SCH_IN);
    put_text(b + 42, sync_training);
    memcpy(b + 106, e + SCH_IN, SCH_IN);
}

/* 45.003 4.1.4: where coded bit k goes: burst k mod 4, and there this data
 * bit. */
static u32 place(u32 k)
{
    u32 j = 2 * (49 * k % HALF) + (k % 8) / 4;
    return j < HALF ? 3 + j : 88 + (j - HALF);
}

void ng_gsm_normal_burst(u8 b[NG_GSM_BURST], u32 tsc)
{
    memset(b, 0, NG_GSM_BURST);
    put_text(b + 61, training[tsc & 7]);
}

static void encode(u8 c[CODED], const u8 block[NG_GSM_BLOCK])
{
    u8 in[CODED_IN] = { 0 };
    u32 i;
    for (i = 0; i < INFO; i++) {
        in[i] = (u8)(block[i / 8] >> (i % 8) & 1);
    }
    fire(in + INFO, in);
    convolve(c, in, CODED_IN);
}

void ng_gsm_block_bursts(u8 b[4][NG_GSM_BURST], const u8 block[NG_GSM_BLOCK], u32 tsc)
{
    u8 c[CODED];
    u32 i;
    encode(c, block);
    for (i = 0; i < 4; i++) {
        ng_gsm_normal_burst(b[i], tsc);
        b[i][STEAL_ODD] = b[i][STEAL_EVEN] = 1; /* a control block */
    }
    for (i = 0; i < CODED; i++) {
        b[i % 4][place(i)] = c[i];
    }
}

void ng_gsm_facch_bursts(u8 b[8][NG_GSM_BURST], const u8 block[NG_GSM_BLOCK])
{
    u8 c[CODED];
    u32 i;
    encode(c, block);
    for (i = 0; i < 8; i++) {
        b[i][i < 4 ? STEAL_EVEN : STEAL_ODD] = 1;
    }
    for (i = 0; i < CODED; i++) {
        b[i % 8][place(i)] = c[i];
    }
}

/* Block or fast associated channel: the code is one, over n bursts. */
static int decode(u8 block[NG_GSM_BLOCK], u8 (*b)[NG_GSM_BURST], u32 n)
{
    u8 in[CODED_IN], p[PARITY];
    u32 i, s = 0;
    memset(block, 0, NG_GSM_BLOCK);
    for (i = 0; i < CODED_IN; i++) {
        in[i] = (u8)((b[2 * i % n][place(2 * i)] ^ (s >> 2) ^ (s >> 3)) & 1);
        s = s << 1 | in[i];
        if (i < INFO) {
            block[i / 8] |= (u8)(in[i] << (i % 8));
        }
    }
    fire(p, in);
    return memcmp(p, in + INFO, PARITY) == 0;
}

int ng_gsm_block_decode(u8 block[NG_GSM_BLOCK], u8 b[4][NG_GSM_BURST]) { return decode(block, b, 4); }

int ng_gsm_facch_decode(u8 block[NG_GSM_BLOCK], u8 b[8][NG_GSM_BURST])
{
    u32 i;
    for (i = 0; i < 8; i++) {
        if (!b[i][i < 4 ? STEAL_EVEN : STEAL_ODD]) {
            return 0;
        }
    }
    return decode(block, b, 8);
}

/* The share of a symbol's quarter turn that falls into each quarter bit from
 * two bits before its middle to two bits after it. 45.004 2.5: the
 * frequency pulse is a bit-long rectangle through a Gaussian filter of BT
 * 0.3, its integral q(t) here in 1/65536 turn. */
static void pulse(s32 step[16])
{
    /* sigma = sqrt(ln 2) / (2 pi 0.3), in bits */
    const double sigma = sqrt(log(2.0)) / (2.0 * 3.14159265358979323846 * 0.3);
    double q[17];
    int i;
    for (i = 0; i <= 16; i++) {
        /* the integral of the smoothed rectangle is a difference of
         * integrals of the normal distribution */
        double t = (i - 8) / 4.0, r = 0;
        int k;
        for (k = 0; k < 2; k++) {
            double x = (t + (k ? -0.5 : 0.5)) / sigma;
            double f = x * 0.5 * (1.0 + erf(x / sqrt(2.0))) + exp(-x * x / 2.0) / sqrt(2.0 * 3.14159265358979323846);
            r += (k ? -1.0 : 1.0) * sigma * f;
        }
        q[i] = r;
    }
    for (i = 0; i < 16; i++) {
        s32 a = (s32)floor((q[i] - q[0]) / (q[16] - q[0]) * 16384.0 + 0.5);
        s32 z = (s32)floor((q[i + 1] - q[0]) / (q[16] - q[0]) * 16384.0 + 0.5);
        step[i] = z - a;
    }
}

void ng_gsm_modulate(u16 phase[NG_GSM_SLOT], const u8 b[NG_GSM_BURST])
{
    static s32 step[16];
    static int ready;
    s32 inc[NG_GSM_SLOT + 16] = { 0 };
    int i, k, was = 1;
    u32 p = 0;
    if (!ready) {
        pulse(step);
        ready = 1;
    }
    /* 45.004 2.2: ones go on before and after the burst; 2.3: a symbol is
     * -1 where a bit differs from the one before it. */
    for (i = -2; i < 159; i++) {
        int d = i >= 0 && i < (int)NG_GSM_BURST ? b[i] : 1;
        int a = d != was ? -1 : 1;
        was = d;
        for (k = 0; k < 16; k++) { /* the pulse's middle is the bit's middle */
            int at = 4 * i + 2 - 8 + k;
            if (at >= 0 && at < (int)NG_GSM_SLOT) {
                inc[at] += a * step[k];
            }
        }
    }
    for (i = 0; i < (int)NG_GSM_SLOT; i++) {
        phase[i] = (u16)p;
        p += (u32)inc[i];
    }
}

/* How far the carrier turns over the bit from sample k on. [IMG] The program's
 * samples turn the other way round than on the air, the transmitter turns
 * them back: to the right for a bit equal to the one before, to the left
 * for a change. */
static double turn(const u16 *iq, u32 k)
{
    double x0 = (s8)(iq[k] >> 8), y0 = (s8)(iq[k] & 255), x1 = (s8)(iq[k + 4] >> 8), y1 = (s8)(iq[k + 4] & 255);
    return x0 * y1 - y0 * x1;
}

u32 ng_gsm_demodulate(u8 *b, u32 *first, const u16 *iq, u32 n)
{
    u32 i, o, best = 0, bits = n < 8 ? 0 : n / 4 - 2;
    double most = -1;
    u8 last = 1;
    for (o = 0; o < 4; o++) { /* where in a bit the turns are largest */
        double sum = 0;
        for (i = 0; i < bits; i++) {
            sum += fabs(turn(iq, 4 * i + o));
        }
        if (sum > most) {
            most = sum;
            best = o;
        }
    }
    for (i = 0; i < bits; i++) {
        last ^= turn(iq, 4 * i + best) > 0;
        b[i] = last;
    }
    *first = best;
    return bits;
}

/* The place of a sequence in n bits, given with either polarity (the
 * differential demodulation does not know the first bit), which is set
 * right; -1 if it is not there. */
static int find(u8 *b, u32 n, const char *seq)
{
    u32 len = (u32)strlen(seq), i, k;
    for (i = 0; i + len <= n; i++) {
        u8 flip = (u8)(b[i] ^ (seq[0] - '0'));
        for (k = 1; k < len && (b[i + k] ^ flip) == seq[k] - '0'; k++) {
        }
        if (k == len) {
            for (k = 0; flip && k < n; k++) {
                b[k] ^= 1;
            }
            return (int)i;
        }
    }
    return -1;
}

int ng_gsm_find_normal(u8 *b, u32 n, u32 tsc)
{
    int at = find(b, n, training[tsc & 7]);
    return at >= 61 && (u32)at - 61 + NG_GSM_BURST - 3 <= n ? at - 61 : -1;
}

int ng_gsm_find_access(u8 *b, u32 n)
{
    int at = find(b, n, access_training);
    return at >= 0 && (u32)at + 41 + 36 <= n ? at + 41 : -1;
}

/* 45.003 4.6: the eight bits, their parity (D^6 + D^5 + D^3 + D^2 + D + 1)
 * with the cell's identity code added, and four tail bits. */
int ng_gsm_access_decode(u8 *ra, const u8 b[36], u32 bsic)
{
    u8 in[18], p[6];
    u32 i, s = 0;
    *ra = 0;
    for (i = 0; i < 18; i++) {
        in[i] = (u8)((b[2 * i] ^ (s >> 2) ^ (s >> 3)) & 1);
        s = s << 1 | in[i];
        if (i < 8) {
            *ra |= (u8)(in[i] << i);
        }
    }
    parity(p, in, 8, 0x2F, 6);
    for (i = 0; i < 6; i++) {
        if ((unsigned)(p[i] ^ in[8 + i]) != ((unsigned)bsic >> (5 - i) & 1u)) {
            return 0;
        }
    }
    return 1;
}

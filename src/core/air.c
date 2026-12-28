/* ngage-emu: the radio path between the phone and the simulated cell.
 *
 * The cell's carrier is on the air all the time: in every timeslot one
 * burst, on timeslot 0 the 51-frame multiframe of a combined broadcast and
 * paging channel (45.002 clause 7), dummy bursts wherever there is nothing
 * to send. This makes the samples the radio chip gives the DSP: the
 * modulated carrier at the instants the DSP samples it, shifted by the
 * difference between the two clocks. */
#include "air.h"

#include <math.h>
#include <string.h>

#define TICKS      13000000u /* the air's clock: 48 a bit */
#define TICKS_SLOT (NG_GSM_SLOT * 12u)
#define CELL_KHZ   (935000u + 200u * NG_CELL_ARFCN)
#define SCALE      1.16 /* [IMG] amplitude of a sample for 0 dBm at a gain of 0 dB, from the \
                            level the program makes of it */
#define START 777777u   /* the DSP starts somewhere in a multiframe */

/* [IMG] Register 8 is the synthesiser's divider: 7 bits count to 64 in the
 * low part. It divides the oscillator, at four times the carrier in the 900
 * MHz band and twice in the 1800 MHz band, down to 400 kHz. The values were
 * read from the running program for 14 channels. Bits 14 and 15 of register
 * 0Dh choose the receiver, of the 900 or the 1800 MHz band. */
u32 ng_air_tuned(const NgRf *rf)
{
    u32 n = (u32)(rf->reg[8] >> 7) * 64u + (rf->reg[8] & 127u);
    return n * (rf->reg[13] & 0x8000u ? 200u : 100u);
}

/* [IMG] Register 0Dh has the receiver's gain: bits 8-11 count steps of 6
 * dB from 6 on, and bit 7 takes 30 dB away. The program holds the gains
 * themselves, 66 to 150 dB (its table at 881Eh, in 1/64 dB). */
int ng_air_gain(const NgRf *rf)
{
    u32 r = rf->reg[13];
    return 66 + 6 * ((int)(r >> 8 & 15u) - 6) + (r & 0x80u ? 0 : 30);
}

void ng_air_start(NgAir *a, NgCell *cell, u32 dsp_hz)
{
    u32 i;
    memset(a, 0, sizeof *a);
    a->cell = cell;
    a->hz = dsp_hz;
    a->slot = ~(u64)0;
    for (i = 0; i < 8; i++) {
        a->block_at[i] = ~(u64)0;
    }
    a->tch_n = a->tch_up_n = ~(u64)0;
    cell->has_tch = 1;
}

/* A full rate traffic channel (45.002 clause 7): in 13 frames three blocks of
 * four bursts, then a frame for the slow associated channel or none. A block
 * is spread over its own four bursts and the next one's. The place of the
 * burst in its block, -1 for that frame; *n the block's number. */
static int tch_place(u64 frame, u64 *n)
{
    u32 t13 = (u32)(frame % NG_CELL_HYPER % 13u);
    *n = frame / 13u * 3u + t13 / 4u;
    return t13 == 12u ? -1 : (int)(t13 % 4u);
}

/* Its burst: with no speech to send there is only the fast associated
 * channel; 0 when that is silent, too. */
static int tch_burst(NgAir *a, u8 b[NG_GSM_BURST], u64 frame)
{
    u64 n;
    int k = tch_place(frame, &n), i;
    if (k < 0) {
        return 0;
    }
    if (n != a->tch_n) {
        u8 blk[NG_GSM_BLOCK];
        int next = n == a->tch_n + 1u;
        memcpy(a->tch[0], a->tch[4], sizeof a->tch / 2);
        a->tch_on[0] = next ? a->tch_on[1] : 0;
        a->tch_on[1] = 0;
        a->tch_n = n;
        for (i = 0; i < 8; i++) {
            if (i >= 4 || !next) {
                ng_gsm_normal_burst(a->tch[i], NG_CELL_BSIC & 7u);
            }
        }
        if (ng_cell_facch(a->cell, blk)) {
            ng_gsm_facch_bursts(a->tch, blk);
            a->tch_on[0] = a->tch_on[1] = 1;
        }
    }
    if (!a->tch_on[0]) {
        return 0;
    }
    memcpy(b, a->tch[k], NG_GSM_BURST);
    return 1;
}

static void tch_received(NgAir *a, const u8 b[NG_GSM_BURST], u64 frame)
{
    u8 blk[NG_GSM_BLOCK];
    u64 n;
    int k = tch_place(frame, &n);
    if (k < 0) {
        return;
    }
    if (n != a->tch_up_n) {
        memcpy(a->tch_up[0], a->tch_up[4], sizeof a->tch_up / 2);
        a->tch_got[0] = n == a->tch_up_n + 1u ? a->tch_got[1] : 0;
        a->tch_got[1] = 0;
        a->tch_up_n = n;
    }
    memcpy(a->tch_up[4 + k], b, NG_GSM_BURST);
    a->tch_got[1] |= (u8)(1u << k);
    if (k == 3 && a->tch_got[0] == 15u && a->tch_got[1] == 15u && ng_gsm_facch_decode(blk, a->tch_up)) {
        ng_cell_facch_uplink(a->cell, blk);
    }
}

static void burst(NgAir *a, u8 b[NG_GSM_BURST], u64 slot)
{
    u64 frame = slot / 8;
    u32 tn = (u32)(slot % 8), fn = (u32)(frame % NG_CELL_HYPER), t51 = fn % 51u;
    u8 blk[NG_GSM_BLOCK];
    if (tn == 0 && t51 % 10u == 0 && t51 < 50u) {
        ng_gsm_frequency_burst(b);
        return;
    }
    if (tn == 0 && t51 % 10u == 1u && t51 < 50u) {
        u8 sch[4];
        ng_cell_sch(sch, NG_CELL_BSIC, fn);
        ng_gsm_sync_burst(b, sch);
        return;
    }
    if (tn == NG_CELL_TCH_TN && a->cell->tch) {
        if (fn % 26u == 12u) { /* its slow associated channel: a burst every 26 frames */
            if (ng_cell_block(a->cell, fn, tn, blk)) {
                ng_gsm_block_bursts(a->block[tn], blk, NG_CELL_BSIC & 7u);
                a->block_at[tn] = frame;
            }
            if (a->block_at[tn] <= frame && frame - a->block_at[tn] < 104u) {
                memcpy(b, a->block[tn][(frame - a->block_at[tn]) / 26u], NG_GSM_BURST);
                return;
            }
        } else if (tch_burst(a, b, frame)) {
            return;
        }
        ng_gsm_dummy_burst(b);
        return;
    }
    if (ng_cell_block(a->cell, fn, tn, blk)) {
        ng_gsm_block_bursts(a->block[tn], blk, NG_CELL_BSIC & 7u);
        a->block_at[tn] = frame;
    }
    if (a->block_at[tn] <= frame && frame - a->block_at[tn] < 4) {
        memcpy(b, a->block[tn][frame - a->block_at[tn]], NG_GSM_BURST);
    } else {
        ng_gsm_dummy_burst(b);
    }
}

static u64 air_time(const NgAir *a, u64 cycle) { return START + cycle / a->hz * TICKS + cycle % a->hz * TICKS / a->hz; }

void ng_air_rx(void *air, const NgRf *rf, u64 cycle, s16 *iq, int n)
{
    NgAir *a = (NgAir *)air;
    u64 t = air_time(a, cycle);
    int i;
    double amp = SCALE * pow(10.0, (ng_cell_level(a->cell) + ng_air_gain(rf)) / 20.0);
    if (amp > 32000.0) {
        amp = 32000.0;
    }
    if (ng_air_tuned(rf) != CELL_KHZ) {
        return;
    }
    for (i = 0; i < n; i++, t += 24) {
        u64 slot = t / TICKS_SLOT;
        double ph;
        if (slot != a->slot) {
            u8 b[NG_GSM_BURST];
            burst(a, b, slot);
            ng_gsm_modulate(a->phase, b);
            a->slot = slot;
        }
        ph = a->phase[t % TICKS_SLOT / 12] * (2.0 * 3.14159265358979323846 / 65536.0);
        iq[2 * i] = (s16)floor(amp * cos(ph) + 0.5);
        iq[2 * i + 1] = (s16)floor(amp * sin(ph) + 0.5);
    }
}

/* A burst from the phone is over: the cell gets what it carries. The
 * uplink's timeslots run three behind the downlink's. */
static void received(NgAir *a)
{
    u8 b[sizeof a->tx / sizeof a->tx[0] / 4], ra, blk[NG_GSM_BLOCK];
    u32 first, n = ng_gsm_demodulate(b, &first, a->tx, a->tx_n), tn, fn;
    int access = 0, at = ng_gsm_find_normal(b, n, NG_CELL_BSIC & 7u), k;
    u64 slot, frame;
    if (at < 0) {
        at = ng_gsm_find_access(b, n) - 49; /* its first bit */
        access = 1;
        if (at < -8) {
            return;
        }
    }
    slot = (u64)((s64)a->tx_at + (4 * at + (int)first) * 12 + (s64)TICKS_SLOT / 2) / TICKS_SLOT - 3u;
    frame = slot / 8;
    tn = (u32)(slot % 8);
    fn = (u32)(frame % NG_CELL_HYPER);
    if (access) {
        if (ng_gsm_access_decode(&ra, b + at + 49, NG_CELL_BSIC) && tn == 0) {
            ng_cell_access(a->cell, fn, ra);
        }
        return;
    }
    if (tn == NG_CELL_TCH_TN && a->cell->tch) {
        tch_received(a, b + at, frame);
        return;
    }
    k = ng_cell_uplink_burst(a->cell, fn, tn);
    if (k < 0) {
        return;
    }
    if (k == 0 || frame - a->up_at != (u64)k) {
        a->up_n = 0;
    }
    if (k != a->up_n) {
        return;
    }
    memcpy(a->up[k], b + at, NG_GSM_BURST);
    if (k == 0) {
        a->up_at = frame;
    }
    if (++a->up_n == 4 && ng_gsm_block_decode(blk, a->up)) {
        ng_cell_uplink(a->cell, tn, blk);
    }
}

void ng_air_tx(void *air, const NgRf *rf, u64 cycle, const u16 *iq, int n)
{
    NgAir *a = (NgAir *)air;
    (void)rf;
    if (!a->tx_n) {
        a->tx_at = air_time(a, cycle);
    }
    while (n > 0 && a->tx_n < sizeof a->tx / sizeof a->tx[0]) {
        a->tx[a->tx_n++] = *iq++;
        n--;
        if (!n) {
            return;
        }
    }
    if (!n && a->tx_n) {
        received(a);
        a->tx_n = 0;
    }
}

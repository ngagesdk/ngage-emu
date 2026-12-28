/* ngage-emu: the GSM air interface's bits and waveform, for the radio side
 * of the cellular DSP running its real program (cdsp.c). See gsm.c. */
#ifndef NG_GSM_H
#define NG_GSM_H

#include "ng_types.h"

#define NG_GSM_BURST 148u /* bits of a burst without its guard period */
#define NG_GSM_BLOCK 23u  /* octets of a control channel block */
#define NG_GSM_SLOT  625u /* quarter bits of a timeslot */

/* Bits are octets 0 or 1; bursts begin with their first tail bit. */
void ng_gsm_frequency_burst(u8 b[NG_GSM_BURST]);
void ng_gsm_dummy_burst(u8 b[NG_GSM_BURST]);

/* A synchronisation burst with the 25 bits of SCH information as
 * ng_cell_sch lays them out. */
void ng_gsm_sync_burst(u8 b[NG_GSM_BURST], const u8 sch[4]);

/* The four normal bursts of a control channel block (BCCH, CCCH, SDCCH,
 * SACCH, and CS-1 packet blocks), training sequence tsc. */
void ng_gsm_block_bursts(u8 b[4][NG_GSM_BURST], const u8 block[NG_GSM_BLOCK], u32 tsc);

/* The block four received normal bursts carry; 0 if its parity is wrong. */
int ng_gsm_block_decode(u8 block[NG_GSM_BLOCK], u8 b[4][NG_GSM_BURST]);

/* A block on a traffic channel's fast associated channel (45.003 4.2): half
 * the data bits of each of eight bursts, of which this fills in its own and
 * their stealing flags. The training sequence is ng_gsm_normal_burst's. */
void ng_gsm_normal_burst(u8 b[NG_GSM_BURST], u32 tsc);
void ng_gsm_facch_bursts(u8 b[8][NG_GSM_BURST], const u8 block[NG_GSM_BLOCK]);

/* The way back; 0 when it is speech or the parity is wrong. */
int ng_gsm_facch_decode(u8 block[NG_GSM_BLOCK], u8 b[8][NG_GSM_BURST]);

/* The phase of a slot carrying burst b at each quarter bit from the slot's
 * start, 65536 a turn, modulated as 45.004 says (GMSK, BT 0.3). */
void ng_gsm_modulate(u16 phase[NG_GSM_SLOT], const u8 b[NG_GSM_BURST]);

/* The bits of n samples from the phone's modulator, I in the upper byte and
 * Q in the lower, four a bit; returns how many. first is the sample the
 * first one is centred two after. */
u32 ng_gsm_demodulate(u8 *b, u32 *first, const u16 *iq, u32 n);

/* Where a normal burst begins among n such bits, or the coded data of an
 * access burst; -1 if there is none. Both set the polarity right. */
int ng_gsm_find_normal(u8 *b, u32 n, u32 tsc);
int ng_gsm_find_access(u8 *b, u32 n);

/* The octet an access burst carries; 0 if its parity is wrong for a cell
 * with this identity code. */
int ng_gsm_access_decode(u8 *ra, const u8 b[36], u32 bsic);

#endif

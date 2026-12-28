/* ngage-emu: the phone's sound on its way to the host, 16-bit mono samples
 * at NG_AUDIO_HZ. */
#ifndef NG_PCM_H
#define NG_PCM_H

#include "ng_types.h"

#define NG_AUDIO_HZ  48000u
#define NG_PCM_QUEUE 16384u /* samples kept for the frontend; more are dropped */

/* Samples on their way to the host at NG_AUDIO_HZ: a queue of
 * NG_PCM_QUEUE (more are dropped), filled at NG_AUDIO_HZ or, through
 * ng_pcm_put, from another rate by linear interpolation. */
typedef struct NgPcm
{
    s16 out[NG_PCM_QUEUE];
    u32 head, n;
    u32 dropped;
    u64 phase; /* ng_pcm_put: where the next output sample falls, 2^32 an input sample */
    s16 last;  /* the input sample before */
} NgPcm;

void ng_pcm_push(NgPcm *p, s16 v);        /* one sample at NG_AUDIO_HZ */
void ng_pcm_put(NgPcm *p, s16 v, u32 hz); /* one sample at hz */
int ng_pcm_take(NgPcm *p, s16 *out, int max);

/* How many samples the host is due, by the CPU's cycles. All-zero state is
 * a clock that starts with the first ng_pcm_clock_run. */
typedef struct NgPcmClock
{
    u64 at;   /* CPU cycle the samples have reached */
    u64 frac; /* the part of a sample past it, in cycles * NG_AUDIO_HZ */
    u32 due;  /* samples not taken yet, NG_PCM_QUEUE at most */
    u8 started;
} NgPcmClock;

/* Up to CPU cycle now, at a CPU clock of cpu_hz since the last call: call it
 * before the clock changes. */
void ng_pcm_clock_run(NgPcmClock *k, u64 now, u32 cpu_hz);

/* Takes up to max (not negative) of them; returns how many. */
int ng_pcm_clock_take(NgPcmClock *k, int max);

#endif

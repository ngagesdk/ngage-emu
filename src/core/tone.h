/* ngage-emu: the phone's sound, as the host hears it.
 *
 * The cellular DSP stand-in (asic.c) has no DSP code to run, so it
 * plays what ENOS asks of it itself: a tone of up to two sine waves, and
 * a stream of samples (DevSound's PCM). NgTone mixes them into 16-bit
 * mono samples at NG_AUDIO_HZ, timed by the CPU's cycles, for the
 * frontend to take. All-zero state is a silent generator. */
#ifndef NG_TONE_H
#define NG_TONE_H

#include "ng_types.h"

#define NG_AUDIO_HZ   48000u
#define NG_TONE_QUEUE 16384u /* samples kept for the frontend; more are dropped */

/* Samples on their way to the host at NG_AUDIO_HZ: a queue of
 * NG_TONE_QUEUE (more are dropped), filled at NG_AUDIO_HZ or, through
 * ng_pcm_put, from another rate by linear interpolation. */
typedef struct NgPcm
{
    s16 out[NG_TONE_QUEUE];
    u32 head, n;
    u32 dropped;
    u64 phase; /* ng_pcm_put: where the next output sample falls, 2^32 an input sample */
    s16 last;  /* the input sample before */
} NgPcm;

void ng_pcm_push(NgPcm *p, s16 v);        /* one sample at NG_AUDIO_HZ */
void ng_pcm_put(NgPcm *p, s16 v, u32 hz); /* one sample at hz */
int ng_pcm_take(NgPcm *p, s16 *out, int max);

#define NG_TONE_PCM 8192u /* stream samples kept, at their own rate */

typedef struct NgTone
{
    u8 on;
    u16 amp;     /* Q15 */
    u32 step[2]; /* phase steps per sample, 2^32 a turn */
    u32 phase[2];
    u64 at;     /* CPU cycle the samples have reached */
    u64 frac;   /* the part of a sample past it, in cycles * NG_AUDIO_HZ */
    u8 started; /* at is set */
    /* A sample stream played with the tone, consumed at pcm_hz as the
     * CPU's cycles pass; empty plays silence. */
    s16 pcm[NG_TONE_PCM];
    u32 pcm_head, pcm_n;
    u32 pcm_hz;
    u32 pcm_phase; /* between pcm[head] and the next, NG_AUDIO_HZ a sample */
    NgPcm q;
} NgTone;

/* Samples up to CPU cycle now, at a CPU clock of cpu_hz since the last
 * call: call it before the clock changes. */
void ng_tone_run(NgTone *t, u64 now, u32 cpu_hz);

/* From cycle now: a tone of f1 + f2 (in quarter hertz; 0 for none) at
 * amplitude amp (Q15), or silence for on = 0. */
void ng_tone_set(NgTone *t, u64 now, u32 cpu_hz, int on, u16 amp, u32 f1_q2, u32 f2_q2);

/* Appends n stream samples at hz (the rate of what is queued changes to
 * hz); those that do not fit are dropped. Returns how many were taken. */
int ng_tone_stream(NgTone *t, const s16 *v, int n, u32 hz);

/* Stream samples not played yet (as of the last ng_tone_run). */
u32 ng_tone_stream_level(const NgTone *t);

/* Takes up to max samples made so far; returns how many. */
int ng_tone_take(NgTone *t, s16 *out, int max);

#endif

/* ngage-emu: the phone's sound, as the host hears it; see tone.h. */
#include "tone.h"

#define SINE_BITS 10u
#define SINE_N    (1u << SINE_BITS)

static s16 sine[SINE_N];
static int sine_ready;

/* sin(x) for |x| <= pi by its series: no libm in the core, and the same
 * table on every host. */
static double sin_series(double x)
{
    double term = x, sum = x;
    int k;
    for (k = 1; k < 14; k++) {
        term *= -x * x / (double)((2 * k) * (2 * k + 1));
        sum += term;
    }
    return sum;
}

static void sine_init(void)
{
    const double pi = 3.14159265358979323846;
    u32 i;
    for (i = 0; i < SINE_N; i++) {
        double x = 2.0 * pi * (double)i / (double)SINE_N;
        double v = sin_series(x > pi ? x - 2.0 * pi : x) * 32767.0;
        sine[i] = (s16)(v < 0 ? v - 0.5 : v + 0.5);
    }
    sine_ready = 1;
}

void ng_pcm_push(NgPcm *p, s16 v)
{
    if (p->n == NG_TONE_QUEUE) {
        p->dropped++;
        return;
    }
    p->out[(p->head + p->n++) % NG_TONE_QUEUE] = v;
}

void ng_pcm_put(NgPcm *p, s16 v, u32 hz)
{
    const u64 one = (u64)1 << 32;
    u64 step = hz ? ((u64)hz << 32) / NG_AUDIO_HZ : one;
    while (p->phase < one) {
        s32 d = (s32)v - p->last;
        ng_pcm_push(p, (s16)(p->last + (s32)(((s64)d * (s64)p->phase) >> 32)));
        p->phase += step;
    }
    p->phase -= one;
    p->last = v;
}

int ng_pcm_take(NgPcm *p, s16 *out, int max)
{
    int k = 0;
    while (k < max && p->n) {
        out[k++] = p->out[p->head];
        p->head = (p->head + 1u) % NG_TONE_QUEUE;
        p->n--;
    }
    return k;
}

/* The stream's next sample at NG_AUDIO_HZ, interpolated; 0 when empty. */
static s32 stream_next(NgTone *t)
{
    s32 a, b, v;
    if (!t->pcm_n) {
        return 0;
    }
    a = t->pcm[t->pcm_head];
    b = t->pcm_n > 1 ? t->pcm[(t->pcm_head + 1u) % NG_TONE_PCM] : a;
    v = a + (s32)((s64)(b - a) * (s64)t->pcm_phase / (s64)NG_AUDIO_HZ);
    t->pcm_phase += t->pcm_hz;
    while (t->pcm_phase >= NG_AUDIO_HZ && t->pcm_n) {
        t->pcm_phase -= NG_AUDIO_HZ;
        t->pcm_head = (t->pcm_head + 1u) % NG_TONE_PCM;
        t->pcm_n--;
    }
    if (!t->pcm_n) {
        t->pcm_phase = 0;
    }
    return v;
}

static void put(NgTone *t, s32 v)
{
    v += stream_next(t);
    ng_pcm_push(&t->q, (s16)(v > 32767 ? 32767 : v < -32768 ? -32768
                                                            : v));
}

void ng_tone_run(NgTone *t, u64 now, u32 cpu_hz)
{
    u64 num, samples;
    if (!t->started) {
        t->started = 1;
        t->at = now;
        return;
    }
    if (now <= t->at || !cpu_hz) {
        return;
    }
    num = (now - t->at) * NG_AUDIO_HZ + t->frac;
    samples = num / cpu_hz;
    t->frac = num % cpu_hz;
    t->at = now;
    if (!t->on) {
        while (samples--) {
            put(t, 0);
        }
        return;
    }
    if (!sine_ready) {
        sine_init();
    }
    while (samples--) {
        s32 s = (s32)sine[t->phase[0] >> (32u - SINE_BITS)];
        s32 v;
        if (t->step[1]) {
            s = (s + (s32)sine[t->phase[1] >> (32u - SINE_BITS)]) / 2;
        }
        v = (s32)(((s64)s * t->amp) >> 15);
        put(t, v);
        t->phase[0] += t->step[0];
        t->phase[1] += t->step[1];
    }
}

static u32 step_for(u32 f_q2)
{
    /* f / NG_AUDIO_HZ of a turn, f in quarter hertz */
    return (u32)(((u64)f_q2 << 32) / (4u * NG_AUDIO_HZ));
}

void ng_tone_set(NgTone *t, u64 now, u32 cpu_hz, int on, u16 amp, u32 f1_q2, u32 f2_q2)
{
    ng_tone_run(t, now, cpu_hz);
    if (on && !t->on) {
        t->phase[0] = t->phase[1] = 0;
    }
    t->on = (u8)(on && (f1_q2 || f2_q2));
    t->amp = amp > 0x7FFFu ? 0x7FFFu : amp;
    t->step[0] = step_for(f1_q2 ? f1_q2 : f2_q2);
    t->step[1] = f1_q2 ? step_for(f2_q2) : 0;
}

int ng_tone_stream(NgTone *t, const s16 *v, int n, u32 hz)
{
    int k;
    t->pcm_hz = hz;
    for (k = 0; k < n && t->pcm_n < NG_TONE_PCM; k++) {
        t->pcm[(t->pcm_head + t->pcm_n++) % NG_TONE_PCM] = v[k];
    }
    return k;
}

u32 ng_tone_stream_level(const NgTone *t)
{
    return t->pcm_n;
}

int ng_tone_take(NgTone *t, s16 *out, int max)
{
    return ng_pcm_take(&t->q, out, max);
}

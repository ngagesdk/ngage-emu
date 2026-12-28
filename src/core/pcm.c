/* ngage-emu: samples on their way to the host; see pcm.h. */
#include "pcm.h"

void ng_pcm_push(NgPcm *p, s16 v)
{
    if (p->n == NG_PCM_QUEUE) {
        p->dropped++;
        return;
    }
    p->out[(p->head + p->n++) % NG_PCM_QUEUE] = v;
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
        p->head = (p->head + 1u) % NG_PCM_QUEUE;
        p->n--;
    }
    return k;
}

void ng_pcm_clock_run(NgPcmClock *k, u64 now, u32 cpu_hz)
{
    u64 num, due;
    if (!k->started) {
        k->started = 1;
        k->at = now;
        return;
    }
    if (now <= k->at || !cpu_hz) {
        return;
    }
    num = (now - k->at) * NG_AUDIO_HZ + k->frac;
    k->frac = num % cpu_hz;
    k->at = now;
    due = k->due + num / cpu_hz;
    k->due = due > NG_PCM_QUEUE ? NG_PCM_QUEUE : (u32)due;
}

int ng_pcm_clock_take(NgPcmClock *k, int max)
{
    int n = max > 0 && k->due > (u32)max ? max : (int)k->due;
    k->due -= (u32)n;
    return n;
}

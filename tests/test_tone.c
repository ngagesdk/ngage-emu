/* The tone generator the cellular DSP stand-in plays through (tone.h). */
#include "test.h"
#include "tone.h"

#include <string.h>

static NgTone g_tone;

/* Takes every sample made so far: how many, the rising zero crossings
 * and the largest magnitude. */
static u32 drain(NgTone *t, u32 *rises, u32 *peak)
{
    s16 buf[512];
    u32 total = 0;
    int n, i;
    static s16 last;
    *rises = 0;
    *peak = 0;
    while ((n = ng_tone_take(t, buf, 512)) > 0) {
        for (i = 0; i < n; i++) {
            u32 mag = (u32)(buf[i] < 0 ? -buf[i] : buf[i]);
            if (last < 0 && buf[i] >= 0) {
                (*rises)++;
            }
            if (mag > *peak) {
                *peak = mag;
            }
            last = buf[i];
        }
        total += (u32)n;
    }
    return total;
}

void test_tone(void)
{
    NgTone *t = &g_tone;
    const u32 hz = 104000000u;
    u32 rises, peak, n;
    memset(t, 0, sizeof *t);
    ng_tone_run(t, 1000, hz); /* sets the start */
    /* silence: 10 ms of zero samples */
    ng_tone_run(t, 1000 + hz / 100u, hz);
    n = drain(t, &rises, &peak);
    CHECK_EQ("10 ms of silence", n, 480);
    CHECK_EQ("silence is zero", peak, 0);
    /* 1 kHz for 100 ms, full scale */
    ng_tone_set(t, 1000 + hz / 100u, hz, 1, 0x7FFF, 4000, 0);
    ng_tone_run(t, 1000 + hz / 100u + hz / 10u, hz);
    n = drain(t, &rises, &peak);
    CHECK_EQ("100 ms of tone", n, 4800);
    CHECK_EQ("1 kHz: 100 periods", rises >= 99 && rises <= 101, 1);
    CHECK_EQ("full scale", peak >= 32700 && peak <= 32767, 1);
    /* key 5's DTMF pair at 5FFFh: no louder than the amplitude */
    ng_tone_set(t, 1000 + hz / 100u + hz / 10u, hz / 2u, 1, 0x5FFF, 0x14E0, 0x0C08);
    ng_tone_run(t, 1000 + hz / 100u + hz / 10u + hz / 20u, hz / 2u);
    n = drain(t, &rises, &peak);
    CHECK_EQ("100 ms at half the clock", n, 4800);
    CHECK_EQ("two tones within the amplitude", peak <= 0x5FFF && peak > 0x4000, 1);
    /* off: silence again */
    ng_tone_set(t, 1000 + hz / 100u + hz / 10u + hz / 20u, hz / 2u, 0, 0x5FFF, 0x14E0, 0x0C08);
    ng_tone_run(t, 1000 + hz / 100u + hz / 10u + hz / 20u + hz / 200u, hz / 2u);
    n = drain(t, &rises, &peak);
    CHECK_EQ("off: 10 ms", n, 480);
    CHECK_EQ("off: silent", peak, 0);
    /* the queue keeps NG_TONE_QUEUE samples and drops the rest */
    ng_tone_run(t, 1000 + hz / 100u + hz / 10u + hz / 20u + hz / 200u + hz / 2u, hz / 2u);
    n = drain(t, &rises, &peak);
    CHECK_EQ("queue limit", n, NG_TONE_QUEUE);
    CHECK_EQ("dropped", t->q.dropped, 48000u - NG_TONE_QUEUE);

    /* another rate to 48 kHz: the codec's 44.117 kHz, 0.1 s of a ramp */
    {
        static NgPcm q;
        s16 out[8];
        u32 k, got = 0;
        int ok = 1;
        s16 prev = -1;
        memset(&q, 0, sizeof q);
        for (k = 0; k < 4412; k++) {
            ng_pcm_put(&q, (s16)k, 44117);
        }
        while ((k = (u32)ng_pcm_take(&q, out, 8)) > 0) {
            u32 i;
            for (i = 0; i < k; i++) {
                ok &= out[i] >= prev; /* rising, as the input */
                prev = out[i];
            }
            got += k;
        }
        CHECK_EQ("44.117 kHz to 48 kHz: 0.1 s", got >= 4799 && got <= 4802, 1);
        CHECK_EQ("interpolated in order", ok, 1);
        CHECK_EQ("ends at the input's end", prev >= 4409 && prev <= 4411, 1);
    }
}

/* The samples on their way to the host (pcm.h). */
#include "pcm.h"
#include "test.h"

#include <string.h>

void test_pcm(void)
{
    static NgPcm q;
    NgPcmClock k = { 0 };
    const u32 hz = 104000000u;
    s16 out[8];
    u32 i;

    /* how many are due */
    ng_pcm_clock_run(&k, 1000, hz); /* sets the start */
    ng_pcm_clock_run(&k, 1000 + hz / 100u, hz);
    CHECK_EQ("10 ms", ng_pcm_clock_take(&k, 100), 100);
    CHECK_EQ("the rest of it", ng_pcm_clock_take(&k, 1000), 380);
    ng_pcm_clock_run(&k, 1000 + hz / 100u + hz / 20u, hz / 2u);
    CHECK_EQ("100 ms at half the clock", ng_pcm_clock_take(&k, 10000), 4800);
    for (i = 1; i <= 1000u; i++) { /* in steps that are no whole samples */
        ng_pcm_clock_run(&k, 1000 + hz / 100u + hz / 20u + i * 1040u, hz);
    }
    CHECK_EQ("nothing lost between the steps", ng_pcm_clock_take(&k, 10000), 480);
    ng_pcm_clock_run(&k, 10u * (u64)hz, hz);
    CHECK_EQ("no more than the queue holds", ng_pcm_clock_take(&k, 100000), NG_PCM_QUEUE);
    CHECK_EQ("none left", ng_pcm_clock_take(&k, 10), 0);

    /* the queue drops what it cannot hold */
    for (i = 0; i < NG_PCM_QUEUE + 5u; i++) {
        ng_pcm_push(&q, 1);
    }
    CHECK_EQ("queue full", q.n, NG_PCM_QUEUE);
    CHECK_EQ("dropped", q.dropped, 5);

    /* another rate to 48 kHz: the codec's 44.117 kHz, 0.1 s of a ramp */
    {
        u32 j, got = 0;
        int ok = 1;
        s16 prev = -1;
        memset(&q, 0, sizeof q);
        for (j = 0; j < 4412; j++) {
            ng_pcm_put(&q, (s16)j, 44117);
        }
        while ((j = (u32)ng_pcm_take(&q, out, 8)) > 0) {
            for (i = 0; i < j; i++) {
                ok &= out[i] >= prev; /* rising, as the input */
                prev = out[i];
            }
            got += j;
        }
        CHECK_EQ("44.117 kHz to 48 kHz: 0.1 s", got >= 4799 && got <= 4802, 1);
        CHECK_EQ("interpolated in order", ok, 1);
        CHECK_EQ("ends at the input's end", prev >= 4409 && prev <= 4411, 1);
    }
}

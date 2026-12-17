/* The simulated GSM cell the cellular DSP stand-in receives (cell.h). */
#include "cell.h"
#include "test.h"

#include <string.h>

typedef struct Rx
{
    u32 n;
    u8 id[64];
    u8 pl[64][40];
    u32 len[64];
} Rx;

static Rx g_rx;
static NgCell g_cell;

static void rx(void *ctx, u8 id, const u8 *pl, u32 n)
{
    Rx *r = (Rx *)ctx;
    if (r->n < 64 && n <= 40) {
        r->id[r->n] = id;
        memcpy(r->pl[r->n], pl, n);
        r->len[r->n] = n;
    }
    r->n++;
}

/* The frame number ENOS decodes from SCH information (0x515E1DEC). */
static u32 sch_fn(const u8 *s)
{
    u32 t1 = (u32)(s[0] & 3u) << 9 | (u32)s[1] << 1 | (u32)(s[2] >> 7);
    u32 t2 = (u32)(s[2] & 0x7Cu) >> 2;
    u32 t3 = ((u32)(s[2] & 3u) << 1 | (s[3] & 1u)) * 10u + 1u;
    return 51u * ((t3 + 26u - t2) % 26u) + t3 + 51u * 26u * t1;
}

void test_cell(void)
{
    const u32 hz = 104000000u;
    const u64 frame = (u64)hz * 3u / 650u; /* cycles a frame, near enough */
    NgCell *c = &g_cell;
    Rx *r = &g_rx;
    u8 cmd[16];
    u8 s[4];
    u32 i, si[4] = { 0, 0, 0, 0 }, pages = 0, fn;
    u64 t = 1000;

    ng_cell_sch(s, NG_CELL_BSIC, 1234558u); /* an SCH frame: mod 51 = 1 */
    CHECK_EQ("SCH carries the BSIC", s[0] >> 2, NG_CELL_BSIC);
    CHECK_EQ("SCH carries the frame number", sch_fn(s), 1234558u);
    ng_cell_sch(s, 0x3F, 2715647u - 9u);
    CHECK_EQ("SCH near the hyperframe's end", sch_fn(s), 2715647u - 9u);

    memset(r, 0, sizeof *r);
    ng_cell_start(c, t, hz);
    CHECK_EQ("an idle cell has nothing due", ng_cell_next(c) == ~(u64)0, 1);
    t += 1000u * frame;
    ng_cell_run(c, t, hz, rx, r);
    CHECK_EQ("an idle cell sends nothing", r->n, 0);
    CHECK_EQ("its clock runs", ng_cell_fn(c) >= 999u && ng_cell_fn(c) <= 1000u, 1);

    /* Synchronising: the start-up indication, then the result at an SCH frame. */
    memset(cmd, 0xFF, sizeof cmd);
    cmd[0] = 1;
    cmd[1] = 0;
    cmd[2] = 0;
    cmd[3] = (u8)NG_CELL_ARFCN;
    ng_cell_command(c, t, hz, 0x56, cmd, sizeof cmd, rx, r);
    CHECK_EQ("start-up indication", r->n == 1 && r->id[0] == 0x86 && r->pl[0][0] == 0x80, 1);
    t += 12u * frame;
    ng_cell_run(c, t, hz, rx, r);
    CHECK_EQ("one sync result", r->n, 2);
    CHECK_EQ("sync result sub-type", r->id[1] == 0x80 && r->pl[1][0] == 0x40, 1);
    CHECK_EQ("sync succeeded", r->pl[1][2] & 1u, 0);
    fn = (u32)r->pl[1][3] << 16 | (u32)r->pl[1][4] << 8 | r->pl[1][5];
    CHECK_EQ("at an SCH frame", fn % 51u % 10u, 1);
    CHECK_EQ("SCH information for that frame", sch_fn(r->pl[1] + 10), fn);

    /* Another carrier: the result reports a failure. */
    cmd[3] = 5;
    ng_cell_command(c, t, hz, 0x56, cmd, sizeof cmd, rx, r);
    t += 12u * frame;
    ng_cell_run(c, t, hz, rx, r);
    CHECK_EQ("no second start-up indication", r->n, 3);
    CHECK_EQ("no cell there", r->pl[2][2] & 1u, 1);

    /* Camping: the set-up is acknowledged with its toggle. */
    memset(cmd, 0, sizeof cmd);
    cmd[12] = 0x40;
    ng_cell_command(c, t, hz, 0x02, cmd, 13, rx, r);
    CHECK_EQ("set-up acknowledged", r->n == 4 && r->id[3] == 0x89 && r->pl[3][0] == 1, 1);
    cmd[12] = 0x10;
    ng_cell_command(c, t, hz, 0x02, cmd, 13, rx, r);
    CHECK_EQ("toggle echoed", r->pl[4][0], 0);

    /* Eight multiframes: SI1-SI4 by TC and nine paging blocks each. */
    r->n = 0;
    for (i = 0; i < 8u * 51u; i++) {
        t += frame;
        ng_cell_run(c, t, hz, rx, r);
        while (r->n) {
            u8 *p;
            r->n--;
            p = r->pl[r->n];
            fn = (u32)p[3] << 16 | (u32)p[4] << 8 | p[5];
            if (p[0] == 0x50 && fn % 51u == 2u && p[11] == 0x06) {
                si[(p[12] - 0x19u) & 3u]++;
            } else if (p[0] == 0x60 && p[11] == 0x06 && p[12] == 0x21) {
                pages++;
            }
            CHECK_EQ("blocks carry the BSIC", p[1], NG_CELL_BSIC);
            CHECK_EQ("blocks carry 33 bytes", r->len[r->n], 33);
        }
    }
    CHECK_EQ("SI1 once in eight multiframes", si[0], 1);
    CHECK_EQ("SI2 once", si[1], 1);
    CHECK_EQ("SI3 at TC 2, 4, 5 and 6", si[2], 4);
    CHECK_EQ("SI4 at TC 3 and 7", si[3], 2);
    CHECK_EQ("nine paging blocks a multiframe", pages, 72);

    /* An access burst is confirmed at the next frame, and the clock
     * survives a change of CPU clock. */
    ng_cell_command(c, t, hz, 0x0C, cmd, 8, rx, r);
    ng_cell_run(c, t + frame / 2u + frame / 2u, hz / 2u, rx, r);
    t += 2u * frame;
    ng_cell_run(c, t, hz / 2u, rx, r);
    for (i = 0; i < r->n && r->id[i] != 0x84; i++) {
    }
    CHECK_EQ("burst confirmed", i < r->n, 1);
}

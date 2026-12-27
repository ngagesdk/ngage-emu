/* The simulated GSM cell the cellular DSP stand-in receives (cell.h). */
#include "cell.h"
#include "test.h"

#include <string.h>

typedef struct Rx
{
    u32 n;
    u8 id[64];
    u8 obj[64];
    u8 pl[64][40];
    u32 len[64];
} Rx;

static Rx g_rx;
static NgCell g_cell;

static void rx(void *ctx, u8 obj, u8 id, const u8 *pl, u32 n)
{
    Rx *r = (Rx *)ctx;
    if (r->n < 64 && n <= 40) {
        r->id[r->n] = id;
        r->obj[r->n] = obj;
        memcpy(r->pl[r->n], pl, n);
        r->len[r->n] = n;
    }
    r->n++;
}

/* The last message, whole. */
typedef struct ScanRx
{
    u32 n, len;
    u8 obj, id, pl[NG_CELL_SEND_MAX];
} ScanRx;

static ScanRx g_scan;

static void scan_rx(void *ctx, u8 obj, u8 id, const u8 *pl, u32 n)
{
    ScanRx *r = (ScanRx *)ctx;
    r->n++;
    r->obj = obj;
    r->id = id;
    r->len = n;
    memcpy(r->pl, pl, n < sizeof r->pl ? n : sizeof r->pl);
}

/* The frame number ENOS decodes from SCH information (0x515E1DEC). */
static u32 sch_fn(const u8 *s)
{
    u32 t1 = (u32)(s[0] & 3u) << 9 | (u32)s[1] << 1 | (u32)(s[2] >> 7);
    u32 t2 = (u32)(s[2] & 0x7Cu) >> 2;
    u32 t3 = ((u32)(s[2] & 3u) << 1 | (s[3] & 1u)) * 10u + 1u;
    return 51u * ((t3 + 26u - t2) % 26u) + t3 + 51u * 26u * t1;
}

/* Runs the cell a frame at a time, up to two multiframes, until it sends
 * message id (for frame messages, of sub-type sub); copies its payload. */
static int wait_msg(u64 *t, u64 frame, u32 hz, u8 id, u8 sub, u8 out[40])
{
    u32 i, k;
    for (k = 0; k < 102u; k++) {
        g_rx.n = 0;
        *t += frame;
        ng_cell_run(&g_cell, *t, hz, rx, &g_rx);
        for (i = 0; i < g_rx.n && i < 64u; i++) {
            if (g_rx.id[i] == id && (id != 0x80 || g_rx.pl[i][0] == sub)) {
                memcpy(out, g_rx.pl[i], 40);
                return 1;
            }
        }
    }
    return 0;
}

/* Sends an uplink LAPDm frame (F0/0x1B) on the SDCCH. */
static u8 g_chan = 0x80; /* its sub-type; 0xB0 on the traffic channel */

static void uplink(u64 t, u32 hz, const u8 *l2, u32 n)
{
    u8 cmd[4 + 23 + 1];
    memset(cmd, 0x2B, sizeof cmd);
    cmd[0] = 0;
    cmd[1] = g_chan;
    cmd[2] = cmd[3] = 0;
    memcpy(cmd + 4, l2, n);
    cmd[sizeof cmd - 1] = 0;
    ng_cell_command(&g_cell, t, hz, 0x1B, cmd, sizeof cmd, rx, &g_rx);
}

/* A band scan: one answer a second later, with this carrier only if its
 * band was asked for. */
static void test_scan(void)
{
    const u32 hz = 104000000u;
    const u64 frame = (u64)hz * 3u / 650u;
    NgCell *c = &g_cell;
    u32 i;
    u64 t = 1000;
    memset(c, 0, sizeof *c);
    ng_cell_start(c, t, hz);
    for (i = 0; i < 2u; i++) {
        u8 bands = i ? 2u : 1u;
        u64 due;
        memset(&g_scan, 0, sizeof g_scan);
        ng_cell_command(c, t, hz, 0x57, &bands, 1, scan_rx, &g_scan);
        due = ng_cell_next(c);
        CHECK_EQ("scan: due in a second", due > t + 210u * frame && due < t + 225u * frame, 1);
        ng_cell_run(c, due - 1u, hz, scan_rx, &g_scan);
        CHECK_EQ("scan: not before", g_scan.n, 0);
        t = due + 1000u * frame; /* late: still one answer */
        ng_cell_run(c, t, hz, scan_rx, &g_scan);
        CHECK_EQ("scan: answered once", g_scan.n == 1 && g_scan.id == 0x8B && g_scan.obj == 0x03, 1);
        CHECK_EQ("scan: 40 carriers", g_scan.len, 162);
        CHECK_EQ("scan: the carrier", (u32)g_scan.pl[2] << 8 | g_scan.pl[3], NG_CELL_ARFCN);
        CHECK_EQ("scan: its level", (s8)g_scan.pl[5], i ? -128 : NG_CELL_LEVEL);
        CHECK_EQ("scan: no other", (s8)g_scan.pl[9] == -128 && (s8)g_scan.pl[161] == -128, 1);
        CHECK_EQ("scan: nothing more due", ng_cell_next(c) == ~(u64)0, 1);
    }
}

/* Opens the SDCCH with a first message, as the phone does. */
static void open_channel(u64 *t, u64 f, u32 h, const u8 *l3, u32 n)
{
    u8 cmd[13] = { 0 }, l2[23], m[40];
    cmd[8] = 0x80;
    ng_cell_command(&g_cell, *t, h, 0x02, cmd, 13, rx, &g_rx);
    l2[0] = 0x01;
    l2[1] = 0x3F;
    l2[2] = (u8)(n << 2 | 1u);
    memcpy(l2 + 3, l3, n);
    uplink(*t, h, l2, n + 3u);
    CHECK_EQ("call: UA", wait_msg(t, f, h, 0x80, 0x80, m) && m[11] == 0x73, 1);
}

/* The phone's I frame number ns, which acknowledges nr; more: goes on in the next. */
static void i_frame(u64 t, u32 h, u32 ns, u32 nr, const u8 *l3, u32 n, u32 more)
{
    u8 l2[23];
    l2[0] = 0x01;
    l2[1] = (u8)(nr << 5 | ns << 1);
    l2[2] = (u8)(n << 2 | more << 1 | 1u);
    memcpy(l2 + 3, l3, n);
    uplink(t, h, l2, n + 3u);
}

/* The next message from the network within some multiframes: its type; 0 for none. */
static u32 next_l3(u64 *t, u64 f, u32 h, u8 m[40])
{
    u32 k;
    for (k = 0; k < 20u; k++) {
        if (wait_msg(t, f, h, 0x80, g_chan, m) && !(m[11] & 1u)) {
            return m[14];
        }
    }
    return 0;
}

/* Follows the assignment: a new link on the traffic channel. */
static void take_tch(u64 *t, u64 f, u32 h)
{
    static const u8 sabm[] = { 0x01, 0x3F, 0x01 }, complete[] = { 0x06, 0x29, 0x00 };
    u8 cmd[13] = { 0 }, m[40];
    cmd[8] = 0xC1;
    g_chan = 0xB0;
    ng_cell_command(&g_cell, *t, h, 0x02, cmd, 13, rx, &g_rx);
    uplink(*t, h, sabm, sizeof sabm);
    CHECK_EQ("call: UA on the traffic channel", wait_msg(t, f, h, 0x80, 0xB0, m) && m[11] == 0x73, 1);
    i_frame(*t, h, 0, 0, complete, sizeof complete, 0);
}

static void go_idle(u64 t, u32 h)
{
    static const u8 disc[] = { 0x01, 0x53, 0x01 };
    u8 cmd[13] = { 0 };
    uplink(t, h, disc, sizeof disc);
    g_chan = 0x80;
    cmd[8] = 0x60;
    ng_cell_command(&g_cell, t, h, 0x02, cmd, 13, rx, &g_rx);
}

/* A frame of the phone's on SAPI 3. */
static void sms_frame(u64 t, u32 h, u32 addr, u32 ctl, const u8 *m, u32 n, u32 more)
{
    u8 l2[23];
    l2[0] = (u8)addr;
    l2[1] = (u8)ctl;
    l2[2] = (u8)(n << 2 | more << 1 | 1u);
    if (n) {
        memcpy(l2 + 3, m, n);
    }
    uplink(t, h, l2, n + 3u);
}

/* The network's next whole message on SAPI 3, its frames from number *ns on
 * acknowledged; ours was nr. Its length, 0 for none. */
static u32 sms_get(u64 *t, u64 f, u32 h, u32 *ns, u8 out[256])
{
    u8 m[40];
    u32 k, n = 0, len;
    for (k = 0; k < 40u; k++) {
        if (!wait_msg(t, f, h, 0x80, 0x80, m) || m[10] != 0x0Fu || m[11] & 1u) {
            continue;
        }
        CHECK_EQ("sms: frames in order", m[11] >> 1 & 7u, *ns);
        *ns = (*ns + 1u) & 7u;
        len = m[12] >> 2;
        memcpy(out + n, m + 13, len);
        n += len;
        sms_frame(*t, h, 0x0F, *ns << 5 | 1u, NULL, 0, 0);
        if (!(m[12] & 2u)) {
            return n;
        }
    }
    return 0;
}

/* Text messages, both ways. Goes on from a camped, registered phone. */
static void test_sms(u64 t, u64 f, u32 h)
{
    static const u8 service[] = { 0x05, 0x24, 0x74, 0x03, 0x33, 0x19, 0x81 };
    static const u8 paged[] = { 0x06, 0x27, 0x07, 0x03, 0x33, 0x19, 0x81 };
    /* "hellohello" to +46708251358 */
    static const u8 submit[] = { 0x09, 0x01, 0x20, 0x00, 0x07, 0x00, 0x05, 0x91, 0x51, 0x55, 0x10, 0x00, 0x16, 0x01, 0x00, 0x0B, 0x91, 0x64, 0x07, 0x28, 0x15, 0x53, 0xF8, 0x00, 0x00, 0x0A, 0xE8, 0x32, 0x9B, 0xFD, 0x46, 0x97, 0xD9 };
    static const u8 tail[] = { 0xEC, 0x37 };
    static const u8 cp_ack[] = { 0x09, 0x04 }, cp_ack_in[] = { 0x89, 0x04 };
    static const u8 report[] = { 0x89, 0x01, 0x02, 0x02, 0x00 };
    static const u8 stamp[7] = { 0x62, 0x21, 0x72, 0x51, 0x00, 0x00, 0x00 };
    static const u8 head[] = { 0x00, 0x04, 0x03, 0x81, 0x21, 0xF3, 0x00, 0x00, 0x62, 0x21, 0x72, 0x51, 0x00, 0x00, 0x00, 0x23 };
    NgCell *c = &g_cell;
    u8 m[40], all[256], r[5];
    u32 n, ns = 0, k;
    char long_text[NG_SMS_TEXT + 2u];

    open_channel(&t, f, h, service, sizeof service);
    CHECK_EQ("sms: service accepted", next_l3(&t, f, h, m), 0x21);
    i_frame(t, h, 0, 1, service, 0, 0);
    sms_frame(t, h, 0x0D, 0x3F, NULL, 0, 0);
    CHECK_EQ("sms: UA on SAPI 3", wait_msg(&t, f, h, 0x80, 0x80, m) && (m[10] == 0x0D || (wait_msg(&t, f, h, 0x80, 0x80, m) && m[10] == 0x0D)) && m[11] == 0x73, 1);
    sms_frame(t, h, 0x0D, 0x00, submit, 20, 1);
    sms_frame(t, h, 0x0D, 0x02, submit + 20, sizeof submit - 20u, 1);
    CHECK_EQ("sms: not before it is whole", c->sms_got, 0);
    sms_frame(t, h, 0x0D, 0x04, tail, sizeof tail, 0);
    CHECK_EQ("sms: one came", c->sms_got, 1);
    CHECK_EQ("sms: its number", strcmp(c->sms_number, "+46708251358"), 0);
    CHECK_EQ("sms: its text", strcmp(c->sms_text, "hellohello"), 0);
    n = sms_get(&t, f, h, &ns, all);
    CHECK_EQ("sms: acknowledged", n == 2 && all[0] == 0x89 && all[1] == 0x04, 1);
    n = sms_get(&t, f, h, &ns, all);
    CHECK_EQ("sms: and reported", n == 5 && all[1] == 0x01 && all[3] == 0x03 && all[4] == 0x07, 1);
    sms_frame(t, h, 0x0D, ns << 5 | 0x06u, cp_ack, sizeof cp_ack, 0);
    CHECK_EQ("sms: channel released", next_l3(&t, f, h, m) == 0x0D && m[13] == 0x06, 1);
    go_idle(t, h);

    memset(long_text, 'x', sizeof long_text);
    long_text[NG_SMS_TEXT + 1u] = 0;
    CHECK_EQ("sms: too long", ng_cell_sms(c, "123", long_text, stamp), 0);
    CHECK_EQ("sms: no such character", ng_cell_sms(c, "123", "a{b", stamp), 0);
    CHECK_EQ("sms: no such number", ng_cell_sms(c, "12x", "a", stamp), 0);
    CHECK_EQ("sms: to the phone", ng_cell_sms(c, "123", "Is this one longer than two frames?", stamp), 1);
    CHECK_EQ("sms: one at a time", ng_cell_sms(c, "123", "b", stamp), 0);
    for (k = 0; k < 20u && !(wait_msg(&t, f, h, 0x80, 0x60, m) && m[11] == 0x06 && m[12] == 0x21 && m[14] == 0x08); k++) {
    }
    CHECK_EQ("sms: pages the phone", k < 20u, 1);
    open_channel(&t, f, h, paged, sizeof paged);
    CHECK_EQ("sms: SABM from the network", wait_msg(&t, f, h, 0x80, 0x80, m) && m[10] == 0x0F && m[11] == 0x3F, 1);
    sms_frame(t, h, 0x0F, 0x73, NULL, 0, 0);
    ns = 0;
    n = sms_get(&t, f, h, &ns, all);
    CHECK_EQ("sms: its length", n, 3u + 2u + 6u + 1u + 1u + 15u + 31u);
    CHECK_EQ("sms: its head", all[0] == 0x09 && all[1] == 0x01 && all[2] == n - 3u && all[3] == 0x01 && all[11] == 0, 1);
    CHECK_EQ("sms: its transfer layer", memcmp(all + 13, head + 1, sizeof head - 1u), 0);
    r[0] = 0;
    sms_frame(t, h, 0x0D, ns << 5 | 0x00u, cp_ack_in, sizeof cp_ack_in, 0);
    memcpy(r, report, sizeof r);
    r[4] = all[4];
    sms_frame(t, h, 0x0D, ns << 5 | 0x02u, r, sizeof r, 0);
    CHECK_EQ("sms: the phone has it", c->sms, NG_SMS_DONE);
    n = sms_get(&t, f, h, &ns, all);
    CHECK_EQ("sms: report acknowledged", n == 2 && all[0] == 0x09 && all[1] == 0x04, 1);
    CHECK_EQ("sms: channel released again", next_l3(&t, f, h, m) == 0x0D && m[13] == 0x06, 1);
    go_idle(t, h);

    CHECK_EQ("sms: once more", ng_cell_sms(c, "+1", "", stamp), 1);
    for (k = 0; k < 500u && c->sms == NG_SMS_PAGING; k++) {
        (void)wait_msg(&t, f, h, 0x80, 0x60, m);
    }
    CHECK_EQ("sms: paging ends", c->sms, NG_SMS_FAILED);
}

/* Voice calls. Goes on from a camped, registered phone. */
static void test_calls(u64 t, u64 f, u32 h)
{
    static const u8 service[] = { 0x05, 0x24, 0x71, 0x03, 0x33, 0x19, 0x81, 0x08, 0x09, 0x10, 0x10, 0x10, 0x32, 0x54, 0x76, 0x98 };
    static const u8 other[] = { 0x05, 0x24, 0x78, 0x03, 0x33, 0x19, 0x81 };
    static const u8 setup1[20] = { 0x03, 0x45, 0x04, 0x06, 0x60, 0x04, 0x02, 0x00, 0x05, 0x81, 0x5E, 0x04, 0x81, 0x21, 0x43, 0xF5, 0x15, 0x01, 0x01, 0x7F };
    static const u8 setup2[2] = { 0x01, 0x00 };
    static const u8 ack[] = { 0x03, 0x0F }, bye[] = { 0x03, 0x65, 0x02, 0xE0, 0x90 }, done[] = { 0x03, 0x2A };
    static const u8 paged[] = { 0x06, 0x27, 0x07, 0x03, 0x33, 0x19, 0x81, 0x08, 0x09, 0x10, 0x10, 0x10, 0x32, 0x54, 0x76, 0x98 };
    static const u8 confirmed[] = { 0x83, 0x08 }, alerting[] = { 0x83, 0x01 }, connect[] = { 0x83, 0x47 }, release[] = { 0x83, 0x2D };
    static const u8 page[] = { 0x31, 0x06, 0x21, 0x00, 0x08, 0x09, 0x10, 0x10, 0x10, 0x32, 0x54, 0x76, 0x98, 0x2B };
    static const u8 call[] = { 0x03, 0x05, 0x04, 0x01, 0xA0, 0x34, 0x01, 0x5C, 0x03, 0x81, 0x21, 0xF3, 0x2B };
    NgCell *c = &g_cell;
    u8 m[40];
    u32 k;

    /* From the phone; its set-up comes in two pieces. */
    open_channel(&t, f, h, service, sizeof service);
    CHECK_EQ("call: service accepted", next_l3(&t, f, h, m), 0x21);
    i_frame(t, h, 0, 1, setup1, sizeof setup1, 1);
    CHECK_EQ("call: nothing on half a set-up", c->call, NG_CALL_NONE);
    i_frame(t, h, 1, 1, setup2, sizeof setup2, 0);
    CHECK_EQ("call: the number called", strcmp(c->call_number, "12345"), 0);
    CHECK_EQ("call: proceeding", next_l3(&t, f, h, m) == 0x02 && m[13] == 0x83, 1);
    CHECK_EQ("call: one frame at a time", next_l3(&t, f, h, m), 0);
    i_frame(t, h, 2, 2, setup2, 0, 0);
    CHECK_EQ("call: a traffic channel", next_l3(&t, f, h, m) == 0x2E && m[13] == 0x06 && m[15] == 0x0A, 1);
    take_tch(&t, f, h);
    CHECK_EQ("call: alerting", next_l3(&t, f, h, m), 0x01);
    CHECK_EQ("call: none for the phone meanwhile", ng_cell_call(c, "1"), 0);
    i_frame(t, h, 1, 1, setup2, 0, 0);
    CHECK_EQ("call: answered", next_l3(&t, f, h, m), 0x07);
    i_frame(t, h, 2, 2, ack, sizeof ack, 0);
    CHECK_EQ("call: on", c->call, NG_CALL_ACTIVE);
    i_frame(t, h, 3, 2, bye, sizeof bye, 0);
    CHECK_EQ("call: the phone hangs up", next_l3(&t, f, h, m), 0x2D);
    i_frame(t, h, 4, 3, done, sizeof done, 0);
    CHECK_EQ("call: channel released", next_l3(&t, f, h, m) == 0x0D && m[13] == 0x06, 1);
    go_idle(t, h);
    CHECK_EQ("call: over", c->call, NG_CALL_NONE);

    /* Supplementary services are not there. */
    open_channel(&t, f, h, other, sizeof other);
    CHECK_EQ("call: other services rejected", next_l3(&t, f, h, m), 0x22);
    go_idle(t, h);

    /* For the phone; the other side hangs up. */
    CHECK_EQ("call: wrong number", ng_cell_call(c, "12x"), 0);
    CHECK_EQ("call: to the phone", ng_cell_call(c, "123"), 1);
    for (k = 0; k < 20u && !(wait_msg(&t, f, h, 0x80, 0x60, m) && !memcmp(m + 10, page, sizeof page)); k++) {
    }
    CHECK_EQ("call: pages the phone", k < 20u, 1);
    open_channel(&t, f, h, paged, sizeof paged);
    CHECK_EQ("call: set-up", next_l3(&t, f, h, m) == 0x05 && !memcmp(m + 13, call, sizeof call), 1);
    i_frame(t, h, 0, 1, confirmed, sizeof confirmed, 0);
    CHECK_EQ("call: a traffic channel for it", next_l3(&t, f, h, m), 0x2E);
    take_tch(&t, f, h);
    i_frame(t, h, 1, 0, alerting, sizeof alerting, 0);
    CHECK_EQ("call: rings", c->call, NG_CALL_RINGING);
    CHECK_EQ("call: waits for the phone", next_l3(&t, f, h, m), 0);
    i_frame(t, h, 2, 0, connect, sizeof connect, 0);
    CHECK_EQ("call: answer acknowledged", next_l3(&t, f, h, m) == 0x0F && m[13] == 0x03, 1);
    CHECK_EQ("call: other side ends it", ng_cell_hang_up(c), 1);
    i_frame(t, h, 3, 1, setup2, 0, 0);
    CHECK_EQ("call: disconnect", next_l3(&t, f, h, m) == 0x25 && m[17] == 0x90, 1);
    i_frame(t, h, 4, 2, release, sizeof release, 0);
    CHECK_EQ("call: release complete", next_l3(&t, f, h, m), 0x2A);
    i_frame(t, h, 5, 3, setup2, 0, 0);
    CHECK_EQ("call: then the channel's release", next_l3(&t, f, h, m), 0x0D);
    go_idle(t, h);

    /* A phone that does not answer is given up. */
    CHECK_EQ("call: once more", ng_cell_call(c, ""), 1);
    for (k = 0; k < 500u && c->call; k++) {
        (void)wait_msg(&t, f, h, 0x80, 0x60, m);
    }
    CHECK_EQ("call: paging ends", k > 300u && k < 500u, 1);

    test_sms(t, f, h);
}

void test_cell(void)
{
    const u32 hz = 104000000u;
    const u64 frame = (u64)hz * 3u / 650u; /* cycles a frame, near enough */
    NgCell *c = &g_cell;
    Rx *r = &g_rx;
    u8 cmd[16];
    u8 s[4];
    u32 i, si[4] = { 0, 0, 0, 0 }, si13 = 0, pages = 0, levels = 0, fn;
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
            if (r->id[r->n] == 0xA0) {
                levels++;
                continue;
            }
            fn = (u32)p[3] << 16 | (u32)p[4] << 8 | p[5];
            if (p[0] == 0x50 && fn % 51u == 2u && p[11] == 0x06 && p[12] == 0x00) {
                si13++;
            } else if (p[0] == 0x50 && fn % 51u == 2u && p[11] == 0x06) {
                si[(p[12] - 0x19u) & 3u]++;
            } else if (p[0] == 0x60 && p[11] == 0x06 && p[12] == 0x21) {
                pages++;
            }
            CHECK_EQ("blocks carry the BSIC", p[1], NG_CELL_BSIC);
            CHECK_EQ("blocks carry 33 bytes", r->len[r->n], 33);
        }
    }
    CHECK_EQ("a level report each multiframe", levels, 8);
    CHECK_EQ("SI1 once in eight multiframes", si[0], 1);
    CHECK_EQ("SI2 once", si[1], 1);
    CHECK_EQ("SI3 at TC 2, 5 and 6", si[2], 3);
    CHECK_EQ("SI4 at TC 3 and 7", si[3], 2);
    CHECK_EQ("SI13 at TC 4", si13, 1);
    CHECK_EQ("nine paging blocks a multiframe", pages, 72);

    /* An access burst is confirmed at the next frame with its random
     * access value and its frame; the clock survives a change of CPU
     * clock. */
    cmd[2] = 0x0B; /* location updating */
    r->n = 0;
    ng_cell_command(c, t, hz, 0x0C, cmd, 8, rx, r);
    ng_cell_run(c, t + frame / 2u + frame / 2u, hz / 2u, rx, r);
    t += 2u * frame;
    ng_cell_run(c, t, hz / 2u, rx, r);
    for (i = 0; i < r->n && r->id[i] != 0x84; i++) {
    }
    CHECK_EQ("burst confirmed", i < r->n, 1);
    {
        const u32 h = hz / 2u;
        const u64 f = frame / 2u;
        u8 m[40], ra = r->pl[i][0];
        u32 lfn;
        u32 afn = (u32)r->pl[i][1] << 16 | (u32)r->pl[i][2] << 8 | r->pl[i][3];
        static const u8 sabm[] = { 0x01, 0x3F, 0x49, 0x05, 0x08, 0x70, 0x00, 0xF1, 0x10, 0xFF, 0xFE,
                                   0x33, 0x08, 0x09, 0x10, 0x10, 0x10, 0x32, 0x54, 0x76, 0x98 };
        static const u8 ack1[] = { 0x03, 0x21, 0x01 };
        static const u8 disc[] = { 0x01, 0x53, 0x01 };
        static const u8 accept[] = { 0x03, 0x00, 0x1D, 0x05, 0x02, 0x00, 0xF1, 0x10, 0x00, 0x01, 0x2B };
        static const u8 release[] = { 0x03, 0x02, 0x0D, 0x06, 0x0D, 0x00, 0x2B };
        CHECK_EQ("the access value sent", ra, 0x0B);
        CHECK_EQ("burst frame reported", afn < ng_cell_fn(c) && afn + 8u > ng_cell_fn(c), 1);

        /* The immediate assignment answers it at a paging block. */
        CHECK_EQ("assignment sent", wait_msg(&t, f, h, 0x80, 0x60, m), 1);
        CHECK_EQ("an immediate assignment", m[11] == 0x06 && m[12] == 0x3F, 1);
        CHECK_EQ("for an SDCCH/8 on timeslot 1", m[14], 0x41);
        CHECK_EQ("request reference: the value", m[17], ra);
        CHECK_EQ("request reference: T1' and T3", m[18], (u8)(((afn / 1326u) % 32u) << 3 | ((afn % 51u) >> 3)));
        CHECK_EQ("request reference: T3 and T2", m[19], (u8)(((afn % 51u) & 7u) << 5 | (afn % 26u)));

        /* On the SDCCH: the DSP asks for uplink frames; a SABM with the
         * location updating request gets a UA echoing it, then the
         * accept; its acknowledgement brings the channel release; a
         * DISC gets a UA. */
        memset(cmd, 0, sizeof cmd);
        cmd[8] = 0x80;
        r->n = 0;
        ng_cell_command(c, t, h, 0x02, cmd, 13, rx, r);
        CHECK_EQ("dedicated set-up acknowledged", r->n == 1 && r->id[0] == 0x89 && r->pl[0][0] == 0, 1);
        CHECK_EQ("uplink requested", wait_msg(&t, f, h, 0x86, 0, m) && m[0] == 0x80, 1);
        CHECK_EQ("an idle SDCCH sends fill frames", wait_msg(&t, f, h, 0x80, 0x80, m) && m[10] == 0x01 && m[11] == 0x03 && m[12] == 0x01, 1);
        fn = (u32)m[3] << 16 | (u32)m[4] << 8 | m[5];
        CHECK_EQ("on subchannel 0's frames", fn % 51u, 0);
        uplink(t, h, sabm, sizeof sabm);
        CHECK_EQ("UA", wait_msg(&t, f, h, 0x80, 0x80, m) && m[10] == 0x01 && m[11] == 0x73 && m[12] == 0x49, 1);
        CHECK_EQ("UA echoes the request", memcmp(m + 13, sabm + 3, sizeof sabm - 3), 0);
        CHECK_EQ("location updating accept", wait_msg(&t, f, h, 0x80, 0x80, m) && memcmp(m + 10, accept, sizeof accept) == 0, 1);
        CHECK_EQ("then fill", wait_msg(&t, f, h, 0x80, 0x80, m) && m[11] == 0x03, 1);
        uplink(t, h, ack1, sizeof ack1);
        CHECK_EQ("channel release", wait_msg(&t, f, h, 0x80, 0x80, m) && memcmp(m + 10, release, sizeof release) == 0, 1);
        uplink(t, h, disc, sizeof disc);
        CHECK_EQ("UA to DISC", wait_msg(&t, f, h, 0x80, 0x80, m) && m[10] == 0x01 && m[11] == 0x73 && m[12] == 0x01, 1);

        /* Back to idle: paging blocks again. */
        memset(cmd, 0, sizeof cmd);
        cmd[8] = 0x60;
        ng_cell_command(c, t, h, 0x02, cmd, 13, rx, r);
        CHECK_EQ("idle again", wait_msg(&t, f, h, 0x80, 0x60, m) && m[12] == 0x21, 1);
        /* Camped: the received level once a multiframe. */
        CHECK_EQ("level reported", wait_msg(&t, f, h, 0xA0, 0, m), 1);
        CHECK_EQ("level in dBm", (s8)m[3], NG_CELL_LEVEL);
        g_cell.level = -90;
        CHECK_EQ("measurements again", wait_msg(&t, frame, hz, 0xA0, 0, m), 1);
        CHECK_EQ("the level set", (s8)m[2] == -90 && (s8)m[3] == -90, 1);
        g_cell.level = 0;
        lfn = ng_cell_fn(c);
        CHECK_EQ("next a multiframe later", wait_msg(&t, f, h, 0xA0, 0, m) && ng_cell_fn(c) - lfn == 51u, 1);

        test_calls(t, f, h);
        t = g_cell.base_at + (g_cell.frame - g_cell.base_frame + 1u) * f;

        /* A one-phase packet access: a packet channel, whose blocks bring
         * dummy control blocks and calls for the phone's. */
        cmd[2] = 0x7A;
        ng_cell_command(c, t, h, 0x0C, cmd, 8, rx, r);
        CHECK_EQ("packet access answered", wait_msg(&t, f, h, 0x80, 0x60, m) && m[12] == 0x3F && m[17] == 0x7A, 1);
        CHECK_EQ("with a packet channel", m[13], 0x10);
        memset(cmd, 0, sizeof cmd);
        cmd[8] = 0x91;
        ng_cell_command(c, t, h, 0x02, cmd, 13, rx, r);
        CHECK_EQ("its downlink", wait_msg(&t, f, h, 0x80, 0x91, m), 1);
        fn = (u32)m[3] << 16 | (u32)m[4] << 8 | m[5];
        CHECK_EQ("in 13 frames' blocks", fn % 13u == 4u || fn % 13u == 8u || fn % 13u == 12u, 1);
        CHECK_EQ("control block to layer 1", m[10] >> 6 == 1 && r->obj[0] == 0x03, 1);
        CHECK_EQ("calls for the uplink", wait_msg(&t, f, h, 0x81, 0, m) && m[0] == 0x91, 1);
        r->n = 0;
        ng_cell_command(c, t, h, 0x24, cmd, 1, rx, r);
        for (i = 0; i < r->n && r->id[i] != 0x82; i++) {
        }
        CHECK_EQ("quality reported", i < r->n && r->obj[i] == 0x03 && (s8)r->pl[i][2] == NG_CELL_LEVEL, 1);
    }
    test_scan();
}

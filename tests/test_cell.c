/* The simulated GSM cell and its network (cell.h), block by block. */
#include "cell.h"
#include "test.h"

#include <string.h>

static NgCell g_cell;
static u32 g_fn; /* the frame the test has reached */

/* What the phone listens to. */
typedef enum Chan
{
    IDLE,  /* broadcast and paging blocks on timeslot 0 */
    SDCCH, /* timeslot 1 */
    FACCH  /* the traffic channel */
} Chan;

static Chan g_chan;

/* The next block of that channel, within some six seconds; 0 for none. */
static int next_block(u8 out[23])
{
    u32 k;
    for (k = 0; k < 1300u; k++) {
        u32 fn = g_fn = (g_fn + 1u) % NG_CELL_HYPER;
        if (g_chan == FACCH) {
            if (fn % 13u != 12u && fn % 13u % 4u == 0 && ng_cell_facch(&g_cell, out)) {
                return 1;
            }
        } else if (g_chan == SDCCH) {
            if (fn % 51u == 0 && ng_cell_block(&g_cell, fn, 1, out)) {
                return 1;
            }
        } else if (ng_cell_block(&g_cell, fn, 0, out)) {
            return 1;
        }
    }
    return 0;
}

/* The frame number ENOS decodes from SCH information (0x515E1DEC). */
static u32 sch_fn(const u8 *s)
{
    u32 t1 = (u32)(s[0] & 3u) << 9 | (u32)s[1] << 1 | (u32)(s[2] >> 7);
    u32 t2 = (u32)(s[2] & 0x7Cu) >> 2;
    u32 t3 = ((u32)(s[2] & 3u) << 1 | (s[3] & 1u)) * 10u + 1u;
    return 51u * ((t3 + 26u - t2) % 26u) + t3 + 51u * 26u * t1;
}

/* The next block with something in it: no fill frame, no empty page. */
static int next_msg(u8 out[23])
{
    u32 k;
    for (k = 0; k < 20u; k++) {
        if (!next_block(out)) {
            return 0;
        }
        if (g_chan == IDLE ? out[1] == 0x06 && (out[2] == 0x3F || (out[2] == 0x21 && out[4] == 0x08)) : out[1] != 0x03) {
            return 1;
        }
    }
    return 0;
}

/* Sends an uplink LAPDm frame. */
static void uplink(const u8 *l2, u32 n)
{
    u8 blk[23];
    memset(blk, 0x2B, sizeof blk);
    memcpy(blk, l2, n);
    if (g_chan == FACCH) {
        ng_cell_facch_uplink(&g_cell, blk);
    } else {
        ng_cell_uplink(&g_cell, 1, blk);
    }
}

/* Opens the SDCCH with a first message, as the phone does. */
static void open_channel(const u8 *l3, u32 n)
{
    u8 l2[23], m[23];
    ng_cell_access(&g_cell, g_fn, 0x1B);
    CHECK_EQ("call: immediate assignment", next_msg(m) && m[2] == 0x3F && m[7] == 0x1B, 1);
    g_chan = SDCCH;
    l2[0] = 0x01;
    l2[1] = 0x3F;
    l2[2] = (u8)(n << 2 | 1u);
    memcpy(l2 + 3, l3, n);
    uplink(l2, n + 3u);
    CHECK_EQ("call: UA", next_msg(m) && m[1] == 0x73, 1);
}

/* The phone's I frame number ns, which acknowledges nr; more: goes on in the next. */
static void i_frame(u32 ns, u32 nr, const u8 *l3, u32 n, u32 more)
{
    u8 l2[23];
    l2[0] = 0x01;
    l2[1] = (u8)(nr << 5 | ns << 1);
    l2[2] = (u8)(n << 2 | more << 1 | 1u);
    memcpy(l2 + 3, l3, n);
    uplink(l2, n + 3u);
}

/* The next layer 3 message from the network: its type; 0 for none. */
static u32 next_l3(u8 m[23])
{
    u32 k;
    for (k = 0; k < 20u && next_msg(m); k++) {
        if (!(m[1] & 1u)) {
            return m[4];
        }
    }
    return 0;
}

/* Follows the assignment: a new link on the traffic channel. */
static void take_tch(void)
{
    static const u8 sabm[] = { 0x01, 0x3F, 0x01 }, complete[] = { 0x06, 0x29, 0x00 };
    u8 m[23];
    g_chan = FACCH;
    uplink(sabm, sizeof sabm);
    CHECK_EQ("call: UA on the traffic channel", next_msg(m) && m[1] == 0x73, 1);
    i_frame(0, 0, complete, sizeof complete, 0);
}

static void go_idle(void)
{
    static const u8 disc[] = { 0x01, 0x53, 0x01 };
    u8 m[23] = { 0 };
    u32 k;
    uplink(disc, sizeof disc);
    for (k = 0; k < 4u && next_msg(m) && m[1] != 0x73; k++) { /* what waited goes first */
    }
    CHECK_EQ("call: UA to DISC", m[1], 0x73);
    g_chan = IDLE;
}

/* A frame of the phone's on SAPI 3. */
static void sms_frame(u32 addr, u32 ctl, const u8 *m, u32 n, u32 more)
{
    u8 l2[23];
    l2[0] = (u8)addr;
    l2[1] = (u8)ctl;
    l2[2] = (u8)(n << 2 | more << 1 | 1u);
    if (n) {
        memcpy(l2 + 3, m, n);
    }
    uplink(l2, n + 3u);
}

/* The network's next whole message on SAPI 3, its frames from number *ns on
 * acknowledged; ours was nr. Its length, 0 for none. */
static u32 sms_get(u32 *ns, u8 out[256])
{
    u8 m[23];
    u32 k, n = 0, len;
    for (k = 0; k < 40u; k++) {
        if (!next_msg(m) || m[0] != 0x0Fu || m[1] & 1u) {
            continue;
        }
        CHECK_EQ("sms: frames in order", m[1] >> 1 & 7u, *ns);
        *ns = (*ns + 1u) & 7u;
        len = m[2] >> 2;
        memcpy(out + n, m + 3, len);
        n += len;
        sms_frame(0x0F, *ns << 5 | 1u, NULL, 0, 0);
        if (!(m[2] & 2u)) {
            return n;
        }
    }
    return 0;
}

/* Text messages, both ways. Goes on from a camped, registered phone. */
static void test_sms(void)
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
    u8 m[23], all[256], r[5];
    u32 n, ns = 0, k;
    char long_text[NG_SMS_TEXT + 2u];

    open_channel(service, sizeof service);
    CHECK_EQ("sms: service accepted", next_l3(m), 0x21);
    i_frame(0, 1, service, 0, 0);
    sms_frame(0x0D, 0x3F, NULL, 0, 0);
    CHECK_EQ("sms: UA on SAPI 3", next_msg(m) && (m[0] == 0x0D || (next_msg(m) && m[0] == 0x0D)) && m[1] == 0x73, 1);
    sms_frame(0x0D, 0x00, submit, 20, 1);
    sms_frame(0x0D, 0x02, submit + 20, sizeof submit - 20u, 1);
    CHECK_EQ("sms: not before it is whole", c->sms_got, 0);
    sms_frame(0x0D, 0x04, tail, sizeof tail, 0);
    CHECK_EQ("sms: one came", c->sms_got, 1);
    CHECK_EQ("sms: its number", strcmp(c->sms_number, "+46708251358"), 0);
    CHECK_EQ("sms: its text", strcmp(c->sms_text, "hellohello"), 0);
    n = sms_get(&ns, all);
    CHECK_EQ("sms: acknowledged", n == 2 && all[0] == 0x89 && all[1] == 0x04, 1);
    n = sms_get(&ns, all);
    CHECK_EQ("sms: and reported", n == 5 && all[1] == 0x01 && all[3] == 0x03 && all[4] == 0x07, 1);
    sms_frame(0x0D, ns << 5 | 0x06u, cp_ack, sizeof cp_ack, 0);
    CHECK_EQ("sms: channel released", next_l3(m) == 0x0D && m[3] == 0x06, 1);
    go_idle();

    /* The same with a real network behind the cell, which refuses it. */
    c->real = 1;
    open_channel(service, sizeof service);
    CHECK_EQ("sms: accepted for the real network", next_l3(m), 0x21);
    i_frame(0, 1, service, 0, 0);
    sms_frame(0x0D, 0x3F, NULL, 0, 0);
    CHECK_EQ("sms: UA again", next_msg(m) && (m[0] == 0x0D || (next_msg(m) && m[0] == 0x0D)) && m[1] == 0x73, 1);
    sms_frame(0x0D, 0x00, submit, 20, 1);
    sms_frame(0x0D, 0x02, submit + 20, sizeof submit - 20u, 1);
    sms_frame(0x0D, 0x04, tail, sizeof tail, 0);
    CHECK_EQ("sms: waits for the real network", c->sms_out == 22u && !memcmp(c->sms_submit, submit + 13, 20), 1);
    ns = 0;
    n = sms_get(&ns, all);
    CHECK_EQ("sms: only acknowledged so far", n == 2 && all[1] == 0x04 && !c->sl.out_n, 1);
    ng_cell_sms_sent(c, 38);
    n = sms_get(&ns, all);
    CHECK_EQ("sms: then refused", n == 7 && all[3] == 0x05 && all[4] == 0x07 && all[6] == 38, 1);
    ng_cell_sms_sent(c, 0);
    CHECK_EQ("sms: one report", c->sl.out_n, 0);
    c->real = 0;
    go_idle();

    memset(long_text, 'x', sizeof long_text);
    long_text[NG_SMS_TEXT + 1u] = 0;
    CHECK_EQ("sms: too long", ng_cell_sms(c, "123", long_text, stamp), 0);
    CHECK_EQ("sms: no such character", ng_cell_sms(c, "123", "a{b", stamp), 0);
    CHECK_EQ("sms: no such number", ng_cell_sms(c, "12x", "a", stamp), 0);
    CHECK_EQ("sms: to the phone", ng_cell_sms(c, "123", "Is this one longer than two frames?", stamp), 1);
    CHECK_EQ("sms: one at a time", ng_cell_sms(c, "123", "b", stamp), 0);
    for (k = 0; k < 20u && !(next_msg(m) && m[1] == 0x06 && m[2] == 0x21 && m[4] == 0x08); k++) {
    }
    CHECK_EQ("sms: pages the phone", k < 20u, 1);
    open_channel(paged, sizeof paged);
    CHECK_EQ("sms: SABM from the network", next_msg(m) && m[0] == 0x0F && m[1] == 0x3F, 1);
    sms_frame(0x0F, 0x73, NULL, 0, 0);
    ns = 0;
    n = sms_get(&ns, all);
    CHECK_EQ("sms: its length", n, 3u + 2u + 6u + 1u + 1u + 15u + 31u);
    CHECK_EQ("sms: its head", all[0] == 0x09 && all[1] == 0x01 && all[2] == n - 3u && all[3] == 0x01 && all[11] == 0, 1);
    CHECK_EQ("sms: its transfer layer", memcmp(all + 13, head + 1, sizeof head - 1u), 0);
    r[0] = 0;
    sms_frame(0x0D, ns << 5 | 0x00u, cp_ack_in, sizeof cp_ack_in, 0);
    memcpy(r, report, sizeof r);
    r[4] = all[4];
    sms_frame(0x0D, ns << 5 | 0x02u, r, sizeof r, 0);
    CHECK_EQ("sms: the phone has it", c->sms, NG_SMS_DONE);
    n = sms_get(&ns, all);
    CHECK_EQ("sms: report acknowledged", n == 2 && all[0] == 0x09 && all[1] == 0x04, 1);
    CHECK_EQ("sms: channel released again", next_l3(m) == 0x0D && m[3] == 0x06, 1);
    go_idle();

    CHECK_EQ("sms: once more", ng_cell_sms(c, "+1", "", stamp), 1);
    for (k = 0; k < 500u && c->sms == NG_SMS_PAGING; k++) {
        (void)next_msg(m);
    }
    CHECK_EQ("sms: paging ends", c->sms, NG_SMS_FAILED);
}

/* Voice calls. Goes on from a camped, registered phone. */
static void test_calls(void)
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
    u8 m[23];
    u32 k;

    /* From the phone; its set-up comes in two pieces. */
    open_channel(service, sizeof service);
    CHECK_EQ("call: service accepted", next_l3(m), 0x21);
    i_frame(0, 1, setup1, sizeof setup1, 1);
    CHECK_EQ("call: nothing on half a set-up", c->call, NG_CALL_NONE);
    i_frame(1, 1, setup2, sizeof setup2, 0);
    CHECK_EQ("call: the number called", strcmp(c->call_number, "12345"), 0);
    CHECK_EQ("call: proceeding", next_l3(m) == 0x02 && m[3] == 0x83, 1);
    CHECK_EQ("call: one frame at a time", next_l3(m), 0);
    i_frame(2, 2, setup2, 0, 0);
    CHECK_EQ("call: a traffic channel", next_l3(m) == 0x2E && m[3] == 0x06 && m[5] == 0x0A, 1);
    take_tch();
    CHECK_EQ("call: alerting", next_l3(m), 0x01);
    CHECK_EQ("call: none for the phone meanwhile", ng_cell_call(c, "1"), 0);
    i_frame(1, 1, setup2, 0, 0);
    CHECK_EQ("call: answered", next_l3(m), 0x07);
    i_frame(2, 2, ack, sizeof ack, 0);
    CHECK_EQ("call: on", c->call, NG_CALL_ACTIVE);
    i_frame(3, 2, bye, sizeof bye, 0);
    CHECK_EQ("call: the phone hangs up", next_l3(m), 0x2D);
    i_frame(4, 3, done, sizeof done, 0);
    CHECK_EQ("call: channel released", next_l3(m) == 0x0D && m[3] == 0x06, 1);
    go_idle();
    CHECK_EQ("call: over", c->call, NG_CALL_NONE);

    /* Ended while the phone changes to the traffic channel. */
    c->real = 1;
    open_channel(service, sizeof service);
    CHECK_EQ("call: accepted for the real network", next_l3(m), 0x21);
    i_frame(0, 1, setup1, sizeof setup1, 1);
    i_frame(1, 1, setup2, sizeof setup2, 0);
    CHECK_EQ("call: too early to connect", ng_cell_connect(c), 0);
    CHECK_EQ("call: refused", ng_cell_end(c, 63), 1);
    CHECK_EQ("call: proceeding all the same", next_l3(m), 0x02);
    i_frame(2, 2, setup2, 0, 0);
    CHECK_EQ("call: the traffic channel first", next_l3(m), 0x2E);
    take_tch();
    CHECK_EQ("call: then the reason", next_l3(m) == 0x25 && m[7] == 0xBF, 1);
    c->real = 0;
    go_idle();

    /* Supplementary services are not there. */
    open_channel(other, sizeof other);
    CHECK_EQ("call: other services rejected", next_l3(m), 0x22);
    go_idle();

    /* For the phone; the other side hangs up. */
    CHECK_EQ("call: wrong number", ng_cell_call(c, "12x"), 0);
    CHECK_EQ("call: to the phone", ng_cell_call(c, "123"), 1);
    for (k = 0; k < 20u && !(next_msg(m) && !memcmp(m, page, sizeof page)); k++) {
    }
    CHECK_EQ("call: pages the phone", k < 20u, 1);
    open_channel(paged, sizeof paged);
    CHECK_EQ("call: set-up", next_l3(m) == 0x05 && !memcmp(m + 3, call, sizeof call), 1);
    i_frame(0, 1, confirmed, sizeof confirmed, 0);
    CHECK_EQ("call: a traffic channel for it", next_l3(m), 0x2E);
    take_tch();
    i_frame(1, 0, alerting, sizeof alerting, 0);
    CHECK_EQ("call: rings", c->call, NG_CALL_RINGING);
    CHECK_EQ("call: waits for the phone", next_l3(m), 0);
    i_frame(2, 0, connect, sizeof connect, 0);
    CHECK_EQ("call: answer acknowledged", next_l3(m) == 0x0F && m[3] == 0x03, 1);
    CHECK_EQ("call: other side ends it", ng_cell_hang_up(c), 1);
    i_frame(3, 1, setup2, 0, 0);
    CHECK_EQ("call: disconnect", next_l3(m) == 0x25 && m[7] == 0x90, 1);
    i_frame(4, 2, release, sizeof release, 0);
    CHECK_EQ("call: release complete", next_l3(m), 0x2A);
    i_frame(5, 3, setup2, 0, 0);
    CHECK_EQ("call: then the channel's release", next_l3(m), 0x0D);
    go_idle();

    /* An international number. */
    CHECK_EQ("call: with a +", ng_cell_call(c, "+123"), 1);
    open_channel(paged, sizeof paged);
    CHECK_EQ("call: international", next_l3(m) == 0x05 && m[3 + 9] == 0x91 && m[3 + 10] == 0x21 && m[3 + 11] == 0xF3, 1);
    go_idle();

    /* A phone that does not answer is given up. */
    CHECK_EQ("call: once more", ng_cell_call(c, ""), 1);
    for (k = 0; k < 500u && c->call; k++) {
        (void)next_msg(m);
    }
    CHECK_EQ("call: paging ends", k > 300u && k < 500u, 1);

    test_sms();
}

void test_cell(void)
{
    static const u8 sabm[] = { 0x01, 0x3F, 0x49, 0x05, 0x08, 0x70, 0x00, 0xF1, 0x10, 0xFF, 0xFE,
                               0x33, 0x08, 0x09, 0x10, 0x10, 0x10, 0x32, 0x54, 0x76, 0x98 };
    static const u8 ack1[] = { 0x03, 0x21, 0x01 }, ack2[] = { 0x03, 0x41, 0x01 };
    static const u8 info[] = { 0x05, 0x32, 0x43, 0x07, 0x86, 0xC5, 0x16, 0x94, 0x5D, 0x9F, 0x03 };
    static const u8 accept[] = { 0x03, 0x00, 0x1D, 0x05, 0x02, 0x00, 0xF1, 0x10, 0x00, 0x01, 0x2B };
    static const u8 release[] = { 0x03, 0x02, 0x0D, 0x06, 0x0D, 0x00, 0x2B };
    NgCell *c = &g_cell;
    u8 s[4], m[23];
    u32 i, si[4] = { 0, 0, 0, 0 }, si13 = 0, pages = 0, afn;

    ng_cell_sch(s, NG_CELL_BSIC, 1234558u); /* an SCH frame: mod 51 = 1 */
    CHECK_EQ("SCH carries the BSIC", s[0] >> 2, NG_CELL_BSIC);
    CHECK_EQ("SCH carries the frame number", sch_fn(s), 1234558u);
    ng_cell_sch(s, 0x3F, 2715647u - 9u);
    CHECK_EQ("SCH near the hyperframe's end", sch_fn(s), 2715647u - 9u);

    ng_cell_set_network(c, "310260");
    ng_cell_start(c);
    g_chan = IDLE;
    g_fn = 51u * 8u * 100u - 1u;
    for (i = 0; i < 80u; i++) {
        if (next_block(m) && m[1] == 0x06 && (m[2] == 0x1B || m[2] == 0x1C)) {
            const u8 *lai = m + (m[2] == 0x1B ? 5 : 3);
            CHECK_EQ("another network's code", lai[0] == 0x13 && lai[1] == 0x00 && lai[2] == 0x62 && lai[4] == 1, 1);
            si[0]++;
        }
    }
    CHECK_EQ("in SI3 and SI4", si[0] >= 4u, 1);
    si[0] = 0;
    memset(c, 0, sizeof *c);
    c->level = -90;
    ng_cell_start(c);
    CHECK_EQ("the level stays", ng_cell_level(c), -90);
    c->level = 0;
    CHECK_EQ("the usual level", ng_cell_level(c), NG_CELL_LEVEL);

    /* Eight multiframes: SI1-SI4 by TC and nine paging blocks each. */
    g_chan = IDLE;
    g_fn = 51u * 8u * 100u - 1u;
    for (i = 0; i < 80u; i++) {
        CHECK_EQ("a block", next_block(m), 1);
        if (g_fn % 51u == 2u && m[1] == 0x06 && m[2] == 0x00) {
            si13++;
        } else if (g_fn % 51u == 2u && m[1] == 0x06) {
            si[(m[2] - 0x19u) & 3u]++;
        } else if (m[1] == 0x06 && m[2] == 0x21) {
            pages++;
        }
    }
    CHECK_EQ("in eight multiframes", g_fn / 51u, 807);
    CHECK_EQ("SI1 once in eight multiframes", si[0], 1);
    CHECK_EQ("SI2 once", si[1], 1);
    CHECK_EQ("SI3 at TC 2, 5 and 6", si[2], 3);
    CHECK_EQ("SI4 at TC 3 and 7", si[3], 2);
    CHECK_EQ("SI13 at TC 4", si13, 1);
    CHECK_EQ("nine paging blocks a multiframe", pages, 72);

    /* The immediate assignment answers an access burst at a paging block. */
    afn = g_fn;
    ng_cell_access(c, afn, 0x0B); /* location updating */
    CHECK_EQ("an immediate assignment", next_msg(m) && m[1] == 0x06 && m[2] == 0x3F, 1);
    CHECK_EQ("for an SDCCH/8 on timeslot 1", m[4], 0x41);
    CHECK_EQ("request reference: the value", m[7], 0x0B);
    CHECK_EQ("request reference: T1' and T3", m[8], (u8)(((afn / 1326u) % 32u) << 3 | ((afn % 51u) >> 3)));
    CHECK_EQ("request reference: T3 and T2", m[9], (u8)(((afn % 51u) & 7u) << 5 | (afn % 26u)));

    /* On the SDCCH: a SABM with the location updating request gets a UA
     * echoing it, then the accept; its acknowledgement brings the channel
     * release; a DISC gets a UA. */
    g_chan = SDCCH;
    CHECK_EQ("an idle SDCCH sends fill frames", next_block(m) && m[0] == 0x01 && m[1] == 0x03 && m[2] == 0x01, 1);
    uplink(sabm, sizeof sabm);
    CHECK_EQ("UA", next_block(m) && m[0] == 0x01 && m[1] == 0x73 && m[2] == 0x49, 1);
    CHECK_EQ("UA echoes the request", memcmp(m + 3, sabm + 3, sizeof sabm - 3), 0);
    CHECK_EQ("location updating accept", next_block(m) && memcmp(m, accept, sizeof accept) == 0, 1);
    CHECK_EQ("then fill", next_block(m) && m[1] == 0x03, 1);
    uplink(ack1, sizeof ack1);
    CHECK_EQ("channel release", next_block(m) && memcmp(m, release, sizeof release) == 0, 1);
    go_idle();

    test_calls();

    /* A network with a name tells it once it has accepted the phone. */
    ng_cell_set_name(c, "E-Plus");
    ng_cell_set_network(c, "26203");
    ng_cell_start(c);
    g_chan = IDLE;
    ng_cell_access(c, g_fn, 0x0B);
    CHECK_EQ("name: a channel", next_msg(m) && m[2] == 0x3F, 1);
    g_chan = SDCCH;
    uplink(sabm, sizeof sabm);
    CHECK_EQ("name: UA", next_msg(m) && m[1] == 0x73, 1);
    CHECK_EQ("name: accepted by 262 03", next_l3(m) == 0x02 && m[5] == 0x62 && m[6] == 0xF2 && m[7] == 0x30, 1);
    uplink(ack1, sizeof ack1);
    CHECK_EQ("name: MM information", next_msg(m) && !memcmp(m + 3, info, sizeof info), 1);
    uplink(ack2, sizeof ack2);
    CHECK_EQ("name: channel release", next_msg(m) && m[3] == 0x06 && m[4] == 0x0D, 1);
    ng_cell_set_name(c, "");
}

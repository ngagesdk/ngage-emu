/* The Bluetooth module's link and its bridge to a host controller (btmod.h). */
#include "btcpu.h"
#include "btmod.h"
#include "test.h"

#include <string.h>

#define HZ 26000000u

static NgBtModule g_bt;
static int g_irqs;

/* A host controller that records what it is sent and answers from a list. */
typedef struct FakeHost
{
    u8 sent[16][264];
    unsigned sent_len[16], n_sent;
    u8 reply[16][64];
    unsigned reply_len[16], n_reply, next_reply;
    unsigned n_recv; /* times looked at */
} FakeHost;

static FakeHost g_fake;

static int fake_send(void *ctx, const u8 *pkt, unsigned len)
{
    FakeHost *f = (FakeHost *)ctx;
    if (f->n_sent < 16 && len <= 264) {
        memcpy(f->sent[f->n_sent], pkt, len);
        f->sent_len[f->n_sent] = len;
    }
    f->n_sent++;
    return 1;
}

static int fake_recv(void *ctx, u8 *buf, unsigned cap)
{
    FakeHost *f = (FakeHost *)ctx;
    unsigned n;
    f->n_recv++;
    if (f->next_reply >= f->n_reply) {
        return 0;
    }
    n = f->reply_len[f->next_reply];
    if (n > cap) {
        return -1;
    }
    memcpy(buf, f->reply[f->next_reply++], n);
    return (int)n;
}

static const NgBtHost g_host = { &g_fake, fake_send, fake_recv, "the fake controller" };

static void fake_reply(const u8 *pkt, unsigned len)
{
    memcpy(g_fake.reply[g_fake.n_reply], pkt, len);
    g_fake.reply_len[g_fake.n_reply++] = len;
}

static void irq(void *ctx)
{
    (void)ctx;
    g_irqs++;
}

static void start(const NgBtHost *host)
{
    memset(&g_bt, 0, sizeof g_bt);
    memset(&g_fake, 0, sizeof g_fake);
    g_bt.irq = irq;
    g_bt.hz = HZ;
    g_irqs = 0;
    ng_bt_attach(&g_bt, host);
    ng_bt_reset(&g_bt);
}

/* Runs until the module reports its reset done. */
static void wait_reset(u64 *now)
{
    while (!(g_bt.status & 0x0080u) && *now < 100000000u) {
        *now += 1000;
        ng_bt_advance(&g_bt, *now);
    }
}

/* Releases reset and waits for it. */
static void release(u64 *now)
{
    ng_bt_write(&g_bt, 6, 0, *now);
    ng_bt_write(&g_bt, 6, 1, *now);
    wait_reset(now);
}

/* Sends an H4 packet as btldd does: header 0x8000|n, words, 0xC000|n. */
static void phone_send(const u8 *h4, unsigned len, u64 now)
{
    u8 msg[64];
    unsigned n = 0, i;
    msg[n++] = h4[0];
    msg[n++] = 0;
    memcpy(msg + n, h4 + 1, len - 1);
    n += len - 1;
    ng_bt_write(&g_bt, 8, (u16)(0x8000u | n), now);
    for (i = 0; i < n; i += 2) {
        ng_bt_write(&g_bt, 0, (u16)(msg[i] << 8 | (i + 1 < n ? msg[i + 1] : 0)), now);
    }
    ng_bt_write(&g_bt, 8, (u16)(0xC000u | n), now);
}

/* Reads the waiting message as btldd does; returns its length. */
static unsigned phone_read(u8 *out, u64 now)
{
    unsigned n, i;
    if (!(g_bt.status & 0x0010u)) {
        return 0;
    }
    n = ng_bt_read(&g_bt, 1, now);
    for (i = 0; i < n; i += 2) {
        u16 w = ng_bt_read(&g_bt, 0, now);
        out[i] = (u8)(w >> 8);
        if (i + 1 < n) {
            out[i + 1] = (u8)w;
        }
    }
    return n;
}

static void test_standin(void)
{
    static const u8 bufsize[] = { 1, 0x05, 0x10, 0 };
    static const u8 selftest[] = { 1, 0x03, 0xFC, 5, 0, 1, 0, 0, 7 };
    u8 m[128];
    u64 now = 0;
    unsigned n;
    start(NULL);
    release(&now);
    CHECK_EQ("bt stand-in: reset done", g_bt.status & 0x0080u, 0x0080u);
    CHECK_EQ("bt stand-in: reason", ng_bt_read(&g_bt, 9, now), 8);
    ng_bt_write(&g_bt, 10, 0x8000u, now);
    now += 1000000;
    ng_bt_advance(&g_bt, now);
    CHECK_EQ("bt stand-in: awake, with a header", ng_bt_read(&g_bt, 6, now), 0x004Cu);
    CHECK_EQ("bt stand-in: may send 520 bytes at once", ng_bt_read(&g_bt, 8, now), 520);
    ng_bt_write(&g_bt, 8, 0x8004u, now);
    CHECK_EQ("bt stand-in: no answer to the question", ng_bt_read(&g_bt, 6, now), 0x000Cu);
    phone_send(bufsize, sizeof bufsize, now);
    n = phone_read(m, now);
    CHECK_EQ("bt stand-in: buffer size answer", n, 2 + 13);
    CHECK_EQ("bt stand-in: event", m[0], 4);
    CHECK_EQ("bt stand-in: command complete", m[2], 0x0E);
    CHECK_EQ("bt stand-in: ACL length", m[8] | m[9] << 8, 512);
    /* the self-test's two answers come in one message */
    phone_send(selftest, sizeof selftest, now);
    n = phone_read(m, now);
    CHECK_EQ("bt stand-in: self-test answers", n, (2 + 6) + (2 + 9));
    CHECK_EQ("bt stand-in: vendor event", m[8 + 2], 0xFF);
    CHECK_EQ("bt stand-in: test id", m[8 + 2 + 4], 1);
    CHECK_EQ("bt stand-in: test passed", m[8 + 2 + 5], 0);
    CHECK_EQ("bt stand-in: nothing more", g_bt.status & 0x0010u, 0);
}

static void test_bridge(void)
{
    static const u8 reset_done[] = { 4, 0x0E, 4, 1, 0x03, 0x0C, 0 };
    static const u8 hbs_done[] = { 4, 0x0E, 4, 1, 0x33, 0x0C, 0 };
    static const u8 name_done[] = { 4, 0x0E, 4, 1, 0x13, 0x0C, 0 };
    static const u8 bufsize[] = { 1, 0x05, 0x10, 0 };
    static const u8 bufsize_done[] = { 4, 0x0E, 11, 1, 0x05, 0x10, 0, 0xFD, 0x03, 0x40, 8, 0, 8, 0 };
    static const u8 selftest[] = { 1, 0x03, 0xFC, 5, 0, 1, 0, 0, 7 };
    static const u8 acl_out[] = { 2, 0x01, 0x20, 3, 0, 0xAA, 0xBB, 0xCC };
    static const u8 acl_in[] = { 2, 0x01, 0x20, 2, 0, 0x11, 0x22 };
    u8 m[128];
    u64 now = 0;
    unsigned n;
    start(&g_host);
    fake_reply(reset_done, sizeof reset_done);
    fake_reply(hbs_done, sizeof hbs_done);
    fake_reply(name_done, sizeof name_done);
    /* the phone's command waits until the bridge's own are done */
    ng_bt_write(&g_bt, 6, 0, now);
    ng_bt_write(&g_bt, 6, 1, now);
    CHECK_EQ("bt bridge: reset sent alone", g_fake.n_sent, 1);
    CHECK_EQ("bt bridge: reset not done yet", g_bt.status & 0x0080u, 0);
    wait_reset(&now);
    CHECK_EQ("bt bridge: set up with three commands", g_fake.n_sent, 3);
    CHECK_EQ("bt bridge: HCI_Reset", g_fake.sent[0][1] | g_fake.sent[0][2] << 8, 0x0C03);
    CHECK_EQ("bt bridge: Host_Buffer_Size", g_fake.sent[1][1] | g_fake.sent[1][2] << 8, 0x0C33);
    CHECK_EQ("bt bridge: host ACL length", g_fake.sent[1][4] | g_fake.sent[1][5] << 8, NG_BT_ACL_MAX);
    CHECK_EQ("bt bridge: the module's name", memcmp(g_fake.sent[2], "\x01\x13\x0C\xF8Nokia 3650", 15), 0);
    CHECK_EQ("bt bridge: name command whole", g_fake.sent_len[2], 4 + 248);
    CHECK_EQ("bt bridge: reset done once answered", g_bt.status & 0x0080u, 0x0080u);
    CHECK_EQ("bt bridge: its answers stay out", g_bt.status & 0x0010u, 0);
    /* commands go through; the buffer size is capped */
    phone_send(bufsize, sizeof bufsize, now);
    CHECK_EQ("bt bridge: command forwarded", g_fake.n_sent, 4);
    fake_reply(bufsize_done, sizeof bufsize_done);
    now += 100000;
    ng_bt_advance(&g_bt, now);
    n = phone_read(m, now);
    CHECK_EQ("bt bridge: answer passed on", n, 2 + 13);
    CHECK_EQ("bt bridge: ACL length capped", m[8] | m[9] << 8, NG_BT_ACL_MAX);
    CHECK_EQ("bt bridge: ACL count kept", m[11], 8);
    /* Nokia's vendor command stays with the stand-in */
    phone_send(selftest, sizeof selftest, now);
    CHECK_EQ("bt bridge: vendor command not forwarded", g_fake.n_sent, 4);
    n = phone_read(m, now);
    CHECK_EQ("bt bridge: vendor command answered", m[8 + 2], 0xFF);
    /* ACL data both ways, over a connection taken as up */
    g_bt.links = 1;
    phone_send(acl_out, sizeof acl_out, now);
    CHECK_EQ("bt bridge: ACL forwarded", g_fake.n_sent, 5);
    CHECK_EQ("bt bridge: ACL as sent", memcmp(g_fake.sent[4], acl_out, sizeof acl_out), 0);
    fake_reply(acl_in, sizeof acl_in);
    now += 100000;
    ng_bt_advance(&g_bt, now);
    n = phone_read(m, now);
    CHECK_EQ("bt bridge: ACL to the phone", n, 2 + 6);
    CHECK_EQ("bt bridge: ACL type", m[0], 2);
    CHECK_EQ("bt bridge: ACL data", m[7], 0x22);
}

/* A packet that comes while the phone reads a message waits for the next. */
static void test_queue(void)
{
    static const u8 ev1[] = { 4, 0x0E, 4, 1, 0x16, 0x0C, 0 };
    static const u8 ev2[] = { 4, 0x0E, 4, 1, 0x18, 0x0C, 0 };
    static const u8 done[] = { 4, 0x0E, 4, 1, 0x03, 0x0C, 0 };
    static const u8 done2[] = { 4, 0x0E, 4, 1, 0x33, 0x0C, 0 };
    static const u8 done3[] = { 4, 0x0E, 4, 1, 0x13, 0x0C, 0 };
    u8 m[64];
    u64 now = 0;
    unsigned n;
    start(&g_host);
    fake_reply(done, sizeof done);
    fake_reply(done2, sizeof done2);
    fake_reply(done3, sizeof done3);
    release(&now);
    g_bt.links = 1; /* Bluetooth on: the controller is looked at */
    fake_reply(ev1, sizeof ev1);
    now += 100000;
    ng_bt_advance(&g_bt, now);
    n = ng_bt_read(&g_bt, 1, now); /* the phone has its length */
    CHECK_EQ("bt queue: first length", n, 8);
    fake_reply(ev2, sizeof ev2);
    now += 100000;
    ng_bt_advance(&g_bt, now);
    ng_bt_read(&g_bt, 0, now);
    ng_bt_read(&g_bt, 0, now);
    ng_bt_read(&g_bt, 0, now);
    ng_bt_read(&g_bt, 0, now);
    CHECK_EQ("bt queue: second message waiting", g_bt.status & 0x0010u, 0x0010u);
    n = phone_read(m, now);
    CHECK_EQ("bt queue: second message", n, 8);
    CHECK_EQ("bt queue: its opcode", m[5], 0x18);
}

/* With Bluetooth off the host's controller is left alone; scans, links
 * and commands waiting for answers make it active. */
static void test_active(void)
{
    static const u8 done[] = { 4, 0x0E, 4, 1, 0x03, 0x0C, 0 };
    static const u8 done2[] = { 4, 0x0E, 4, 1, 0x33, 0x0C, 0 };
    static const u8 done3[] = { 4, 0x0E, 4, 1, 0x13, 0x0C, 0 };
    static const u8 scan_on[] = { 1, 0x1A, 0x0C, 1, 3 };
    static const u8 scan_off[] = { 1, 0x1A, 0x0C, 1, 0 };
    static const u8 scan_done[] = { 4, 0x0E, 4, 1, 0x1A, 0x0C, 0 };
    static const u8 connect[] = { 1, 0x05, 0x04, 13, 1, 2, 3, 4, 5, 6, 0x18, 0xCC, 1, 0, 0, 0, 1 };
    static const u8 connect_status[] = { 4, 0x0F, 4, 0, 1, 0x05, 0x04 };
    static const u8 conn_done[] = { 4, 0x03, 11, 0, 0x01, 0x00, 1, 2, 3, 4, 5, 6, 1, 0 };
    static const u8 disconn_done[] = { 4, 0x05, 4, 0, 0x01, 0x00, 0x13 };
    u8 m[64];
    u64 now = 0;
    unsigned seen;
    start(&g_host);
    fake_reply(done, sizeof done);
    fake_reply(done2, sizeof done2);
    fake_reply(done3, sizeof done3);
    release(&now);
    CHECK_EQ("bt active: off after reset", ng_bt_active(&g_bt), 0);
    seen = g_fake.n_recv;
    now += 100000000u;
    ng_bt_advance(&g_bt, now);
    CHECK_EQ("bt active: controller left alone while off", g_fake.n_recv, seen);
    CHECK_EQ("bt active: no event due while off", ng_bt_next_event(&g_bt) == ~(u64)0, 1);
    phone_send(scan_on, sizeof scan_on, now);
    CHECK_EQ("bt active: on with scans", ng_bt_active(&g_bt), 1);
    fake_reply(scan_done, sizeof scan_done);
    now += 100000;
    ng_bt_advance(&g_bt, now);
    phone_read(m, now);
    CHECK_EQ("bt active: still on once answered", ng_bt_active(&g_bt), 1);
    phone_send(scan_off, sizeof scan_off, now);
    fake_reply(scan_done, sizeof scan_done);
    now += 100000;
    ng_bt_advance(&g_bt, now);
    phone_read(m, now);
    CHECK_EQ("bt active: off with scans off", ng_bt_active(&g_bt), 0);
    phone_send(connect, sizeof connect, now);
    fake_reply(connect_status, sizeof connect_status);
    now += 100000;
    ng_bt_advance(&g_bt, now);
    phone_read(m, now);
    CHECK_EQ("bt active: on while connecting", ng_bt_active(&g_bt), 1);
    fake_reply(conn_done, sizeof conn_done);
    now += 100000;
    ng_bt_advance(&g_bt, now);
    phone_read(m, now);
    CHECK_EQ("bt active: one link", g_bt.links, 1);
    CHECK_EQ("bt active: on with a link", ng_bt_active(&g_bt), 1);
    fake_reply(disconn_done, sizeof disconn_done);
    now += 100000;
    ng_bt_advance(&g_bt, now);
    phone_read(m, now);
    CHECK_EQ("bt active: off once the link is down", ng_bt_active(&g_bt), 0);
}

/* The module's timers, slot interrupt and image header, under a firmware
 * that only loops. */
static NgBtCpu g_fw;

static void init_fw(void)
{
    static const u8 loop[] = { 0xFE, 0xFF, 0xFF, 0xEA, 0x78, 0x56, 0x34, 0x12 }; /* B . */
    CHECK_EQ("bt module: set up", ng_btcpu_init(&g_fw, loop, sizeof loop), 1);
}

static void test_module(void)
{
    u64 at;
    init_fw();
    CHECK_EQ("bt module: image size", ng_rd32le(g_fw.flash + 0x8008), 8);
    CHECK_EQ("bt module: image checksum", ng_rd32le(g_fw.flash + 0x800C), 0xEAFFFFFEu ^ 0x12345678u);
    ng_btcpu_run(&g_fw, 1000);
    ng_bus_write(&g_fw.bus, 0x607E4u, 100, 2, NULL);
    ng_btcpu_run(&g_fw, 90 * 13);
    CHECK_EQ("bt module: timer left", ng_bus_read(&g_fw.bus, 0x607E6u, 2, NULL), 10);
    CHECK_EQ("bt module: timer not out", ng_bus_read(&g_fw.bus, 0x607EAu, 2, NULL), 0);
    ng_btcpu_run(&g_fw, 20 * 13);
    CHECK_EQ("bt module: timer interrupt", ng_bus_read(&g_fw.bus, 0x607D2u, 2, NULL), 0x80);
    CHECK_EQ("bt module: timer out", ng_bus_read(&g_fw.bus, 0x607EAu, 2, NULL), 4);
    CHECK_EQ("bt module: reading takes it", ng_bus_read(&g_fw.bus, 0x607D2u, 2, NULL), 0);
    {
        static const u8 addr[6] = { 0x00, 0x60, 0x57, 0x12, 0x34, 0x56 };
        const u8 *r = g_fw.flash + NG_BTCPU_EE_BASE + 0x20;
        ng_btcpu_format_eeprom(&g_fw);
        ng_btcpu_set_address(&g_fw, addr);
        CHECK_EQ("bt module: address record", ng_rd32le(r), 7u << 10 | 0x62u); /* 0x162 in 8 bits */
        CHECK_EQ("bt module: address in it", memcmp(r + 4, addr, 6), 0);
        CHECK_EQ("bt module: nothing after it", ng_rd32le(r + 12), 0xFFFFFFFFu);
    }
    /* no slots until the baseband is on; then one every two clock ticks */
    ng_btcpu_run(&g_fw, 13 * 2000);
    CHECK_EQ("bt module: no slots while off", ng_bus_read(&g_fw.bus, 0x607D0u, 2, NULL), 0);
    ng_bus_write(&g_fw.bus, 0x602A0u, 0x19, 2, NULL);
    at = g_fw.slot_at;
    ng_btcpu_run(&g_fw, at - g_fw.cpu.cycles + 13);
    CHECK_EQ("bt module: slot starts", ng_bus_read(&g_fw.bus, 0x607D0u, 2, NULL), 0x400);
    CHECK_EQ("bt module: on an even clock tick", ng_bus_read(&g_fw.bus, 0x60254u, 2, NULL) & 1u, 0);
    CHECK_EQ("bt module: next slot", g_fw.slot_at - at, 2 * 312 * 13);
}

/* The stand-in gives the address it was set, last byte first. */
static void test_address(void)
{
    static const u8 addr[6] = { 0x00, 0x60, 0x57, 0x12, 0x34, 0x56 };
    static const u8 read_addr[] = { 1, 0x09, 0x10, 0 };
    u8 m[64];
    u64 now = 0;
    start(NULL);
    memcpy(g_bt.addr, addr, sizeof addr);
    ng_bt_reset(&g_bt);
    release(&now);
    phone_send(read_addr, sizeof read_addr, now);
    CHECK_EQ("bt address: answer", phone_read(m, now), 14);
    CHECK_EQ("bt address: first byte sent", m[8], 0x56);
    CHECK_EQ("bt address: last byte sent", m[13], 0x00);
    CHECK_EQ("bt address: vendor part", m[12] << 8 | m[11], 0x6057);
}

/* The module's processor runs only while Bluetooth is on. */
static void test_firmware_gate(void)
{
    static const u8 scan_on[] = { 1, 0x1A, 0x0C, 1, 3 };
    u64 now = 1000, ran;
    start(NULL);
    init_fw();
    ng_bt_attach_firmware(&g_bt, &g_fw);
    now += HZ;
    ng_bt_advance(&g_bt, now);
    CHECK_EQ("bt firmware: stands still in reset", g_fw.cpu.cycles, 0);
    CHECK_EQ("bt firmware: no event due", ng_bt_next_event(&g_bt) == ~(u64)0, 1);
    ng_bt_write(&g_bt, 6, 1, now);
    now += HZ / 1000;
    ng_bt_advance(&g_bt, now);
    CHECK_EQ("bt firmware: runs from reset, 13 MHz", (g_fw.cpu.cycles + 50) / 100, 130);
    g_irqs = 0;
    ng_bus_write(&g_fw.bus, 0x6064Cu, 8, 2, NULL); /* it reports its reset done */
    now += HZ / 1000;
    ng_bt_advance(&g_bt, now);
    CHECK_EQ("bt firmware: reset done interrupts", g_irqs, 1);
    CHECK_EQ("bt firmware: reset done status", ng_bt_read(&g_bt, 6, now) & 0x80u, 0x80);
    now += HZ;
    ng_bt_advance(&g_bt, now);
    ran = g_fw.cpu.cycles;
    now += HZ;
    ng_bt_advance(&g_bt, now);
    CHECK_EQ("bt firmware: stands still with Bluetooth off", g_fw.cpu.cycles == ran, 1);
    phone_send(scan_on, sizeof scan_on, now);
    now += HZ;
    ng_bt_advance(&g_bt, now);
    ran = g_fw.cpu.cycles;
    now += HZ / 10;
    ng_bt_advance(&g_bt, now);
    CHECK_EQ("bt firmware: runs with scans on", (g_fw.cpu.cycles - ran + 5000) / 10000, 130);
    ng_bt_attach_firmware(&g_bt, NULL);
}

void test_btmod(void)
{
    test_module();
    test_address();
    test_firmware_gate();
    test_standin();
    test_bridge();
    test_queue();
    test_active();
}

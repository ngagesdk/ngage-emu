/* A real modem's calls and text messages on their way to the phone, with a
 * made-up modem and the simulated cell, whose phone the tests play by its
 * states. No serial port is opened. */
#include "modemnet.h"

#include <stdio.h>
#include <string.h>

void test_modemnet(int *checks, int *failures);

static int *g_checks, *g_failures;

#define CHECK(name, got, want)                                               \
    do {                                                                     \
        unsigned long g_ = (unsigned long)(got), w_ = (unsigned long)(want); \
        (*g_checks)++;                                                       \
        if (g_ != w_) {                                                      \
            (*g_failures)++;                                                 \
            printf("FAIL %s: got %lX, want %lX\n", name, g_, w_);            \
        }                                                                    \
    } while (0)

static struct
{
    const char *call;        /* what AT+CLCC lists; NULL: nothing */
    const char *stat0;       /* and once it is answered */
    const char *cmgr;        /* AT+CMGR's answer */
    const char *cmgs;        /* to a text */
    const char *cpin, *creg; /* its SIM card and network; NULL: ready, there */
    int silent, broken;
    char text[128], in[128], sent[2048], out[1024];
    int in_n, out_n;
} g;

static NgModemNet g_net;
static NgCell g_cell;
static u64 g_now;

static void say(const char *s)
{
    size_t n = strlen(s);
    if ((size_t)g.out_n + n <= sizeof g.out) {
        memcpy(g.out + g.out_n, s, n);
        g.out_n += (int)n;
    }
}

static void answer(const char *cmd)
{
    size_t n = strlen(g.sent);
    snprintf(g.sent + n, sizeof g.sent - n, "%s;", cmd);
    if (g.silent) {
        return;
    }
    if (!strcmp(cmd, "AT+CLCC") && g.call) {
        say("\r\n+CLCC: ");
        say(g.call);
        say("\r\n");
    } else if (!strncmp(cmd, "AT+CMGR=", 8)) {
        say(g.cmgr);
    } else if (!strcmp(cmd, "ATA")) {
        if (!g.call) {
            say("\r\nNO CARRIER\r\n");
            return;
        }
        g.call = g.stat0;
    } else if (!strcmp(cmd, "AT+CPIN?")) {
        if (g.cpin && !g.cpin[0]) {
            say("\r\n+CME ERROR: SIM not inserted\r\n");
            return;
        }
        say("\r\n+CPIN: ");
        say(g.cpin ? g.cpin : "READY");
        say("\r\n");
    } else if (!strcmp(cmd, "AT+CREG?")) {
        say("\r\n+CREG: 0,");
        say(g.creg ? g.creg : "1");
        say("\r\n");
    } else if (!strcmp(cmd, "AT+CSQ")) {
        say("\r\n+CSQ: 20,0\r\n");
    } else if (!strncmp(cmd, "AT+CMGS=", 8)) {
        say("\r\n> ");
        return;
    } else if (!strcmp(cmd, "ATH")) {
        g.call = NULL;
    }
    say("\r\nOK\r\n");
}

static int fake_write(void *ctx, const void *buf, int n)
{
    const char *b = (const char *)buf;
    int i;
    (void)ctx;
    for (i = 0; i < n; i++) {
        if (b[i] == '\r') {
            g.in[g.in_n] = 0;
            g.in_n = 0;
            answer(g.in);
        } else if (b[i] == 0x1A) {
            g.in[g.in_n] = 0;
            g.in_n = 0;
            snprintf(g.text, sizeof g.text, "%s", g.in);
            say(g.cmgs);
        } else if (g.in_n < (int)sizeof g.in - 1) {
            g.in[g.in_n++] = b[i];
        }
    }
    return n;
}

static int fake_read(void *ctx, void *buf, int cap, int timeout_ms)
{
    int n = g.out_n < 7 ? g.out_n : 7;
    (void)ctx;
    (void)timeout_ms;
    if (g.broken) {
        return -1;
    }
    if (n > cap) {
        n = cap;
    }
    memcpy(buf, g.out, (size_t)n);
    g.out_n -= n;
    memmove(g.out, g.out + n, (size_t)g.out_n);
    return n;
}

static void run_on(u32 ms, int on)
{
    u32 i;
    for (i = 0; i < ms; i += 5u) {
        g_now += 5u;
        ng_modemnet_poll(&g_net, &g_cell, on, g_now);
    }
}

static void run(u32 ms) { run_on(ms, 1); }

static u32 count(const char *cmd)
{
    const char *p = g.sent;
    u32 n = 0;
    while ((p = strstr(p, cmd)) != NULL) {
        n++;
        p += strlen(cmd);
    }
    return n;
}

static void begin(void)
{
    NgAtLink link = { NULL, fake_write, fake_read };
    memset(&g, 0, sizeof g);
    memset(&g_cell, 0, sizeof g_cell);
    g_cell.imsi_n = 8; /* the phone is registered */
    g.stat0 = "1,1,0,0,0,\"+15550123\",145,\"\"";
    ng_modemnet_init(&g_net, &link);
    run(500);
    g.sent[0] = 0;
}

static void ring(void)
{
    g.call = "1,1,4,0,0,\"+15550123\",145,\"\"";
    say("\r\nRING\r\n");
    run(200);
}

static void test_call(void)
{
    begin();
    run(20000);
    CHECK("modem: only the signal is asked for", count("AT+CSQ;") >= 2u && strlen(g.sent) == 7u * count("AT+CSQ;") + 9u * count("AT+CREG?;") + 9u * count("AT+CPIN?;"), 1);
    CHECK("modem: and shown", ng_cell_level(&g_cell), -73);

    /* Answered; the caller hangs up. */
    ring();
    CHECK("modem: the phone is called", g_cell.call, NG_CALL_PAGING);
    CHECK("modem: from the caller's number", strcmp(g_cell.call_number, "+15550123"), 0);
    g_cell.call = NG_CALL_SETUP;
    run(1500);
    g_cell.call = NG_CALL_RINGING;
    say("\r\nRING\r\n");
    run(5000);
    CHECK("modem: not answered before the phone", count("ATA;"), 0);
    g_cell.call = NG_CALL_ACTIVE;
    run(5000);
    CHECK("modem: answered once", count("ATA;"), 1);
    CHECK("modem: and not ended", count("ATH;"), 0);
    g.call = NULL;
    say("\r\nNO CARRIER\r\n");
    run(200);
    CHECK("modem: the caller hangs up", g_cell.call, NG_CALL_ENDING);
    CHECK("modem: nothing to end there", count("ATH;"), 0);
    g_cell.call = NG_CALL_NONE;

    /* Answered; the phone hangs up. */
    begin();
    ring();
    g_cell.call = NG_CALL_ACTIVE;
    run(3000);
    g_cell.call = NG_CALL_ENDING;
    run(200);
    CHECK("modem: the phone hangs up", count("ATH;"), 1);
    CHECK("modem: gone", g.call == NULL, 1);
    g_cell.call = NG_CALL_NONE;
    run(3000);
    CHECK("modem: that is all", g_cell.call == NG_CALL_NONE && count("ATH;") == 1u, 1);

    /* Turned down. */
    begin();
    ring();
    g_cell.call = NG_CALL_RINGING;
    run(100);
    g_cell.call = NG_CALL_NONE;
    run(3000);
    CHECK("modem: turned down", count("ATH;") == 1u && count("ATA;") == 0 && g_cell.call == NG_CALL_NONE, 1);

    /* The caller gives up, and the modem says nothing of it. */
    begin();
    ring();
    g_cell.call = NG_CALL_RINGING;
    g.call = NULL;
    run(1500);
    CHECK("modem: the caller gives up", g_cell.call, NG_CALL_ENDING);

    /* The phone comes later: registered, then after a paging without answer. */
    begin();
    g_cell.imsi_n = 0;
    ring();
    CHECK("modem: not registered yet", g_cell.call, NG_CALL_NONE);
    g_cell.imsi_n = 8;
    run(100);
    CHECK("modem: called once it is", g_cell.call, NG_CALL_PAGING);
    g_cell.call = NG_CALL_NONE;
    run(100);
    CHECK("modem: paged once more", g_cell.call == NG_CALL_PAGING && count("ATH;") == 0, 1);

    /* The phone is switched off. */
    begin();
    ring();
    g_cell.call = NG_CALL_ACTIVE;
    run(1000);
    run_on(200, 0);
    CHECK("modem: switched off in a call", count("ATH;"), 1);

    /* No number, a data call, a call of the modem's own. */
    begin();
    g.call = "1,1,4,0,0,\"\",128,\"\"";
    say("\r\nRING\r\n");
    run(200);
    CHECK("modem: no number", g_cell.call == NG_CALL_PAGING && !g_cell.call_number[0], 1);
    begin();
    g.call = "1,1,4,1,0,\"+15550123\",145,\"\"";
    say("\r\nRING\r\n");
    run(3000);
    CHECK("modem: no data calls", g_cell.call, NG_CALL_NONE);
    begin();
    g.call = "1,0,3,0,0,\"+15550123\",145,\"\"";
    say("\r\n+CLCC: 1,0,3,0,0\r\n");
    run(3000);
    CHECK("modem: not its own calls", g_cell.call, NG_CALL_NONE);

    /* An answer that comes too late must not end the call. */
    begin();
    ring();
    g_cell.call = NG_CALL_ACTIVE;
    run(2000);
    g.silent = 1;
    run(6500);
    g.silent = 0;
    say("\r\nOK\r\n");
    run(5000);
    CHECK("modem: a late answer", g_cell.call == NG_CALL_ACTIVE && count("ATH;") == 0, 1);
    g.broken = 1;
    run(100);
    CHECK("modem: pulled out in a call", g_cell.call, NG_CALL_ENDING);
}

static void test_message(void)
{
    /* 3GPP TS 23.040's layout: centre +15550100, from +15550123, "hellohello". */
    static const char pdu[] = "05915155100004089151551032"
                              "0000"
                              "62217251000000"
                              "0AE8329BFD4697D9EC37";
    static char reply[256];
    begin();
    snprintf(reply, sizeof reply, "\r\n+CMGR: 0,\"\",27\r\n%s\r\n", pdu);
    g.cmgr = reply;
    g_cell.imsi_n = 0;
    say("\r\n+CMTI: \"SM\",3\r\n");
    run(200);
    CHECK("modem sms: read", count("AT+CMGR=3;"), 1);
    CHECK("modem sms: waits for the phone", g_cell.sms, NG_SMS_NONE);
    g_cell.imsi_n = 8;
    run(50);
    CHECK("modem sms: on its way", g_cell.sms, NG_SMS_PAGING);
    CHECK("modem sms: its centre", g_cell.sms_centre[0] == 5 && g_cell.sms_centre[1] == 0x91 && g_cell.sms_centre[5] == 0x00, 1);
    CHECK("modem sms: as it came", g_cell.sms_n == strlen(pdu) / 2u - 6u && g_cell.sms_pdu[0] == 0x04 && g_cell.sms_pdu[1] == 0x08 && g_cell.sms_pdu[g_cell.sms_n - 1u] == 0x37, 1);
    g_cell.sms = NG_SMS_FAILED;
    run(50);
    CHECK("modem sms: tried again", g_cell.sms, NG_SMS_PAGING);
    say("\r\n+CMTI: \"SM\",4\r\n");
    run(200);
    CHECK("modem sms: one after the other", count("AT+CMGR=4;"), 0);
    g_cell.sms = NG_SMS_DONE;
    run(200);
    CHECK("modem sms: the next", count("AT+CMGR=4;") == 1u && g_cell.sms == NG_SMS_PAGING, 1);
    g_cell.sms = NG_SMS_DONE;
    run(200);
    CHECK("modem sms: read once each", count("AT+CMGR=") == 2u && g_net.sms_n == 0, 1);
    CHECK("modem sms: none deleted", count("CMGD"), 0);

    /* What is no message. */
    begin();
    g.cmgr = "\r\n+CMGR: 0,\"\",3\r\n00G4\r\n";
    say("\r\n+CMTI: \"SM\",1\r\n");
    run(200);
    CHECK("modem sms: nonsense", g_cell.sms == NG_SMS_NONE && g_net.sms_n == 0, 1);
}

/* The phone calls a number. */
static void dial(const char *number)
{
    begin();
    snprintf(g_cell.call_number, sizeof g_cell.call_number, "%s", number);
    g_cell.call = NG_CALL_SETUP;
    g_cell.tch = 2;
    run(100);
}

static void test_dial(void)
{
    dial("+15550123");
    CHECK("modem dials", count("ATD+15550123;;"), 1);
    run(1500);
    CHECK("modem dials: not listed at once", g_cell.call, NG_CALL_SETUP);
    g.call = "1,0,2,0,0,\"+15550123\",145,\"\"";
    run(3000);
    CHECK("modem dials: nothing rings yet", g_cell.call, NG_CALL_SETUP);
    g.call = "1,0,3,0,0,\"+15550123\",145,\"\"";
    run(1200);
    CHECK("modem dials: rings there", g_cell.call, NG_CALL_RINGING);
    g_cell.dl_n = g_cell.l3_n = g_cell.unacked = 0;
    g.call = "1,0,0,0,0,\"+15550123\",145,\"\"";
    run(1200);
    CHECK("modem dials: answered", g_cell.dl_n == 1u && g_cell.dl[g_cell.dl_head][4] == 0x07, 1);
    g_cell.call = NG_CALL_ACTIVE;
    g_cell.dtmf[0] = '5';
    g_cell.dtmf[1] = '#';
    g_cell.dtmf_n = 2;
    run(3000);
    CHECK("modem dials: keys", strstr(g.sent, "AT+VTS=5;AT+VTS=#;") != NULL && g_cell.dtmf_n == 0, 1);
    CHECK("modem dials: goes on", count("ATH;"), 0);
    g_cell.call = NG_CALL_ENDING;
    run(200);
    CHECK("modem dials: the phone hangs up", count("ATH;") == 1u && count("ATD") == 1u, 1);

    dial("5550123");
    g.call = "1,0,2,0,0,\"5550123\",129,\"\"";
    run(1200);
    g.call = NULL;
    say("\r\nBUSY\r\n");
    g_cell.dl_n = g_cell.l3_n = g_cell.unacked = 0;
    run(100);
    CHECK("modem dials: busy", g_cell.call == NG_CALL_ENDING && g_cell.dl[g_cell.dl_head][7] == 0x91, 1);

    dial("5550123"); /* and the phone gives up */
    g.call = "1,0,2,0,0,\"5550123\",129,\"\"";
    run(1200);
    g_cell.call = NG_CALL_NONE;
    run(200);
    CHECK("modem dials: given up", count("ATH;"), 1);

    dial("5550123"); /* never listed */
    run(6000);
    CHECK("modem dials: no call came of it", g_cell.call == NG_CALL_ENDING && count("ATD") == 1u, 1);

    dial("112");
    run(3000);
    CHECK("modem dials: no emergency calls", g_cell.call == NG_CALL_ENDING && count("ATD") == 0, 1);
    dial("*31#112");
    CHECK("modem dials: nor with a service code", g_cell.call == NG_CALL_ENDING && count("ATD") == 0, 1);
    dial("7112");
    CHECK("modem dials: only those", count("ATD7112;"), 1);
    dial("");
    CHECK("modem dials: nor ENOS's own", g_cell.call == NG_CALL_ENDING && count("ATD") == 0, 1);
    dial("12a4");
    CHECK("modem dials: no strange numbers", g_cell.call == NG_CALL_ENDING && count("ATD") == 0, 1);

    begin();
    g.broken = 1;
    run(100);
    g_cell.call = NG_CALL_SETUP;
    run(100);
    CHECK("modem dials: pulled out", g_cell.call, NG_CALL_ENDING);
}

static void test_state(void)
{
    begin();
    run(25000);
    CHECK("modem state: ready", g_net.sim == 1 && g_net.network == 1, 1);
    CHECK("modem state: then only the network is asked for", count("AT+CPIN?;") == 0 && count("AT+CREG?;") == 2u, 1);
    g.creg = "2";
    run(11000);
    CHECK("modem state: searching", g_net.network, 2);
    g.creg = "3";
    run(11000);
    CHECK("modem state: refused", g_net.network, 3);

    begin();
    g_net.sim = g_net.network = 0; /* as at the start */
    g.cpin = "SIM PIN";
    g.creg = "0";
    run(15000);
    CHECK("modem state: waits for the PIN", g_net.sim == 2 && g_net.network == 4, 1);
    g.cpin = "";
    run(11000);
    CHECK("modem state: no card", g_net.sim, 4);
    g.cpin = g.creg = NULL;
    g.sent[0] = 0;
    run(11000);
    CHECK("modem state: set up for messages again", count("AT+CNMI=2,1;"), 1);
    CHECK("modem state: ready after all", g_net.sim == 1 && g_net.network == 1, 1);
}

static void test_send(void)
{
    static const u8 submit[] = { 0x01, 0x00, 0x07, 0x81, 0x55, 0x05, 0x21, 0xF3, 0x00, 0x00, 0x01, 0x61 };
    begin();
    g.cmgs = "\r\n+CMGS: 12\r\n\r\nOK\r\n";
    memcpy(g_cell.sms_submit, submit, sizeof submit);
    g_cell.sms_out = sizeof submit;
    g_cell.sl.up = 1;
    run(200);
    CHECK("modem sends", count("AT+CMGS=12;"), 1);
    CHECK("modem sends: as the phone made it", strcmp(g.text, "00010007815505"
                                                              "21F300000161"),
          0);
    CHECK("modem sends: reported", g_cell.sms_out == 0 && g_cell.sl.out_len[0] == 5u && g_cell.sl.out[3] == 0x03, 1);

    begin();
    g.cmgs = "\r\n+CMS ERROR: 38\r\n";
    g_cell.sms_out = sizeof submit;
    g_cell.sl.up = 1;
    run(200);
    CHECK("modem sends: refused", g_cell.sl.out_len[0] == 7u && g_cell.sl.out[3] == 0x05 && g_cell.sl.out[6] == 38u, 1);
    run(3000);
    CHECK("modem sends: once", count("AT+CMGS="), 1);
}

void test_modemnet(int *checks, int *failures)
{
    g_checks = checks;
    g_failures = failures;
    test_call();
    test_message();
    test_dial();
    test_state();
    test_send();
}

/* GSM modem tests: the AT command layer against a made-up modem, and
 * which serial ports are looked at. No serial port is opened. */
#include "atcmd.h"
#include "modem.h"

#include <stdio.h>
#include <string.h>

void test_modem(int *checks, int *failures);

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
#define CHECK_STR(name, got, want)                                         \
    do {                                                                   \
        (*g_checks)++;                                                     \
        if (strcmp((got), (want))) {                                       \
            (*g_failures)++;                                               \
            printf("FAIL %s: got \"%s\", want \"%s\"\n", name, got, want); \
        }                                                                  \
    } while (0)

/* A made-up modem: echoes commands while echo is on, answers from a
 * table, and hands its output out a few bytes at a time. */
typedef struct FakeModem
{
    int echo;
    int deaf;                /* "AT"s to ignore (an auto-bauding modem's first) */
    const char *urc;         /* sent before the next answer */
    const char *cgsn;        /* AT+CGSN's answer lines; NULL: ERROR */
    const char *gsn;         /* AT+GSN's; NULL: ERROR */
    int silent;              /* answer nothing at all */
    const char *cops, *cspn; /* NULL: ERROR */
    const char *code;        /* AT+COPS?'s answer after AT+COPS=3,2; NULL: not known */
    int numeric;
    char cmd[64];
    int cmd_n;
    char out[1024];
    int out_n, out_pos;
    char sent[512]; /* every command received, ';'-separated */
} FakeModem;

static void say(FakeModem *f, const char *s)
{
    size_t n = strlen(s);
    if ((size_t)f->out_n + n < sizeof f->out) {
        memcpy(f->out + f->out_n, s, n);
        f->out_n += (int)n;
    }
}

static void answer(FakeModem *f, const char *cmd)
{
    size_t n = strlen(f->sent);
    snprintf(f->sent + n, sizeof f->sent - n, "%s;", cmd);
    if (f->silent) {
        return;
    }
    if (!strcmp(cmd, "AT") && f->deaf > 0) {
        f->deaf--;
        return;
    }
    if (f->echo) {
        say(f, cmd);
        say(f, "\r");
    }
    if (f->urc) {
        say(f, f->urc);
        f->urc = NULL;
    }
    if (!strcmp(cmd, "AT")) {
        say(f, "\r\nOK\r\n");
    } else if (!strcmp(cmd, "ATE0")) {
        f->echo = 0;
        say(f, "\r\nOK\r\n");
    } else if (!strcmp(cmd, "AT+CGMI")) {
        say(f, "\r\nSIMCOM_Ltd\r\n\r\nOK\r\n");
    } else if (!strcmp(cmd, "AT+CGMM")) {
        say(f, "\r\nSIMCOM_SIM800C\r\n\r\nOK\r\n");
    } else if (!strcmp(cmd, "AT+CGMR")) {
        say(f, "\r\nRevision:1418B04SIM800C24\r\n\r\nOK\r\n");
    } else if (!strcmp(cmd, "AT+CGSN") || !strcmp(cmd, "AT+GSN")) {
        const char *a = !strcmp(cmd, "AT+CGSN") ? f->cgsn : f->gsn;
        if (a) {
            say(f, "\r\n");
            say(f, a);
            say(f, "\r\n\r\nOK\r\n");
        } else {
            say(f, "\r\nERROR\r\n");
        }
    } else if (!strncmp(cmd, "AT+COPS=3,", 10) && f->code) {
        f->numeric = cmd[10] == '2';
        say(f, "\r\nOK\r\n");
    } else if ((!strcmp(cmd, "AT+COPS?") && f->cops) || (!strcmp(cmd, "AT+CSPN?") && f->cspn)) {
        say(f, cmd[4] != 'O' ? f->cspn : f->numeric ? f->code
                                                    : f->cops);
        say(f, "\r\n\r\nOK\r\n");
    } else {
        say(f, "\r\n+CME ERROR: 3\r\n");
    }
}

static int fake_write(void *ctx, const void *buf, int n)
{
    FakeModem *f = (FakeModem *)ctx;
    const char *b = (const char *)buf;
    int i;
    for (i = 0; i < n; i++) {
        if (b[i] == '\r') {
            f->cmd[f->cmd_n] = 0;
            f->cmd_n = 0;
            answer(f, f->cmd);
        } else if (f->cmd_n < (int)sizeof f->cmd - 1) {
            f->cmd[f->cmd_n++] = b[i];
        }
    }
    return n;
}

static int fake_read(void *ctx, void *buf, int cap, int timeout_ms)
{
    FakeModem *f = (FakeModem *)ctx;
    int n = f->out_n - f->out_pos;
    (void)timeout_ms;
    if (n > 5) {
        n = 5;
    }
    if (n > cap) {
        n = cap;
    }
    memcpy(buf, f->out + f->out_pos, (size_t)n);
    f->out_pos += n;
    if (f->out_pos == f->out_n) {
        f->out_pos = f->out_n = 0;
    }
    return n;
}

static NgAtLink fake_link(FakeModem *f)
{
    NgAtLink l;
    l.ctx = f;
    l.write = fake_write;
    l.read = fake_read;
    return l;
}

static void test_commands(void)
{
    FakeModem f;
    NgAtLink l = fake_link(&f);
    char text[128];

    memset(&f, 0, sizeof f);
    f.echo = 1;
    CHECK("at ok with echo", ng_at_command(&l, "AT", text, (int)sizeof text, 100), NG_AT_OK);
    CHECK_STR("at no text", text, "");
    CHECK("cgmm ok", ng_at_command(&l, "AT+CGMM", text, (int)sizeof text, 100), NG_AT_OK);
    CHECK_STR("cgmm text, echo left out", text, "SIMCOM_SIM800C");
    CHECK("unknown is an error", ng_at_command(&l, "AT+FOO", text, (int)sizeof text, 100), NG_AT_ERROR);
    CHECK_STR("error line", text, "+CME ERROR: 3");

    /* An unsolicited result code among the answer's lines. */
    f.urc = "\r\nCall Ready\r\n";
    CHECK("urc ok", ng_at_command(&l, "AT+CGMI", text, (int)sizeof text, 100), NG_AT_OK);
    CHECK_STR("urc kept as a line", text, "Call Ready\nSIMCOM_Ltd");

    /* Output waiting before the command is dropped. */
    say(&f, "\r\nRDY\r\n");
    CHECK("drained ok", ng_at_command(&l, "AT+CGMI", text, (int)sizeof text, 100), NG_AT_OK);
    CHECK_STR("drained", text, "SIMCOM_Ltd");

    f.silent = 1;
    CHECK("silent times out", ng_at_command(&l, "AT", text, (int)sizeof text, 100), NG_AT_TIMEOUT);
    CHECK("silent no sync", ng_at_sync(&l, 3, 100), 0);

    memset(&f, 0, sizeof f);
    f.deaf = 2;
    CHECK("sync after two lost", ng_at_sync(&l, 3, 100), 1);
    f.deaf = 3;
    CHECK("sync gives up", ng_at_sync(&l, 3, 100), 0);
}

/* A device that never stops sending is given up on. */
static int babble_read(void *ctx, void *buf, int cap, int timeout_ms)
{
    int *calls = (int *)ctx;
    (void)timeout_ms;
    if (++*calls > 100000) {
        return -1;
    }
    memset(buf, 'x', (size_t)cap);
    return cap;
}

static int babble_write(void *ctx, const void *buf, int n)
{
    (void)ctx;
    (void)buf;
    return n;
}

static void test_babble(void)
{
    int calls = 0;
    NgAtLink l;
    l.ctx = &calls;
    l.write = babble_write;
    l.read = babble_read;
    CHECK("at endless answer", ng_at_command(&l, "AT", NULL, 0, 10), NG_AT_TIMEOUT);
}

static void test_imei_parse(void)
{
    char imei[NG_IMEI_DIGITS + 1];
    CHECK("plain", ng_at_parse_imei("490154203237518", imei), 1);
    CHECK_STR("plain imei", imei, "490154203237518");
    CHECK("prefixed", ng_at_parse_imei("+CGSN: \"490154203237518\"", imei), 1);
    CHECK("gsn prefix", ng_at_parse_imei("+GSN: 490154203237518", imei), 1);
    CHECK("after a urc", ng_at_parse_imei("Call Ready\n490154203237518", imei), 1);
    CHECK("bad check digit", ng_at_parse_imei("490154203237519", imei), 0);
    CHECK("14 digits", ng_at_parse_imei("49015420323751", imei), 0);
    CHECK("16 digits", ng_at_parse_imei("4901542032375180", imei), 0);
    CHECK("letters", ng_at_parse_imei("49015420323751A", imei), 0);
    CHECK("empty", ng_at_parse_imei("", imei), 0);
}

static void test_identify(void)
{
    FakeModem f;
    NgAtLink l = fake_link(&f);
    NgModemInfo info;
    char err[160];

    /* A SIM800C as it comes: echo on. */
    memset(&f, 0, sizeof f);
    f.echo = 1;
    f.cgsn = "869012041234563";
    CHECK("sim800 sync", ng_at_sync(&l, 3, 100), 1);
    CHECK("sim800 identify", ng_at_identify(&l, &info, err, (int)sizeof err), 1);
    CHECK_STR("sim800 maker", info.manufacturer, "SIMCOM_Ltd");
    CHECK_STR("sim800 model", info.model, "SIMCOM_SIM800C");
    CHECK_STR("sim800 revision", info.revision, "1418B04SIM800C24");
    CHECK_STR("sim800 imei", info.imei, "869012041234563");
    CHECK("echo turned off", f.echo, 0);

    /* No +CGSN: +GSN instead. */
    memset(&f, 0, sizeof f);
    f.gsn = "+GSN: 869012041234563";
    CHECK("gsn identify", ng_at_identify(&l, &info, err, (int)sizeof err), 1);
    CHECK_STR("gsn imei", info.imei, "869012041234563");
    CHECK("gsn tried after cgsn", strstr(f.sent, "AT+CGSN;AT+GSN;") != NULL, 1);

    /* Neither. */
    memset(&f, 0, sizeof f);
    CHECK("no imei", ng_at_identify(&l, &info, err, (int)sizeof err), 0);
    CHECK("no imei reason", strstr(err, "does not give its IMEI") != NULL, 1);

    /* A broken IMEI. */
    memset(&f, 0, sizeof f);
    f.cgsn = "869012041234560";
    f.gsn = "869012041234560";
    CHECK("bad imei", ng_at_identify(&l, &info, err, (int)sizeof err), 0);
    CHECK("bad imei reason", strstr(err, "no valid IMEI") != NULL, 1);
}

static void test_names(void)
{
    FakeModem f;
    NgAtLink l = fake_link(&f);
    NgModemInfo info;
    memset(&f, 0, sizeof f);
    ng_at_names(&l, &info);
    CHECK("names: none", info.network[0] || info.provider[0], 0);
    f.cops = "\r\n+COPS: 0";
    f.cspn = "\r\n+CSPN: \"Prepaid\",0";
    ng_at_names(&l, &info);
    CHECK_STR("names: no network", info.network, "");
    CHECK_STR("names: provider", info.provider, "Prepaid");
    f.urc = "\r\nCall Ready\r\n";
    f.cops = "\r\n+COPS: 0,0,\"E-Plus\"";
    ng_at_names(&l, &info);
    CHECK_STR("names: network", info.network, "E-Plus");
    CHECK_STR("names: no code", info.code, "");
    f.code = "\r\n+COPS: 0,2,\"26203\"";
    ng_at_names(&l, &info);
    CHECK_STR("names: code", info.code, "26203");
    CHECK_STR("names: network again", info.network, "E-Plus");
    CHECK("names: as it was", f.numeric, 0);
    f.code = NULL;
    f.cops = "\r\n+COPS: 0,0,\"  A_very@long name of one \"";
    ng_at_names(&l, &info);
    CHECK_STR("names: cut", info.network, "Averylong name o");
}

static char traced[1024];

static void keep_trace(void *ctx, int sent, const char *line)
{
    size_t n = strlen(traced);
    (void)ctx;
    snprintf(traced + n, sizeof traced - n, "%c%s;", sent ? '>' : '<', line);
}

static const char *console(NgAtConsole *c, const char *line)
{
    int i;
    traced[0] = 0;
    CHECK(line ? line : "console poll", line ? ng_at_console_send(c, line) : 1, 1);
    for (i = 0; i < 40; i++) {
        ng_at_console_poll(c, 0);
    }
    return traced;
}

static void test_console(void)
{
    static const char *const harmless[] = { "AT", "at+csq", "ATI", "ATE0", "AT+CPIN?", "AT+COPS=?", "AT+CREG=2", "AT+CMEE=2", " AT+CSQ" };
    static const char *const asked[] = { "ATD123;", "AT+CMGS=\"1\"", "AT+CPIN=\"1234\"", "ATZ", "AT&F", "AT&W", "AT+CFUN=0", "AT+CSQ;D112;",
                                         "AT+COPS=0", "AT+CREG?;+CPIN=1", "ATH", "A/", "", "hello^Z", "AT+?", "AT+CLCK=\"SC\",1,\"1\"", "AT+CMGD=1" };
    FakeModem f;
    NgAtLink l = fake_link(&f);
    NgAtConsole c;
    size_t i;
    for (i = 0; i < sizeof harmless / sizeof harmless[0]; i++) {
        CHECK(harmless[i], ng_at_harmless(harmless[i]), 1);
    }
    for (i = 0; i < sizeof asked / sizeof asked[0]; i++) {
        CHECK(asked[i], ng_at_harmless(asked[i]), 0);
    }

    memset(&f, 0, sizeof f);
    f.echo = 1;
    ng_at_set_trace(keep_trace, NULL);
    ng_at_console_init(&c, &l);
    CHECK_STR("console: echo left out", console(&c, "AT+CGMM"), ">AT+CGMM;<SIMCOM_SIM800C;<OK;");
    CHECK_STR("console: an error", console(&c, "AT+FOO"), ">AT+FOO;<+CME ERROR: 3;");
    say(&f, "\r\nRING\r\n");
    CHECK_STR("console: unasked", console(&c, NULL), "<RING;");
    say(&f, "\r\n> ");
    CHECK_STR("console: a prompt has no end of line", console(&c, NULL), "<> ;");
    console(&c, "hello^Z");
    CHECK("console: ^Z ends a text, no CR", f.cmd_n == 6 && !memcmp(f.cmd, "hello\x1A", 6), 1);
    f.cmd_n = 0;

    /* what is sent on its own shows too */
    traced[0] = 0;
    ng_at_command(&l, "AT", NULL, 0, 100);
    CHECK_STR("console: traced", traced, ">AT;<OK;");
    ng_at_set_trace(NULL, NULL);
}

static void test_candidates(void)
{
    NgSerialPort p;
    memset(&p, 0, sizeof p);
    CHECK("not usb", ng_modem_candidate(&p), 0);
    p.usb = 1;
    p.vid = 0x1A86;
    p.pid = 0x7523;
    CHECK("ch340", ng_modem_candidate(&p), 1);
    p.vid = 0x1E0E;
    CHECK("simcom", ng_modem_candidate(&p), 1);
    p.vid = 0x2341;
    CHECK("arduino", ng_modem_candidate(&p), 0);
    p.vid = 0;
    CHECK("usb, vendor unknown", ng_modem_candidate(&p), 1);
}

void test_modem(int *checks, int *failures)
{
    g_checks = checks;
    g_failures = failures;
    test_commands();
    test_babble();
    test_imei_parse();
    test_identify();
    test_names();
    test_console();
    test_candidates();
}

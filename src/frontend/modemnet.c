/* ngage-emu: a real GSM modem's calls and text messages (see modemnet.h).
 *
 * The commands are those of 3GPP TS 27.007 and 27.005, as SIMCom's SIM800
 * Series AT Command Manual V1.12 has them. AT+CLCC, the list of calls, is
 * asked for when the modem says something that may be about a call, and once a
 * second while there is one: it has the number, and it shows that a caller
 * has given up whatever the modem says then. */
#include "modemnet.h"

#include "log.h"
#include "serial.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
    CMD_NONE,
    CMD_START,
    CMD_LIST,
    CMD_ANSWER,
    CMD_HANG_UP,
    CMD_READ,
    CMD_DIAL,
    CMD_SEND,
    CMD_KEY,
    CMD_SIGNAL,
    CMD_SIM,
    CMD_NETWORK
};

enum
{
    CALL_NONE,
    CALL_RINGS,    /* at the modem; the phone gets it as soon as it can */
    CALL_DIALS,    /* the phone calls a number */
    CALL_ANSWERED, /* by either */
    CALL_OVER      /* for the phone, but the modem may still have it */
};

#define READ_MS    10u    /* between looks at the port */
#define LIST_MS    1000u  /* between lists of calls */
#define ANSWER_MS  5000u  /* how long an answer may take, */
#define CALL_MS    25000u /* and for ATA and ATH, 20 s at most */
#define SEND_MS    60000u /* and for a message */
#define SIGNAL_MS  10000u /* between looks at the signal */
#define QUIET_MS   2000u  /* silence after an answer that did not come */
#define SMS_TRIES  10     /* pagings of some 10 s each */
#define STATE_ON   0      /* AT+CLCC's states: answered */
#define STATE_FAR  3      /* rings at the number called */
#define STATE_IN   4      /* rings here */
#define STATE_WAIT 5      /* rings during another call */
#define LIST_MISS  3      /* lists that may not have a call just dialled yet */

/* Reasons, 24.008 10.5.4.11; the last two are 24.011's as well. */
#define CAUSE_BUSY    17u
#define CAUSE_SILENT  19u /* rang, no answer */
#define CAUSE_ENDED   31u /* normal, unspecified */
#define CAUSE_NETWORK 38u /* out of order */
#define CAUSE_SERVICE 63u /* not available */

static int starts_with(const char *s, const char *prefix) { return !strncmp(s, prefix, strlen(prefix)); }

static void fail(NgModemNet *n)
{
    n->failed = 1;
    ng_log(NG_LOG_WARN, "GSM modem: the serial port failed; its calls no longer come to the phone");
}

static void send(NgModemNet *n, int cmd, const char *text, u32 ms, u64 now)
{
    char out[40];
    int len = snprintf(out, sizeof out, "%s\r", text);
    n->cmd = cmd;
    n->cmd_until = now + ms;
    if (n->link.write(n->link.ctx, out, len) != len) {
        fail(n);
    }
}

/* A number as the cell takes it; none if it is not one. */
static void take_number(char out[NG_CELL_DIGITS + 2u], const char *s, size_t len)
{
    size_t plus = len && s[0] == '+';
    out[0] = 0;
    if (len - plus <= NG_CELL_DIGITS && strspn(s + plus, "0123456789*#") >= len - plus) {
        memcpy(out, s, len);
        out[len] = 0;
    }
}

/* +CLCC: id,direction,state,mode,multiparty[,"number",type...]: a voice
 * call of the kind that is on, or to the modem. State 6 is a call that is being ended. */
static void list_line(NgModemNet *n, const char *s)
{
    long v[5]; /* id to multiparty */
    const char *q = s;
    char *end;
    int i;
    for (i = 0; i < 5; i++, q = end + 1) {
        v[i] = strtol(q, &end, 10);
        if (end == q || (*end != ',' && i < 4)) {
            return;
        }
    }
    if (v[1] != (n->out ? 0 : 1) || v[3] != 0 || v[2] < 0 || v[2] > STATE_WAIT || n->seen) {
        return;
    }
    n->seen = 1;
    n->seen_state = (int)v[2];
    n->seen_number[0] = 0;
    q = strchr(s, '"');
    if (q) {
        take_number(n->seen_number, q + 1, strcspn(q + 1, "\""));
    }
}

/* A message: the centre's address with its length, then the SMS-DELIVER. */
static int message_line(NgModemNet *n, const char *s)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t len = strlen(s), i;
    if (len < 4u || len % 2u || len / 2u > sizeof n->pdu || strspn(s, "0123456789ABCDEFabcdef") != len) {
        return 0;
    }
    for (i = 0; i < len; i++) {
        char ch = s[i] >= 'a' ? (char)(s[i] - 32) : s[i];
        u8 v = (u8)(strchr(hex, ch) - hex);
        n->pdu[i / 2u] = (u8)(i & 1u ? n->pdu[i / 2u] | v : v << 4);
    }
    if (n->pdu[0] >= NG_CELL_CENTRE || 1u + n->pdu[0] >= len / 2u) {
        return 0;
    }
    n->pdu_n = (u32)(len / 2u);
    return 1;
}

static void sms_drop(NgModemNet *n)
{
    n->pdu_n = 0;
    n->sms_sent = n->sms_tries = 0;
    n->sms_n--;
    memmove(n->sms, n->sms + 1, sizeof n->sms - sizeof n->sms[0]);
}

/* A list of calls while the phone calls a number. */
static void dialled(NgModemNet *n, NgCell *c)
{
    if (n->seen) {
        n->misses = LIST_MISS;
        if (n->seen_state == STATE_FAR) {
            ng_cell_alert(c);
        } else if (n->seen_state == STATE_ON && ng_cell_connect(c)) {
            ng_log(NG_LOG_INFO, "GSM modem: the call was answered");
            n->call = CALL_ANSWERED;
        }
    } else if (n->misses < LIST_MISS) {
        n->misses++;
    } else {
        ng_log(NG_LOG_INFO, "GSM modem: the call was not answered");
        ng_cell_end(c, n->cause ? n->cause : CAUSE_ENDED);
        n->call = CALL_NONE;
        n->out = 0;
    }
}

/* Without a SIM card that is ready and a network, no call comes and none goes
 * out, and the modem says nothing by itself. Each is logged when it changes. */
static void sim_state(NgModemNet *n)
{
    const int state = !strcmp(n->sim_state, "READY") ? 1 : !strcmp(n->sim_state, "SIM PIN") ? 2
                                                       : n->sim_state[0]                    ? 3
                                                                                            : 4;
    if (state == n->sim) {
        return;
    }
    if (n->sim && state == 1) {
        n->step = 0; /* without its card it refused the settings */
    }
    n->sim = state;
    if (state == 2) {
        ng_log(NG_LOG_WARN, "GSM modem: its SIM card waits for its PIN, so there are no calls; enter it with AT+CPIN= in "
                            "\"ngage-emu modem console\", or take the PIN off the card in a phone");
    } else if (state == 3) {
        ng_log(NG_LOG_WARN, "GSM modem: its SIM card is not ready, so there are no calls: %s", n->sim_state);
    } else if (state == 4) {
        ng_log(NG_LOG_WARN, "GSM modem: it finds no SIM card, so there are no calls");
    }
}

static void network_state(NgModemNet *n)
{
    const int state = n->registered == 1 || n->registered == 5 ? 1 : n->registered == 2 ? 2
                                                                 : n->registered == 3   ? 3
                                                                                        : 4;
    if (state == n->network) {
        return;
    }
    n->network = state;
    if (state == 1) {
        ng_log(NG_LOG_INFO, "GSM modem: it is on the network; calls can come");
    } else {
        ng_log(NG_LOG_WARN, "GSM modem: it is not on a network, so there are no calls: %s",
               state == 2   ? "it is searching"
               : state == 3 ? "the network refuses its SIM card"
                            : "it is not searching either");
    }
}

/* The command's answer is whole. */
static void finished(NgModemNet *n, NgCell *c, int ok)
{
    int cmd = n->cmd;
    n->cmd = CMD_NONE;
    n->late = 0;
    if (cmd == CMD_DIAL) {
        n->list_now = 1;
        if (!ok) {
            n->misses = LIST_MISS;
        }
    } else if (cmd == CMD_SEND) {
        if (c->sms_out) {
            ng_log(ok ? NG_LOG_INFO : NG_LOG_WARN, "GSM modem: a text message from the phone was %s", ok ? "sent" : "refused");
        }
        ng_cell_sms_sent(c, ok ? 0 : n->cause ? n->cause
                                              : CAUSE_NETWORK);
    } else if (cmd == CMD_START) {
        if (!ok) {
            ng_log(NG_LOG_WARN, "GSM modem: it refuses a setting, so text messages may not come to the phone");
        }
    } else if (cmd == CMD_LIST && ok) {
        if (n->call == CALL_DIALS) {
            dialled(n, c);
        } else if (!n->seen) {
            if (n->call == CALL_RINGS || n->call == CALL_ANSWERED) {
                ng_log(NG_LOG_INFO, "GSM modem: the other side has hung up");
                if (n->offered) {
                    ng_cell_hang_up(c);
                }
            }
            n->call = CALL_NONE;
            n->out = 0;
        } else if (n->call == CALL_NONE && n->seen_state == STATE_IN) {
            ng_log(NG_LOG_INFO, "GSM modem: a call");
            n->call = CALL_RINGS;
            n->offered = n->reached = 0;
            memcpy(n->number, n->seen_number, sizeof n->number);
        } else if (n->call == CALL_OVER && n->seen_state != STATE_WAIT) {
            n->hang_up = 1; /* it still has it */
        }
    } else if (cmd == CMD_SIM) {
        sim_state(n);
    } else if (cmd == CMD_NETWORK && n->registered >= 0) {
        network_state(n);
    } else if (cmd == CMD_ANSWER || cmd == CMD_HANG_UP) {
        n->list_now = 1;
    } else if (cmd == CMD_READ && (!ok || !n->pdu_n)) {
        ng_log(NG_LOG_WARN, "GSM modem: a text message cannot be read; it stays on the modem's SIM card");
        sms_drop(n);
    }
}

static void line(NgModemNet *n, NgCell *c, const char *s)
{
    const char *p;
    if (n->pdu_next && message_line(n, s)) {
        n->pdu_next = 0;
    } else if (!strcmp(s, "OK") || !strcmp(s, "ERROR") || starts_with(s, "+CME ERROR") || starts_with(s, "+CMS ERROR")) {
        n->pdu_next = 0;
        if (n->cmd == CMD_SEND) {
            int cause = s[0] == '+' ? atoi(s + 11) : 0;
            n->cause = (u8)(cause > 0 && cause < 128 ? cause : 0);
        }
        if (n->cmd) {
            finished(n, c, s[0] == 'O');
        }
    } else if (!strcmp(s, "NO CARRIER") || !strcmp(s, "BUSY") || !strcmp(s, "NO ANSWER") || !strcmp(s, "NO DIALTONE")) {
        n->list_now = 1;
        n->misses = LIST_MISS;
        n->cause = !strcmp(s, "BUSY") ? CAUSE_BUSY : !strcmp(s, "NO ANSWER") ? CAUSE_SILENT
                                                 : !strcmp(s, "NO DIALTONE") ? CAUSE_NETWORK
                                                                             : 0;
        if (n->cmd == CMD_ANSWER || n->cmd == CMD_DIAL) {
            finished(n, c, 0);
        }
    } else if (!strcmp(s, "RING") || starts_with(s, "+CRING:")) {
        n->list_now = 1;
    } else if (starts_with(s, "+CLCC:")) {
        if (n->cmd == CMD_LIST) {
            list_line(n, s + 6);
        } else {
            n->list_now = 1; /* unasked, with AT+CLCC=1 */
        }
    } else if (starts_with(s, "+CPIN: ")) {
        snprintf(n->sim_state, sizeof n->sim_state, "%s", s + 7);
    } else if (starts_with(s, "+CREG:") && n->cmd == CMD_NETWORK) { /* n,state */
        p = strchr(s, ',');
        n->registered = p ? atoi(p + 1) : -1;
    } else if (starts_with(s, "+CSQ:")) { /* 0 to 31: -113 to -51 dBm */
        int v = atoi(s + 5);
        if (v >= 0 && v <= 31 && v != n->signal) {
            int dbm = -113 + 2 * v;
            n->signal = v;
            c->level = (s8)(dbm < NG_CELL_LEVEL_MIN ? NG_CELL_LEVEL_MIN : dbm);
        }
    } else if (starts_with(s, "+CMGR:")) {
        n->pdu_next = n->cmd == CMD_READ;
    } else if (starts_with(s, "+CMTI:")) { /* "SM",place */
        p = strchr(s, ',');
        if (p && n->sms_n < NG_MODEMNET_SMS) {
            n->sms[n->sms_n++] = atoi(p + 1);
        } else {
            ng_log(NG_LOG_WARN, "GSM modem: too many text messages at once; one stays on the modem's SIM card only");
        }
    }
}

/* The message itself, as the phone made it, once the modem asks for it: 00,
 * the SIM card's own centre, then the SMS-SUBMIT. */
static void send_text(NgModemNet *n, const NgCell *c)
{
    static const char hex[] = "0123456789ABCDEF";
    char out[2 * NG_SMS_TPDU + 3];
    int len = 0, i;
    out[len++] = '0';
    out[len++] = '0';
    for (i = 0; i < c->sms_out; i++) {
        out[len++] = hex[c->sms_submit[i] >> 4];
        out[len++] = hex[c->sms_submit[i] & 15u];
    }
    out[len++] = c->sms_out ? 0x1A : 0x1B; /* the phone no longer waits: give it up */
    n->prompted = 1;
    if (n->link.write(n->link.ctx, out, len) != len) {
        fail(n);
    }
}

static void receive(NgModemNet *n, NgCell *c, u64 now)
{
    char buf[256];
    int got, i, k;
    for (k = 0; k < 8; k++) { /* no more in one go: the phone has to run */
        got = n->link.read(n->link.ctx, buf, (int)sizeof buf, 0);
        if (got < 0) {
            fail(n);
        }
        if (got <= 0) {
            return;
        }
        if (now < n->quiet_until) { /* a late answer is nobody's */
            n->quiet_until = now + QUIET_MS;
            n->list_now = 1;
            n->len = 0;
            continue;
        }
        for (i = 0; i < got; i++) {
            if (buf[i] == '\r' || buf[i] == '\n') {
                n->line[n->len] = 0;
                if (n->len) {
                    n->len = 0;
                    line(n, c, n->line);
                }
            } else if (n->len + 1 < (int)sizeof n->line) {
                n->line[n->len++] = buf[i];
            }
            if (n->len == 1 && n->line[0] == '>' && n->cmd == CMD_SEND && !n->prompted) {
                n->len = 0;
                send_text(n, c);
            }
        }
    }
}

/* Emergency numbers never go out: ENOS knows some of them itself and has a
 * message of its own for them, without the number. A service code before the
 * number, as *31#, or a + does not make it another one. */
static int emergency(const char *s)
{
    static const char *const numbers[] = { "", "000", "08", "110", "111", "112", "113", "115", "117", "118", "119",
                                           "120", "122", "911", "995", "997", "998", "999" };
    const char *hash = strrchr(s, '#');
    size_t i;
    if (hash && hash[1]) {
        s = hash + 1;
    }
    s += *s == '+';
    for (i = 0; i < sizeof numbers / sizeof numbers[0]; i++) {
        if (!strcmp(s, numbers[i])) {
            return 1;
        }
    }
    return 0;
}

/* What the phone makes of the call. */
static void call_step(NgModemNet *n, NgCell *c, int on)
{
    const int gone = !on || c->call == NG_CALL_NONE || c->call == NG_CALL_ENDING;
    if (n->call == CALL_NONE && on && c->call == NG_CALL_SETUP && !c->call_in) {
        if (emergency(c->call_number)) {
            ng_log(NG_LOG_WARN, "GSM modem: an emergency call is not passed on");
            ng_cell_end(c, CAUSE_SERVICE);
        } else if (strspn(c->call_number + (c->call_number[0] == '+'), "0123456789*#") !=
                   strlen(c->call_number + (c->call_number[0] == '+'))) {
            ng_cell_end(c, CAUSE_SERVICE);
        } else {
            memcpy(n->number, c->call_number, sizeof n->number);
            n->call = CALL_DIALS;
            n->out = n->dial = n->offered = 1;
            n->misses = n->cause = 0;
        }
    } else if (n->call == CALL_RINGS && c->call == NG_CALL_SETUP && !c->call_in) {
        ng_cell_end(c, CAUSE_BUSY); /* someone else calls: the line is taken */
    } else if (n->call == CALL_DIALS) {
        if (gone && n->dial) {
            n->call = CALL_NONE;
            n->out = n->dial = 0;
        } else if (gone) {
            n->call = CALL_OVER;
            n->hang_up = 1;
        }
    } else if (n->call == CALL_RINGS && !n->offered) {
        if (on && ng_cell_call(c, n->number)) { /* or later: not registered yet, or in another call */
            n->offered = 1;
        }
    } else if (n->call == CALL_RINGS && on) {
        if (c->call == NG_CALL_ACTIVE) {
            n->call = CALL_ANSWERED;
            n->answer = 1;
        } else if (c->call == NG_CALL_SETUP || c->call == NG_CALL_RINGING) {
            n->reached = 1;
        } else if (c->call == NG_CALL_ENDING || (c->call == NG_CALL_NONE && n->reached)) {
            n->call = CALL_OVER; /* turned down */
            n->hang_up = 1;
        } else if (c->call == NG_CALL_NONE) {
            n->offered = 0; /* it did not answer the paging: once more */
        }
    } else if (n->call == CALL_RINGS) {
        n->offered = n->reached = 0; /* switched off while it rang */
    } else if (n->call == CALL_ANSWERED && gone) {
        n->call = CALL_OVER;
        n->hang_up = 1;
    }
}

static void sms_step(NgModemNet *n, NgCell *c, int on)
{
    if (!n->pdu_n || n->cmd == CMD_READ) {
        return;
    }
    if (!n->sms_sent) {
        const u32 at = 1u + n->pdu[0];
        if (n->pdu[at] & 3u) { /* a report, not a message */
            sms_drop(n);
        } else if (on && ng_cell_sms_pdu(c, n->pdu[0] ? n->pdu : NULL, n->pdu + at, n->pdu_n - at)) {
            n->sms_sent = 1;
        }
    } else if (c->sms == NG_SMS_DONE) {
        ng_log(NG_LOG_INFO, "GSM modem: the phone has got a text message");
        sms_drop(n);
    } else if (c->sms == NG_SMS_NONE) {
        n->sms_sent = 0; /* the phone was started again */
    } else if (c->sms == NG_SMS_FAILED) {
        n->sms_sent = 0;
        if (++n->sms_tries == SMS_TRIES) {
            ng_log(NG_LOG_WARN, "GSM modem: the phone does not take a text message; it stays on the modem's SIM card");
            sms_drop(n);
        }
    }
}

static void next_command(NgModemNet *n, NgCell *c, u64 now)
{
    /* No echo, messages as octets, and word of each new one. */
    static const char *const start[] = { "ATE0", "AT+CMGF=0", "AT+CNMI=2,1" };
    char text[NG_CELL_DIGITS + 8u];
    if (n->step < (int)(sizeof start / sizeof start[0])) {
        send(n, CMD_START, start[n->step++], ANSWER_MS, now);
    } else if (n->hang_up) {
        n->hang_up = n->answer = 0;
        send(n, CMD_HANG_UP, "ATH", CALL_MS, now);
    } else if (n->answer) {
        n->answer = 0;
        send(n, CMD_ANSWER, "ATA", CALL_MS, now);
    } else if (n->dial) {
        n->dial = 0;
        ng_log(NG_LOG_INFO, "GSM modem: the phone calls a number");
        snprintf(text, sizeof text, "ATD%s;", n->number);
        n->list_at = now;
        send(n, CMD_DIAL, text, CALL_MS, now);
    } else if (c->dtmf_n) {
        snprintf(text, sizeof text, "AT+VTS=%c", c->dtmf[0]);
        memmove(c->dtmf, c->dtmf + 1, --c->dtmf_n);
        if (n->call == CALL_ANSWERED && strchr("0123456789*#ABCD", text[7])) {
            send(n, CMD_KEY, text, ANSWER_MS, now);
        }
    } else if (n->list_now || (n->call && now - n->list_at >= LIST_MS)) {
        n->list_now = n->seen = 0;
        n->list_at = now;
        send(n, CMD_LIST, "AT+CLCC", ANSWER_MS, now);
    } else if (c->sms_out) {
        snprintf(text, sizeof text, "AT+CMGS=%u", (unsigned)c->sms_out);
        n->prompted = 0;
        send(n, CMD_SEND, text, SEND_MS, now);
    } else if (now - n->signal_at >= SIGNAL_MS || !n->signal_at) {
        n->signal_at = now;
        n->look = n->sim == 1 && n->network == 1 ? 2 : 1;
        send(n, CMD_SIGNAL, "AT+CSQ", ANSWER_MS, now);
    } else if (n->look == 1) {
        n->look = 2;
        n->sim_state[0] = 0;
        send(n, CMD_SIM, "AT+CPIN?", ANSWER_MS, now);
    } else if (n->look == 2) {
        n->look = 0;
        n->registered = -1;
        send(n, CMD_NETWORK, "AT+CREG?", ANSWER_MS, now);
    } else if (n->sms_n && !n->pdu_n) {
        snprintf(text, sizeof text, "AT+CMGR=%d", n->sms[0]);
        n->pdu_next = 0;
        send(n, CMD_READ, text, ANSWER_MS, now);
    }
}

/* The modem is gone: nobody answers what the phone starts. */
static void refuse(NgCell *c)
{
    if (c->call == NG_CALL_SETUP && !c->call_in) {
        ng_cell_end(c, CAUSE_NETWORK);
    }
    ng_cell_sms_sent(c, CAUSE_NETWORK);
}

void ng_modemnet_poll(NgModemNet *n, NgCell *c, int on, u64 now)
{
    c->real = 1;
    if (!n->failed && now - n->read_at >= READ_MS) {
        n->read_at = now;
        receive(n, c, now);
        if (n->failed && n->offered && n->call != CALL_NONE && n->call != CALL_OVER) {
            ng_cell_hang_up(c);
        }
    }
    if (n->failed) {
        refuse(c);
        return;
    }
    call_step(n, c, on);
    sms_step(n, c, on);
    if (n->cmd && now >= n->cmd_until) {
        /* Whatever it was, the list of calls shows where things are. */
        if (n->cmd == CMD_SEND) {
            if (!n->prompted && n->link.write(n->link.ctx, "\x1B", 1) != 1) {
                fail(n);
            }
            ng_cell_sms_sent(c, CAUSE_NETWORK);
        }
        n->cmd = CMD_NONE;
        n->pdu_next = 0;
        n->list_now = 1;
        n->quiet_until = now + QUIET_MS;
        if (++n->late == 3) {
            ng_log(NG_LOG_WARN, "GSM modem: it does not answer");
        }
    }
    if (n->cmd == CMD_DIAL && n->hang_up) {
        n->cmd = CMD_NONE; /* ATD may be broken off */
    }
    if (!n->cmd && now >= n->quiet_until) {
        next_command(n, c, now);
    }
}

void ng_modemnet_init(NgModemNet *n, const NgAtLink *link)
{
    memset(n, 0, sizeof *n);
    n->link = *link;
    n->list_now = 1; /* it may be ringing already */
    n->signal = -1;
}

NgModemNet *ng_modemnet_open(const char *port, int baud, char *err, int errlen)
{
    NgAtLink link;
    NgModemNet *n;
    link.ctx = ng_serial_open(port, baud, err, errlen);
    link.write = ng_serial_write;
    link.read = ng_serial_read;
    if (!link.ctx) {
        return NULL;
    }
    n = (NgModemNet *)malloc(sizeof *n);
    if (!n) {
        ng_serial_close((NgSerial *)link.ctx);
        snprintf(err, (size_t)errlen, "out of memory");
        return NULL;
    }
    ng_modemnet_init(n, &link);
    return n;
}

void ng_modemnet_close(NgModemNet *n)
{
    if (!n) {
        return;
    }
    if (!n->failed && (n->call == CALL_ANSWERED || (n->call == CALL_DIALS && !n->dial) || n->hang_up || n->cmd == CMD_ANSWER)) {
        (void)ng_at_command(&n->link, "ATH", NULL, 0, 3000);
    }
    ng_serial_close((NgSerial *)n->link.ctx);
    free(n);
}

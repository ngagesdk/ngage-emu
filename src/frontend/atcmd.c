/* ngage-emu: talking to a GSM modem with AT commands (see atcmd.h). */
#include "atcmd.h"

#include <stdio.h>
#include <string.h>

#define LINE_MAX_LEN 256

/* The longest answer a command gets here. A device that sends without end is
 * no modem, and the search for one has to go on. */
#define ANSWER_MAX 8192

static NgAtTrace *g_trace;
static void *g_trace_ctx;

void ng_at_set_trace(NgAtTrace *trace, void *ctx)
{
    g_trace = trace;
    g_trace_ctx = ctx;
}

static void trace(int sent, const char *line)
{
    if (g_trace) {
        g_trace(g_trace_ctx, sent, line);
    }
}

static int same_text(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        char x = *a >= 'a' && *a <= 'z' ? (char)(*a - 32) : *a;
        char y = *b >= 'a' && *b <= 'z' ? (char)(*b - 32) : *b;
        if (x != y) {
            return 0;
        }
    }
    return *a == *b;
}

static int starts_with(const char *s, const char *prefix)
{
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

/* A final result code: 1 OK, 0 an error, -1 not final. */
static int final_result(const char *line)
{
    static const char *const errors[] = { "ERROR", "NO CARRIER", "BUSY", "NO ANSWER", "NO DIALTONE" };
    size_t i;
    if (!strcmp(line, "OK")) {
        return 1;
    }
    if (starts_with(line, "+CME ERROR") || starts_with(line, "+CMS ERROR")) {
        return 0;
    }
    for (i = 0; i < sizeof errors / sizeof errors[0]; i++) {
        if (!strcmp(line, errors[i])) {
            return 0;
        }
    }
    return -1;
}

static void append_line(char *text, int cap, const char *line)
{
    size_t n;
    if (!text || cap <= 0) {
        return;
    }
    n = strlen(text);
    if (n && n + 1 < (size_t)cap) {
        text[n++] = '\n';
        text[n] = 0;
    }
    if (n + 1 < (size_t)cap) {
        snprintf(text + n, (size_t)cap - n, "%s", line);
    }
}

/* Reads and drops whatever the modem sent before a command (unsolicited
 * result codes, a late answer). */
static int drain(const NgAtLink *l)
{
    char buf[64];
    int i, n;
    for (i = 0; i < 64; i++) {
        n = l->read(l->ctx, buf, (int)sizeof buf, 0);
        if (n < 0) {
            return 0;
        }
        if (!n) {
            break;
        }
    }
    return 1;
}

int ng_at_command(const NgAtLink *l, const char *cmd, char *text, int cap, int timeout_ms)
{
    char line[LINE_MAX_LEN], buf[64], out[LINE_MAX_LEN + 1];
    int len = 0, total = 0, n, i, r;
    size_t cmd_len = strlen(cmd);

    if (text && cap > 0) {
        text[0] = 0;
    }
    if (cmd_len >= LINE_MAX_LEN || !drain(l)) {
        return NG_AT_IO;
    }
    memcpy(out, cmd, cmd_len);
    out[cmd_len] = '\r';
    trace(1, cmd);
    if (l->write(l->ctx, out, (int)cmd_len + 1) != (int)cmd_len + 1) {
        return NG_AT_IO;
    }
    for (;;) {
        n = l->read(l->ctx, buf, (int)sizeof buf, timeout_ms);
        if (n < 0) {
            return NG_AT_IO;
        }
        if (!n || (total += n) > ANSWER_MAX) {
            return NG_AT_TIMEOUT;
        }
        for (i = 0; i < n; i++) {
            char c = buf[i];
            if (c != '\r' && c != '\n') {
                if (len < LINE_MAX_LEN - 1) {
                    line[len++] = c;
                }
                continue;
            }
            if (!len) {
                continue;
            }
            line[len] = 0;
            len = 0;
            if (same_text(line, cmd)) {
                continue; /* the echo */
            }
            trace(0, line);
            r = final_result(line);
            if (r == 1) {
                return NG_AT_OK;
            }
            if (r == 0) {
                if (text && cap > 0) {
                    snprintf(text, (size_t)cap, "%s", line);
                }
                return NG_AT_ERROR;
            }
            append_line(text, cap, line);
        }
    }
}

int ng_at_sync(const NgAtLink *l, int tries, int timeout_ms)
{
    int i, r;
    for (i = 0; i < tries; i++) {
        r = ng_at_command(l, "AT", NULL, 0, timeout_ms);
        if (r == NG_AT_OK) {
            return 1;
        }
        if (r == NG_AT_IO) {
            return 0;
        }
    }
    return 0;
}

int ng_at_parse_imei(const char *text, char out[NG_IMEI_DIGITS + 1])
{
    const char *p = text;
    while (p && *p) {
        const char *end = strchr(p, '\n');
        size_t n = end ? (size_t)(end - p) : strlen(p);
        char digits[NG_IMEI_DIGITS + 1], err[96];
        size_t i, k = 0;
        int ok = 1;
        const char *s = p, *e = p + n;
        if (n >= 6 && starts_with(s, "+CGSN:")) {
            s += 6;
        } else if (n >= 5 && starts_with(s, "+GSN:")) {
            s += 5;
        }
        while (s < e && (*s == ' ' || *s == '"')) {
            s++;
        }
        while (e > s && (e[-1] == ' ' || e[-1] == '"')) {
            e--;
        }
        for (i = 0; s + i < e; i++) {
            if (s[i] < '0' || s[i] > '9' || k == NG_IMEI_DIGITS) {
                ok = 0;
                break;
            }
            digits[k++] = s[i];
        }
        digits[k] = 0;
        if (ok && k == NG_IMEI_DIGITS && ng_imei_parse(digits, out, err, (int)sizeof err)) {
            return 1;
        }
        p = end ? end + 1 : NULL;
    }
    return 0;
}

/* The first information line of an identification command, trimmed and
 * without a "+CGMx:" before it (which some modules add) or the SIM800's
 * "Revision:". */
static void ask_id(const NgAtLink *l, const char *cmd, char out[NG_AT_ID_LEN])
{
    char text[256];
    const char *s;
    size_t n;
    out[0] = 0;
    if (ng_at_command(l, cmd, text, (int)sizeof text, 1000) != NG_AT_OK) {
        return;
    }
    s = text;
    if (starts_with(s, cmd + 2) && s[strlen(cmd + 2)] == ':') {
        s += strlen(cmd + 2) + 1;
    }
    while (*s == ' ') {
        s++;
    }
    if (starts_with(s, "Revision:")) {
        s += 9;
    }
    while (*s == ' ') {
        s++;
    }
    n = strcspn(s, "\n");
    while (n && s[n - 1] == ' ') {
        n--;
    }
    if (n >= NG_AT_ID_LEN) {
        n = NG_AT_ID_LEN - 1;
    }
    memcpy(out, s, n);
    out[n] = 0;
}

int ng_at_identify(const NgAtLink *l, NgModemInfo *info, char *err, int errlen)
{
    char text[256];
    int r;
    memset(info, 0, sizeof *info);
    /* Echo off, for this session only (no AT&W): fewer bytes to skip. */
    if (ng_at_command(l, "ATE0", NULL, 0, 1000) == NG_AT_IO) {
        snprintf(err, (size_t)errlen, "the serial link failed");
        return 0;
    }
    ask_id(l, "AT+CGMI", info->manufacturer);
    ask_id(l, "AT+CGMM", info->model);
    ask_id(l, "AT+CGMR", info->revision);
    r = ng_at_command(l, "AT+CGSN", text, (int)sizeof text, 2000);
    if (r == NG_AT_OK && ng_at_parse_imei(text, info->imei)) {
        return 1;
    }
    /* V.250's +GSN, for modules without 27.007's +CGSN. */
    r = ng_at_command(l, "AT+GSN", text, (int)sizeof text, 2000);
    if (r == NG_AT_OK && ng_at_parse_imei(text, info->imei)) {
        return 1;
    }
    if (r == NG_AT_IO) {
        snprintf(err, (size_t)errlen, "the serial link failed");
    } else if (r == NG_AT_OK) {
        snprintf(err, (size_t)errlen, "it gave no valid IMEI (\"%.40s\")", text);
    } else {
        snprintf(err, (size_t)errlen, "it does not give its IMEI (AT+CGSN and AT+GSN: %s)",
                 r == NG_AT_TIMEOUT ? "no answer" : text);
    }
    return 0;
}

/* A name in quotation marks after the answer's prefix, without what ASCII and
 * GSM's alphabet do not share. */
static void ask_name(const NgAtLink *l, const char *cmd, const char *prefix, char out[17])
{
    char text[256];
    const char *s;
    int n = 0;
    out[0] = 0;
    if (ng_at_command(l, cmd, text, (int)sizeof text, 5000) != NG_AT_OK) {
        return;
    }
    s = strstr(text, prefix);
    s = s ? strchr(s, '"') : NULL;
    for (; s && *++s && *s != '"' && n < 16;) {
        if ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '%' && *s <= '9') || (*s == ' ' && n)) {
            out[n++] = *s;
        }
    }
    while (n && out[n - 1] == ' ') {
        n--;
    }
    out[n] = 0;
}

void ng_at_names(const NgAtLink *l, NgModemInfo *info)
{
    ask_name(l, "AT+COPS?", "+COPS: ", info->network);
    ask_name(l, "AT+CSPN?", "+CSPN: ", info->provider);
    info->code[0] = 0;
    /* AT+COPS=3 only sets how the network is named: here by its code, then
     * by its name again. */
    if (info->network[0] && ng_at_command(l, "AT+COPS=3,2", NULL, 0, 5000) == NG_AT_OK) {
        char code[17];
        size_t n;
        ask_name(l, "AT+COPS?", "+COPS: ", code);
        n = strlen(code);
        if ((n == 5 || n == 6) && strspn(code, "0123456789") == n) {
            memcpy(info->code, code, n + 1);
        }
        (void)ng_at_command(l, "AT+COPS=3,0", NULL, 0, 5000);
        ask_name(l, "AT+COPS?", "+COPS: ", info->network);
    }
}

/* ---- what is harmless ---- */

int ng_at_harmless(const char *cmd)
{
    /* Commands of V.250 and 27.007, and SIMCom's +CCID, that only answer; those with '=', and
     * E, V and Q, only set how the modem talks until it is reset. */
    static const char *const known[] = {
        "", "I", "E0", "E1", "V1", "Q0", "+CSQ", "+CGMI", "+CGMM", "+CGMR", "+CGSN", "+GSN", "+GMI", "+GMM", "+GMR", "+GCAP",
        "+CIMI", "+CCID", "+CBC", "+CPAS", "+CEER", "+CNUM", "+CMEE=0", "+CMEE=1", "+CMEE=2", "+CREG=0", "+CREG=1", "+CREG=2"
    };
    size_t i, n;
    while (*cmd == ' ') {
        cmd++;
    }
    if ((cmd[0] != 'A' && cmd[0] != 'a') || (cmd[1] != 'T' && cmd[1] != 't')) {
        return 0;
    }
    cmd += 2;
    for (i = 0; i < sizeof known / sizeof known[0]; i++) {
        if (same_text(cmd, known[i])) {
            return 1;
        }
    }
    /* "+NAME?" and "+NAME=?": what is set, and what can be. */
    if (*cmd != '+') {
        return 0;
    }
    for (n = 1; (cmd[n] >= 'A' && cmd[n] <= 'Z') || (cmd[n] >= 'a' && cmd[n] <= 'z') || (cmd[n] >= '0' && cmd[n] <= '9'); n++) {
    }
    return n > 1 && (!strcmp(cmd + n, "?") || !strcmp(cmd + n, "=?"));
}

/* ---- the console ---- */

void ng_at_console_init(NgAtConsole *c, const NgAtLink *l)
{
    memset(c, 0, sizeof *c);
    c->link = l;
}

int ng_at_console_send(NgAtConsole *c, const char *line)
{
    char out[LINE_MAX_LEN + 1];
    size_t n = strlen(line), end = n;
    char last = '\r';
    if (n >= LINE_MAX_LEN) {
        trace(0, "(too long a line, not sent)");
        return 1;
    }
    if (n >= 2 && line[n - 2] == '^' && (line[n - 1] == 'Z' || line[n - 1] == 'z' || line[n - 1] == '[')) {
        last = line[n - 1] == '[' ? 0x1B : 0x1A;
        end = n - 2;
    } else if (n && (line[n - 1] == 0x1A || line[n - 1] == 0x1B)) {
        last = line[n - 1];
        end = n - 1;
    }
    memcpy(out, line, end);
    out[end] = last;
    snprintf(c->sent, sizeof c->sent, "%s", line);
    trace(1, line);
    return c->link->write(c->link->ctx, out, (int)end + 1) == (int)end + 1;
}

static void console_line(NgAtConsole *c)
{
    c->line[c->len] = 0;
    if (c->len && !same_text(c->line, c->sent)) {
        trace(0, c->line);
    }
    c->sent[0] = 0; /* an echo comes first, or not at all */
    c->len = 0;
}

int ng_at_console_poll(NgAtConsole *c, int timeout_ms)
{
    char buf[64];
    int i, n = c->link->read(c->link->ctx, buf, (int)sizeof buf, timeout_ms);
    if (n < 0) {
        return 0;
    }
    if (!n && c->len) {
        console_line(c); /* the prompt for an SMS's text has no end of line */
    }
    for (i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)buf[i];
        if (ch == '\r' || ch == '\n') {
            if (c->len) {
                console_line(c);
            }
            continue;
        }
        if (c->len + 1 >= (int)sizeof c->line) {
            console_line(c);
        }
        c->line[c->len++] = ch < 0x20 || ch > 0x7E ? '.' : (char)ch;
    }
    return 1;
}

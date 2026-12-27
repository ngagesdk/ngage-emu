/* Text messages, through ENOS as the telephone's other parts (phone.h, which
 * includes this). The bytes are Symbian's own (docs/LINUX.md, "Messages");
 * within them are the transfer layer's of 3GPP TS 23.040 and the 7-bit
 * alphabet of TS 23.038. They are kept in messages.txt on the memory card, the
 * newest first: a line for each with new, read or sent, the time, the number
 * and the text, tabs between them. */
#ifndef SMS_H
#define SMS_H

#include "store.h"

#define SMS_TEXT 160
#define SMS_BOX  200

typedef struct Sms
{
    char number[PH_DIGITS + 2]; /* the other side's, with a + if it came so */
    char text[SMS_TEXT + 1];
    char time[14]; /* "27.12. 15:20"; empty for one sent while the date was not known */
    char sent, unread;
} Sms;

typedef enum SmsState
{
    SMS_IDLE,
    SMS_SENDING,
    SMS_SENT,
    SMS_FAILED
} SmsState;

static struct
{
    int n;
    Sms box[SMS_BOX]; /* the newest first */
    int came;         /* some that nobody was told of yet */
    SmsState state;
    unsigned char tx;         /* of the one being sent */
    unsigned char centre[12]; /* the service centre's number as on the SIM card, its length first */
} sms;

static Sms *sms_new(void)
{
    memmove(sms.box + 1, sms.box, (SMS_BOX - 1) * sizeof sms.box[0]);
    memset(sms.box, 0, sizeof sms.box[0]);
    if (sms.n < SMS_BOX) {
        sms.n++;
    }
    return &sms.box[0];
}

static void sms_delete(int i)
{
    memmove(sms.box + i, sms.box + i + 1, (SMS_BOX - 1 - i) * sizeof sms.box[0]);
    sms.n--;
}

static int sms_unread(void)
{
    int i, n = 0;

    for (i = 0; i < sms.n; i++) {
        n += sms.box[i].unread;
    }
    return n;
}

static void sms_load(void)
{
    static Store s;
    char line[2 * SMS_TEXT + 80];

    if (store_read(&s, STORE "messages.txt")) {
        return;
    }
    while (store_line(&s, line, sizeof line)) {
        char *p = line, *kind = store_field(&p), *time = store_field(&p), *number = store_field(&p);
        Sms *m = &sms.box[sms.n]; /* after those that came before the card was there */
        int k = 0;

        if (!*number || sms.n == SMS_BOX) {
            continue;
        }
        memset(m, 0, sizeof *m);
        m->sent = !strcmp(kind, "sent");
        m->unread = !strcmp(kind, "new");
        strlcpy(m->time, time, sizeof m->time);
        strlcpy(m->number, number, sizeof m->number);
        for (; *p && k < SMS_TEXT; p++) {
            char c = *p;

            if (c == '\\' && p[1]) { /* \n is a new line, \\ the character itself */
                c = *++p == 'n' ? '\n' : *p;
            }
            m->text[k++] = c == '\n' || (c >= ' ' && c <= '~') ? c : '?';
        }
        sms.n++;
    }
}

static int sms_save(void)
{
    static Store s;
    int i;

    if (store_begin(&s)) {
        return -1;
    }
    for (i = 0; i < sms.n; i++) {
        const Sms *m = &sms.box[i];
        const char *p;

        store_text(&s, m->sent ? "sent\t" : m->unread ? "new\t"
                                                      : "read\t");
        store_text(&s, m->time);
        store_char(&s, '\t');
        store_text(&s, m->number);
        store_char(&s, '\t');
        for (p = m->text; *p; p++) {
            if (*p == '\n' || *p == '\\') {
                store_char(&s, '\\');
            }
            store_char(&s, *p == '\n' ? 'n' : *p);
        }
        store_text(&s, "\r\n");
    }
    return store_end(&s, STORE "messages.txt", NULL);
}

/* The alphabet's code for a character; -1 if it has none without an escape. */
static int sms_code(char c)
{
    return c == '@' ? 0 : c == '$'                                                                 ? 2
                      : c == '_'                                                                   ? 0x11
                      : c == '\n'                                                                  ? '\n'
                      : (c >= ' ' && c <= '?') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ? c
                                                                                                   : -1;
}

/* The nearest of the font's characters; after an escape if so. */
static char sms_char(int code, int escaped)
{
    static const char low[] = "@?$?eeuio?\nOo\rAa?_?????????\033AasE", other[] = "AONU?", last[] = "aonua";
    static const char escapes[] = "\x14^\x28{\x29}\x2F\\\x3C[\x3D~\x3E]\x40|\x65"
                                  "E";
    int i;

    if (escaped) {
        for (i = 0; escapes[i]; i += 2) {
            if (escapes[i] == code) {
                return escapes[i + 1];
            }
        }
        return '?';
    }
    return code < 0x20 ? low[code] : code == 0x24               ? 'o'
                                 : code == 0x40                 ? '!'
                                 : code == 0x60                 ? '?'
                                 : code >= 0x7B                 ? last[code - 0x7B]
                                 : code >= 0x5B && code <= 0x5F ? other[code - 0x5B]
                                                                : (char)code;
}

static int sms_septet(const unsigned char *p, int i)
{
    int at = i * 7 / 8, bit = i * 7 % 8;

    return (bit > 1 ? p[at] | p[at + 1] << 8 : p[at]) >> bit & 0x7F;
}

/* Digits in BCD, the first in the low half. */
static void sms_digits(char *to, const unsigned char *p, int n, int plus)
{
    int i, k = 0;

    if (plus) {
        to[k++] = '+';
    }
    for (i = 0; i < n && k <= PH_DIGITS; i++) {
        to[k++] = "0123456789*#abc?"[p[i / 2] >> (i & 1 ? 4 : 0) & 15];
    }
    to[k] = 0;
}

/* An SMS-DELIVER of n bytes. */
static void sms_deliver(const unsigned char *p, int n)
{
    int digits = p[1], at = 3 + (digits + 1) / 2, dcs, len, i, k = 0, skip = 0, escaped = 0;
    const unsigned char *t;
    Sms *s;

    if (n < 4 || (p[0] & 3) || at + 10 > n) {
        return;
    }
    s = sms_new();
    if ((p[2] & 0x70) == 0x50) { /* a name, in the 7-bit alphabet */
        for (i = 0; i < digits * 4 / 7 && i <= PH_DIGITS; i++) {
            s->number[i] = sms_char(sms_septet(p + 3, i), 0);
        }
    } else {
        sms_digits(s->number, p + 3, digits, (p[2] & 0x70) == 0x10);
    }
    dcs = p[at + 1];
    t = p + at + 2;
    snprintf(s->time, sizeof s->time, "%u%u.%u%u. %u%u:%u%u", t[2] & 15, t[2] >> 4, t[1] & 15, t[1] >> 4, t[3] & 15, t[3] >> 4, t[4] & 15, t[4] >> 4);
    len = p[at + 9];
    p += at + 10;
    n -= at + 10;
    if ((dcs & 0xCC) == 0x08 || (dcs & 0xCC) == 0x04) { /* two bytes a character, or one */
        int w = dcs & 8 ? 2 : 1;

        for (i = s->text[0] = 0; i + w <= len && i + w <= n && k < SMS_TEXT; i += w) {
            int c = w == 2 ? p[i] << 8 | p[i + 1] : p[i];

            s->text[k++] = (c >= ' ' && c <= '~') || c == '\n' ? (char)c : '?';
        }
    } else if ((len * 7 + 7) / 8 <= n && len <= SMS_TEXT) {
        if (p[-(at + 10)] & 0x40) { /* a header first: one part of a longer message */
            skip = ((p[0] + 1) * 8 + 6) / 7;
        }
        for (i = skip; i < len; i++) {
            int c = sms_septet(p, i);

            if (c == 0x1B && !escaped) {
                escaped = 1;
                continue;
            }
            s->text[k++] = sms_char(c, escaped);
            escaped = 0;
        }
    }
    s->text[k] = 0;
    s->unread = 1;
    sms.came = 1;
}

/* A number's block: kind 1 the receiver's, 2 the centre's. Returns its length. */
static int sms_address(unsigned char *m, int kind, const unsigned char *a, int n)
{
    int len = (4 + n + 3) & ~3;

    memset(m, 0, len);
    m[0] = 0x82;
    m[1] = (unsigned char)len;
    m[2] = (unsigned char)kind;
    m[3] = (unsigned char)n;
    memcpy(m + 4, a, n);
    return len;
}

/* Sends it; -1 if that is not possible. The answer comes as sms.state. */
static int sms_send(const char *number, const char *s)
{
    unsigned char m[7 + 8 + 2 * 20 + 4 + 140 + 4] = { 0x02, 0x01, 0x01, 0x00, 0x00, 0x00, 0x01, 0x02, 0x00, 0x15 }, a[2 + (PH_DIGITS + 1) / 2] = { 0 };
    int plus = *number == '+', digits = (int)strlen(number + plus), len = (int)strlen(s), bytes = (len * 7 + 7) / 8, n = 15, i;

    if (!digits || digits > PH_DIGITS || !len || len > SMS_TEXT || !sms.centre[0] || sms.state == SMS_SENDING) {
        return -1;
    }
    a[0] = (unsigned char)digits;
    a[1] = plus ? 0x91 : 0x81;
    for (i = 0; i < digits; i++) {
        char c = number[plus + i];

        a[2 + i / 2] |= (unsigned char)((c == '*' ? 10 : c == '#' ? 11
                                                                  : c - '0')
                                        << (i & 1 ? 4 : 0));
    }
    if (digits & 1) {
        a[2 + digits / 2] |= 0xF0;
    }
    n += sms_address(m + n, 1, a, 2 + (digits + 1) / 2);
    n += sms_address(m + n, 2, sms.centre, 1 + sms.centre[0]);
    m[n] = 0x80;
    m[n + 1] = (unsigned char)((4 + bytes + 3) & ~3);
    m[n + 2] = (unsigned char)bytes;
    m[n + 3] = (unsigned char)len;
    for (i = 0; i < len; i++) {
        int v = (sms_code(s[i]) < 0 ? '?' : sms_code(s[i])) << (i * 7 % 8), at = n + 4 + i * 7 / 8;

        m[at] |= (unsigned char)v;
        if (v > 0xFF) {
            m[at + 1] |= (unsigned char)(v >> 8);
        }
    }
    n += m[n + 1];
    m[n++] = 0x08; /* how long the centre may try: a day */
    m[n++] = 0x04;
    m[n++] = 0x01;
    m[n++] = 0xA7;
    m[8] = (unsigned char)(n - 7);
    m[14] = 4; /* blocks */
    sms.tx = ph.tx;
    sms.state = SMS_SENDING;
    if (ph_send(7, 0x50, PH_SMS, m, n)) {
        sms.state = SMS_FAILED;
        return -1;
    }
    return 0;
}

/* Asks for the service centre's number, from the SIM card's first record. It
 * can be read once the phone is registered; before, ENOS refuses. */
static void sms_ask_centre(void)
{
    static const unsigned char m[] = { 0x14, 0x01, 0x00 };

    if (!sms.centre[0]) {
        ph_send(7, 0x50, PH_SMS, m, sizeof m);
    }
}

/* From channel 7: the message from its transaction number on. */
static void sms_read(int resource, const unsigned char *m, int n)
{
    static const unsigned char wanted[] = { 0x06, 0x01, 0x01, 0x0D, 0x08, 0x06, 0x06, 0x00, 0x00, 0x00, 0x00 };
    static const unsigned char taken[7] = { 0x09 };
    int i, k;

    if (resource == PH_POWER && n >= 4 && m[1] == 0xC0 && m[3] == 0x04) { /* the radio is on */
        ph_send(7, 0x50, PH_SMS, wanted, sizeof wanted);
        return;
    }
    if (resource != PH_SMS) {
        return;
    }
    switch (m[1]) {
    case 0x03: /* what became of the one sent */
        if (m[0] == sms.tx && sms.state == SMS_SENDING) {
            sms.state = m[2] ? SMS_FAILED : SMS_SENT;
        }
        break;
    case 0x08: /* one for the phone, in blocks: type, length, contents */
        for (i = 8, k = 0; k < m[7] && i + 4 < n && m[i + 1]; i += m[i + 1], k++) {
            if (m[i] == 0x80 && i + 4 + m[i + 2] <= n) {
                sms_deliver(m + i + 4, m[i + 2]);
            }
        }
        ph_send(7, 0x50, PH_SMS, taken, sizeof taken);
        break;
    case 0x15: /* the settings: a block with blocks from its byte 8 on */
        for (i = 12, k = 0; !m[2] && n > 12 && k < m[11] && i + 4 < n && m[i + 1]; i += m[i + 1], k++) {
            if (m[i] == 0x82 && m[i + 2] == 2 && m[i + 3] > 1 && m[i + 3] <= sizeof sms.centre && i + 4 + m[i + 3] <= n) {
                memcpy(sms.centre, m + i + 4, m[i + 3]);
                sms.centre[0] = (unsigned char)(m[i + 3] - 1);
            }
        }
        break;
    default:
        break;
    }
}

#endif

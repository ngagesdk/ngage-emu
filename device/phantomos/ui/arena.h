/* The Arena app's part without a screen: the users of a PhantomLink server, who of
 * them is online, and messages between them. It is the chat of the N-Gage Arena games
 * (SegaChat, a kind of Jabber) with the same accounts, so whoever is in a game with a
 * chat hears it, too. The server's docs/ARENA.md, "Arena app", has what it adds to that:
 * a login that says what is wrong, the list of all users, and what became of a message.
 *
 * It stays connected behind the other pages. For that nothing here waits: arena_work()
 * does what there is to do, as often as ui.c waits for a key. The bridge takes one
 * connection, so ui.c holds this one (arena_hold) while a game or something else needs
 * the bridge, and it connects again by itself after that. */
#ifndef ARENA_H
#define ARENA_H

#include "clock.h"
#include "letters.h"
#include "sync.h"

#define ARENA_PORT  5222
#define ARENA_USERS 1024 /* as many as the server has */
#define ARENA_NAME  32
#define ARENA_WRITE 300 /* characters of an own message: 960 bytes as UTF-8 at most */
#define ARENA_TEXT  400
#define ARENA_KEPT  150 /* messages */
#define ARENA_PARTS 20  /* of a log */
#define ARENA_IN    20480
#define ARENA_DIR   STORE "arena/"

typedef enum
{
    ARENA_OFF,   /* not connected; it may try again soon */
    ARENA_DIALS, /* the bridge, and the server behind it */
    ARENA_ASKS,  /* the server for the login */
    ARENA_ONLINE
} ArenaState;

typedef enum
{
    MAIL_WAITS, /* until this phone is online */
    MAIL_SENT,  /* no answer from the server yet */
    MAIL_DELIVERED,
    MAIL_KEPT, /* at the server, until the other one is online */
    MAIL_FAILED,
    MAIL_NEW, /* from the other one, not read */
    MAIL_READ
} MailState;

typedef struct
{
    char name[ARENA_NAME + 1]; /* as the server has it: UTF-8 */
    char online;
} Member;

typedef struct
{
    char who[ARENA_NAME + 1];  /* the other one */
    char text[ARENA_TEXT + 1]; /* in the characters of letters.h */
    char time[14];             /* "27.12. 15:20", or empty */
    unsigned char state;       /* MailState */
    int id;                    /* of the request, while it is MAIL_SENT */
} Mail;

static struct
{
    int wanted, held;
    ArenaState state;
    unsigned int since, again; /* of this state; when to try again */
    int tries, trouble;        /* since it was last online; the last one's TUNNEL_ reason */
    int create;                /* the user agreed to a new account */
    char refused[12];          /* the server's word for what is wrong with the login */
    int created;               /* the account is new */

    char name[ARENA_NAME + 1]; /* of the own account */
    int n, total, listed;      /* users known, at the server, and whether all have come */
    int version;               /* changes with everything that a page may show */
    Member member[ARENA_USERS];
    short order[ARENA_USERS]; /* by name */

    int mails; /* the oldest first */
    Mail mail[ARENA_KEPT];
    int next_id;
    int unsaved;
    int came, went;            /* news that nobody was told of yet */
    char from[ARENA_NAME + 1]; /* whose */
    MailState became;          /* of the one that went */
    int zoned;
    int clock;         /* the server's time has moved the phone's clock: to be kept */
    unsigned int zone; /* the phone's clock less the server's, if both are known */

    unsigned char in[ARENA_IN];
    int id;              /* of the stanza that is being read */
    int in_body, body_n; /* its text */
    char body[1500];
    char sender[ARENA_NAME + 1];
    unsigned int stamp;
} arena;

/* --- names --- */

/* Below, 0 or above 0; capitals are the same, as at the server */
static int arena_compare(const char *a, const char *b)
{
    int x, y;

    do {
        x = (unsigned char)*a++;
        y = (unsigned char)*b++;
        x += x >= 'A' && x <= 'Z' ? 32 : 0;
        y += y >= 'A' && y <= 'Z' ? 32 : 0;
    } while (x && x == y);
    return x - y;
}

/* Where a name is in the order, or would be */
static int arena_place(const char *name, int *found)
{
    int low = 0, high = arena.n;

    *found = 0;
    while (low < high) {
        int mid = (low + high) / 2, d = arena_compare(name, arena.member[arena.order[mid]].name);

        if (!d) {
            *found = 1;
            return mid;
        }
        if (d < 0) {
            high = mid;
        } else {
            low = mid + 1;
        }
    }
    return low;
}

static void arena_member(const char *name, int online)
{
    int found, at = arena_place(name, &found);

    if (!*name || (!found && arena.n == ARENA_USERS)) {
        return;
    }
    if (!found) {
        memmove(arena.order + at + 1, arena.order + at, (size_t)(arena.n - at) * sizeof arena.order[0]);
        arena.order[at] = (short)arena.n;
        strlcpy(arena.member[arena.n++].name, name, ARENA_NAME + 1);
    }
    arena.member[arena.order[at]].online = (char)online;
    arena.version++;
}

static int arena_is_online(const char *name)
{
    int found, at = arena_place(name, &found);

    return found && arena.state == ARENA_ONLINE && arena.member[arena.order[at]].online;
}

/* Without the own account */
static int arena_count_online(void)
{
    int i, n = 0;

    for (i = 0; i < arena.n; i++) {
        n += arena.member[i].online && arena_compare(arena.member[i].name, arena.name);
    }
    return arena.state == ARENA_ONLINE ? n : 0;
}

/* --- messages, in a file for each account --- */

/* A log goes as several messages that begin with "Log 2/7 #1234" and a new line: which one
 * this is, or 0 for any other message. The pages show them as one. */
static int arena_part(const char *t, int *of, int *id)
{
    int k;

    if (strncmp(t, "Log ", 4) || (k = atoi(t + 4)) < 1) {
        return 0;
    }
    for (t += 4; *t >= '0' && *t <= '9'; t++) {
    }
    *of = *t == '/' ? atoi(t + 1) : 0;
    for (t++; *of && *t >= '0' && *t <= '9'; t++) {
    }
    if (*of < k || *of > ARENA_PARTS || strncmp(t, " #", 2)) {
        return 0;
    }
    *id = atoi(t + 2);
    t = strchr(t, '\n');
    return t ? k : 0;
}

static int arena_unread(const char *who) /* NULL: from all */
{
    int i, n = 0;

    for (i = 0; i < arena.mails; i++) {
        n += arena.mail[i].state == MAIL_NEW && (!who || !arena_compare(who, arena.mail[i].who));
    }
    return n;
}

static const char *arena_file(void)
{
    static char path[sizeof ARENA_DIR + 16];
    unsigned int sum = 5381;
    const char *p;

    for (p = arena.name; *p; p++) {
        sum = sum * 33 + (unsigned char)(*p >= 'A' && *p <= 'Z' ? *p + 32 : *p);
    }
    snprintf(path, sizeof path, ARENA_DIR "%x.txt", sum);
    return path;
}

static int arena_save(void)
{
    static const char *const words[] = { "wait", "wait", "delivered", "kept", "failed", "new", "read" };
    static Store s;
    char utf[8];
    int i;

    arena.unsaved = 0;
    if (store_begin(&s)) {
        return -1;
    }
    mkdir(ARENA_DIR, 0755);
    for (i = 0; i < arena.mails; i++) {
        const Mail *m = &arena.mail[i];
        const char *p;

        store_text(&s, words[m->state]);
        store_char(&s, '\t');
        store_text(&s, m->time);
        store_char(&s, '\t');
        store_text(&s, m->who);
        store_char(&s, '\t');
        for (p = m->text; *p;) {
            if (*p == '\n' || *p == '\\') {
                store_text(&s, *p++ == '\n' ? "\\n" : "\\\\");
                continue;
            }
            p = letter_to_utf8(utf, p);
            store_text(&s, utf);
        }
        store_text(&s, "\r\n");
    }
    return store_end(&s, arena_file(), NULL);
}

static Mail *arena_mail(const char *who, const char *t, MailState state)
{
    Mail *m;
    int n = (int)strlen(t);

    if (arena.mails == ARENA_KEPT) { /* the oldest one goes */
        memmove(arena.mail, arena.mail + 1, (ARENA_KEPT - 1) * sizeof arena.mail[0]);
        arena.mails--;
    }
    m = &arena.mail[arena.mails++];
    memset(m, 0, sizeof *m);
    strlcpy(m->who, who, sizeof m->who);
    if (n > ARENA_TEXT) {
        n = ARENA_TEXT - 3;
        n -= letter_sign(t[n]);
        memcpy(m->text, t, (size_t)n);
        strcpy(m->text + n, "...");
    } else {
        strcpy(m->text, t);
    }
    m->state = (unsigned char)state;
    arena.version++;
    return m;
}

static void arena_time(Mail *m, const Date *d)
{
    char t[DATE_TEXT];

    if (clock_dated(d)) { /* "28.12. 15:20" */
        date_text(d, t);
        memcpy(m->time, t, 6);
        strlcpy(m->time + 6, t + 10, sizeof m->time - 6);
    }
}

static void arena_load(void)
{
    static const char *const words[] = { "wait", "", "delivered", "kept", "failed", "new", "read" };
    static char line[4 * ARENA_TEXT + 100];
    static Store s;

    arena.mails = 0;
    if (store_read(&s, arena_file())) {
        return;
    }
    while (store_line(&s, line, sizeof line)) {
        char *p = line, *kind = store_field(&p), *time = store_field(&p), *who = store_field(&p), *from, *to;
        int i;

        for (i = 0; i < 7 && strcmp(words[i], kind); i++) {
        }
        if (i == 7 || !*who) {
            continue;
        }
        for (from = to = p; *from; from++) {
            if (*from == '\\' && from[1]) {
                from++;
                *to++ = *from == 'n' ? '\n' : *from;
            } else {
                *to++ = *from;
            }
        }
        *to = 0;
        text_from_utf8(p);
        strlcpy(arena_mail(who, p, (MailState)i)->time, time, sizeof arena.mail[0].time);
    }
}

/* Another account: its messages */
static void arena_account(const char *name)
{
    strlcpy(arena.name, name, sizeof arena.name);
    arena.n = arena.listed = 0;
    arena_load();
    arena.version++;
}

/* All with one of them; NULL: all */
static void arena_forget(const char *who)
{
    int i, k = 0;

    for (i = 0; i < arena.mails; i++) {
        if (who && arena_compare(who, arena.mail[i].who)) {
            if (i != k) {
                arena.mail[k] = arena.mail[i];
            }
            k++;
        }
    }
    arena.mails = k;
    arena.unsaved = 1;
    arena.version++;
}

static void arena_write(const char *who, const char *t)
{
    Mail *m = arena_mail(who, t, MAIL_WAITS);
    Date d;

    if (clock_now(&d)) {
        arena_time(m, &d);
    }
    arena.unsaved = 1;
}

/* --- the connection --- */

static void arena_put(char *to, int size, const char *s) /* s as XML */
{
    int n = (int)strlen(to);

    for (; *s && n < size - 7; s++) {
        const char *as = *s == '<' ? "&lt;" : *s == '>' ? "&gt;"
                                          : *s == '&'   ? "&amp;"
                                          : *s == '\''  ? "&apos;"
                                          : *s == '"'   ? "&quot;"
                                                        : NULL;

        if (as) {
            strcpy(to + n, as);
            n += (int)strlen(as);
        } else {
            to[n++] = *s;
        }
    }
    to[n] = 0;
}

static int arena_send(const char *s)
{
    int n = (int)strlen(s), k;

    if (gc_link_free_slots(&tunnel.link) < n / (GC_LINK_MAX_MSG - GCN_HDR_DATA) + 2) {
        return 0;
    }
    for (; n; n -= k, s += k) {
        k = n < GC_LINK_MAX_MSG - GCN_HDR_DATA ? n : GC_LINK_MAX_MSG - GCN_HDR_DATA;
        if (!tunnel_send(GCN_MT_TCP_DATA, (const unsigned char *)s, k)) {
            return 0;
        }
    }
    return 1;
}

static void arena_enter(ArenaState s)
{
    arena.state = s;
    arena.since = ng_ms();
    arena.version++;
}

/* The connection is over, for whatever reason */
static void arena_end(int reason)
{
    static const unsigned short wait[] = { 2, 3, 5, 10, 20, 40, 60, 120, 300 }; /* seconds */
    int i;

    if (arena.state == ARENA_ONLINE) {
        arena.tries = 0;
    }
    if (arena.state == ARENA_OFF) {
        return;
    }
    if (arena.state >= ARENA_ASKS && !tunnel.ended) {
        tunnel_send(GCN_MT_TCP_CLOSE, NULL, 0);
    }
    if (reason && arena.state == ARENA_DIALS && tunnel.refusals) {
        reason = TUNNEL_REFUSED;
    }
    tunnel_close();
    arena.trouble = reason;
    arena.again = ng_ms() + wait[arena.tries] * 1000u;
    arena.tries += arena.tries < (int)(sizeof wait / sizeof wait[0]) - 1;
    for (i = 0; i < arena.n; i++) {
        arena.member[i].online = 0;
    }
    for (i = 0; i < arena.mails; i++) { /* it may not have arrived */
        if (arena.mail[i].state == MAIL_SENT) {
            arena.mail[i].state = MAIL_WAITS;
        }
    }
    arena_enter(ARENA_OFF);
}

/* The account is sync_'s, which Pocket Kingdom's save uses as well */
static void arena_start(int create)
{
    arena_end(0);
    arena.wanted = 1;
    arena.create = create;
    arena.tries = arena.trouble = arena.created = 0;
    arena.refused[0] = 0;
    arena.again = ng_ms();
    arena.version++;
}

static void arena_stop(void)
{
    arena_end(0);
    arena.wanted = arena.trouble = 0;
    arena.version++;
}

/* Is it to connect by itself when the phone starts? */
static void arena_stay(int on)
{
    static Store s;

    if (!on) {
        unlink(ARENA_DIR "online");
    } else if (!store_begin(&s)) {
        mkdir(ARENA_DIR, 0755);
        store_text(&s, "1\n");
        store_end(&s, ARENA_DIR "online", NULL);
    }
}

static void arena_hold(int on)
{
    arena.held += on ? 1 : -1;
    if (on) {
        arena_end(0);
        arena.tries = 0;
        arena.again = ng_ms();
    }
}

static int arena_login(void)
{
    static char b[1600];
    char utf[3 * SYNC_PASS + 1], imei[24];
    int fd = open("/sys/module/uem/parameters/imei", O_RDONLY), n = fd < 0 ? 0 : (int)read(fd, imei, sizeof imei);

    if (fd >= 0) {
        close(fd);
    }
    imei[n >= PK_IMEI ? PK_IMEI : 0] = 0;
    strcpy(b, "<stream:stream to='ngage-auth' xmlns='jabber:client' xmlns:stream='http://etherx.jabber.org/streams'>"
              "<iq type='set' id='1'><query xmlns='phantomlink:login'><username>");
    text_to_utf8(utf, sync_.name);
    arena_put(b, sizeof b, utf);
    strlcat(b, "</username><password>", sizeof b);
    text_to_utf8(utf, sync_.pass);
    arena_put(b, sizeof b, utf);
    strlcat(b, "</password><imei>", sizeof b);
    strlcat(b, pk_is_imei(imei) ? imei : "", sizeof b);
    strlcat(b, arena.create ? "</imei><create/></query></iq>" : "</imei></query></iq>", sizeof b);
    return arena_send(b);
}

static int arena_list(int from)
{
    char b[120];

    snprintf(b, sizeof b, "<iq type='get' id='2'><query xmlns='phantomlink:directory' from='%d'/></iq>", from);
    return arena_send(b);
}

/* Sends what waits */
static void arena_post(void)
{
    static char b[6 * 3 * ARENA_WRITE + 500], utf[3 * ARENA_TEXT + 1];
    int i;

    for (i = 0; i < arena.mails; i++) {
        Mail *m = &arena.mail[i];

        if (m->state != MAIL_WAITS) {
            continue;
        }
        m->id = arena.next_id = arena.next_id < 10 ? 10 : arena.next_id + 1;
        snprintf(b, sizeof b, "<iq type='set' id='%d' to='", m->id);
        arena_put(b, sizeof b, m->who);
        strlcat(b, "@ngage-auth'><message xmlns='phantomlink:message'><body>", sizeof b);
        text_to_utf8(utf, m->text);
        arena_put(b, sizeof b, utf);
        strlcat(b, "</body></message></iq>", sizeof b);
        if (!arena_send(b)) {
            return; /* later */
        }
        m->state = MAIL_SENT;
        arena.version++;
    }
}

/* --- what comes --- */

static void arena_unescape(char *s)
{
    static const char *const names[] = { "lt;", "gt;", "amp;", "apos;", "quot;" };
    char *to = s;
    int i;

    while (*s) {
        if (*s == '&') {
            for (i = 0; i < 5 && strncmp(s + 1, names[i], strlen(names[i])); i++) {
            }
            if (i < 5) {
                s += 1 + strlen(names[i]);
                *to++ = "<>&'\""[i];
                continue;
            }
            if (s[1] == '#') {
                char *end = strchr(s, ';');
                int c = atoi(s + 2);

                if (end && end - s < 7 && (c == '\n' || c == '\r' || (c >= ' ' && c < 127))) {
                    if (c != '\r') {
                        *to++ = (char)c;
                    }
                    s = end + 1;
                    continue;
                }
            }
        }
        *to++ = *s++;
    }
    *to = 0;
}

/* An attribute of a tag, or an empty text */
static const char *arena_attribute(const char *tag, const char *name)
{
    static char out[ARENA_NAME * 6 + 40];
    int n = (int)strlen(name), k = 0;
    const char *p;

    for (p = tag; *p; p++) {
        if ((*p == ' ' || *p == '\n') && !strncmp(p + 1, name, (size_t)n) && p[n + 1] == '=' && (p[n + 2] == '\'' || p[n + 2] == '"')) {
            char quote = p[n + 2];

            for (p += n + 3; *p && *p != quote && k < (int)sizeof out - 1; p++) {
                out[k++] = *p;
            }
            break;
        }
    }
    out[k] = 0;
    arena_unescape(out);
    return out;
}

/* "20261227T15:20:00", 0 if it is none */
static unsigned int arena_stamp(const char *s)
{
    Date d;
    int v[14], i, k = 0;

    for (i = 0; s[i] && k < 14; i++) {
        if (s[i] >= '0' && s[i] <= '9') {
            v[k++] = s[i] - '0';
        }
    }
    if (k < 14) {
        return 0;
    }
    d.year = v[0] * 1000 + v[1] * 100 + v[2] * 10 + v[3];
    d.month = v[4] * 10 + v[5];
    d.day = v[6] * 10 + v[7];
    d.hour = v[8] * 10 + v[9];
    d.minute = v[10] * 10 + v[11];
    d.second = v[12] * 10 + v[13];
    return d.year < DATE_FIRST || d.year > DATE_LAST || d.month < 1 || d.month > 12 || d.day < 1 || d.day > 31 ? 0 : date_seconds(&d);
}

static void arena_login_answer(const char *tag)
{
    const char *state = arena_attribute(tag, "state");
    unsigned int server;
    Date d;

    if (arena.state != ARENA_ASKS) {
        return;
    }
    if (strcmp(state, "ok") && strcmp(state, "created")) {
        char why[sizeof arena.refused];

        strlcpy(why, *state ? state : "old", sizeof why); /* a server that does not know this */
        arena_stop();
        strcpy(arena.refused, why);
        return;
    }
    arena.created = *state == 'c';
    arena.create = 0;
    state = arena_attribute(tag, "name");
    if (arena_compare(state, arena.name)) {
        arena_account(state);
    }
    strlcpy(arena.name, state, sizeof arena.name);
    server = arena_stamp(arena_attribute(tag, "time"));
    arena.zoned = 0;
    if (server) {
        arena.clock |= clock_hear(server);
    }
    if (server && clock_now(&d) && clock_dated(&d)) { /* in quarters of an hour */
        arena.zone = (date_seconds(&d) - server + 450 + 86400 * 2) / 900 * 900 - 86400 * 2;
        arena.zoned = 1;
    }
    arena.n = arena.listed = arena.total = 0;
    arena.trouble = arena.tries = 0;
    arena_enter(ARENA_ONLINE);
    if (!arena_send("<presence/>") || !arena_list(0)) {
        arena_end(TUNNEL_CUT);
    }
}

static void arena_receipt(const char *state)
{
    int i, of, id;

    for (i = 0; i < arena.mails; i++) {
        Mail *m = &arena.mail[i];

        if (m->state == MAIL_SENT && m->id == arena.id) {
            m->state = !strcmp(state, "delivered") ? MAIL_DELIVERED : !strcmp(state, "kept") ? MAIL_KEPT
                                                                                             : MAIL_FAILED;
            if (!arena_part(m->text, &of, &id) || arena_part(m->text, &of, &id) == of) { /* one notice for a log */
                arena.became = (MailState)m->state;
                strcpy(arena.from, m->who);
                arena.went++;
            }
            arena.unsaved = 1;
            arena.version++;
        }
    }
}

static void arena_arrived(void)
{
    Mail *m;
    Date d;
    int of, id;

    arena.body[arena.body_n] = 0;
    if (!arena.sender[0] || !arena.body_n) {
        return;
    }
    arena_unescape(arena.body);
    text_from_utf8(arena.body);
    m = arena_mail(arena.sender, arena.body, MAIL_NEW);
    if (arena.stamp && arena.zoned) {
        d = date_of(arena.stamp + arena.zone);
        arena_time(m, &d);
    } else if (!arena.stamp && clock_now(&d)) {
        arena_time(m, &d);
    }
    arena.unsaved = 1;
    if (arena_part(m->text, &of, &id) > 1) { /* the first one is enough of a notice */
        m->state = MAIL_READ;
        return;
    }
    strcpy(arena.from, m->who);
    arena.came++;
}

/* How many characters there are before one of these */
static int arena_until(const char *s, const char *ends)
{
    int n = 0;

    while (s[n] && !strchr(ends, s[n])) {
        n++;
    }
    return n;
}

/* One tag, without its < and >. The server's answers are flat enough for that. */
static void arena_tag(char *tag)
{
    int n = arena_until(tag, " /\n") + (*tag == '/' ? 1 + arena_until(tag + 1, " /\n") : 0);
    char word[16];
    const char *s;

    if (n > 15) {
        return;
    }
    memcpy(word, tag, (size_t)n);
    word[n] = 0;
    if (!strcmp(word, "iq")) {
        arena.id = atoi(arena_attribute(tag, "id"));
        arena.sender[0] = 0;
    } else if (!strcmp(word, "query")) {
        s = arena_attribute(tag, "xmlns");
        if (!strcmp(s, "phantomlink:login")) {
            arena_login_answer(tag);
        } else if (!strcmp(s, "phantomlink:directory") && *arena_attribute(tag, "total")) {
            arena.total = atoi(arena_attribute(tag, "total"));
            s = arena_attribute(tag, "next");
            arena.version++;
            if (!*s) {
                arena.listed = 1;
            } else if (!arena_list(atoi(s))) {
                arena_end(TUNNEL_CUT);
            }
        }
    } else if (!strcmp(word, "user")) {
        int online = *arena_attribute(tag, "online") == '1';

        arena_member(arena_attribute(tag, "name"), online);
    } else if (!strcmp(word, "message")) {
        if (!strcmp(arena_attribute(tag, "xmlns"), "phantomlink:message")) {
            arena_receipt(arena_attribute(tag, "state"));
            return;
        }
        arena.sender[0] = 0;
        arena.body_n = 0;
        arena.stamp = 0;
        s = arena_attribute(tag, "type");
        if (strcmp(s, "error") && strcmp(s, "groupchat") && strcmp(s, "headline")) {
            s = arena_attribute(tag, "from");
            n = arena_until(s, "@");
            if (s[n] && n <= ARENA_NAME) {
                memcpy(arena.sender, s, (size_t)n);
                arena.sender[n] = 0;
            }
        }
    } else if (!strcmp(word, "body")) {
        arena.in_body = tag[strlen(tag) - 1] != '/';
    } else if (!strcmp(word, "/body")) {
        arena.in_body = 0;
    } else if (!strcmp(word, "x")) {
        s = arena_attribute(tag, "stamp");
        arena.stamp = *s ? arena_stamp(s) : arena.stamp;
    } else if (!strcmp(word, "/message")) {
        arena_arrived();
        arena.sender[0] = 0;
    } else if (!strcmp(word, "/stream:stream")) {
        tunnel.ended = 1;
    }
}

/* Whole tags, and the text before them. The connection may end within. */
static void arena_read(void)
{
    int at = 0, i, k;

    while (arena.state >= ARENA_ASKS) {
        for (i = at; i < tunnel.n && arena.in[i] != '<'; i++) {
        }
        if (arena.in_body) {
            k = i - at;
            k = k < (int)sizeof arena.body - 1 - arena.body_n ? k : (int)sizeof arena.body - 1 - arena.body_n;
            memcpy(arena.body + arena.body_n, arena.in + at, (size_t)k);
            arena.body_n += k;
        }
        at = i;
        for (; i < tunnel.n && arena.in[i] != '>'; i++) {
        }
        if (i == tunnel.n) {
            break;
        }
        arena.in[i] = 0;
        arena_tag((char *)arena.in + at + 1);
        at = i + 1;
    }
    if (arena.state >= ARENA_ASKS) {
        tunnel.n -= at;
        memmove(arena.in, arena.in + at, (size_t)tunnel.n);
    }
}

/* Does what there is to do, without waiting: 1 if something is different after that. */
static int arena_work(void)
{
    int was = arena.version, r = 0;
    unsigned int past = ng_ms() - arena.since;

    if (!arena.wanted || arena.held) {
        return 0;
    }
    if (arena.state == ARENA_OFF) {
        if ((int)(ng_ms() - arena.again) < 0) {
            return 0;
        }
        tunnel_close();
        tunnel.refusals = tunnel.asks_again = 0;
        if (tunnel_begin()) {
            arena_enter(ARENA_DIALS);
        } else {
            arena.state = ARENA_DIALS;
            arena_end(TUNNEL_NO_BRIDGE);
        }
        return 1;
    }
    r = tunnel_work(0);
    if (!r && arena.state == ARENA_DIALS && tunnel.registered) {
        arena_enter(ARENA_ASKS);
        arena.in_body = arena.body_n = 0;
        tunnel_connect(ARENA_PORT, arena.in, ARENA_IN);
        r = tunnel_send(GCN_MT_TCP_OPEN, NULL, 0) && arena_login() ? 0 : TUNNEL_CUT;
    } else if (!r && arena.state == ARENA_DIALS && past > (tunnel.up ? TUNNEL_CONNECT + TUNNEL_PATIENCE : TUNNEL_CONNECT)) {
        r = tunnel.up ? TUNNEL_NO_SERVER : TUNNEL_NO_BRIDGE;
    } else if (!r && arena.state >= ARENA_ASKS) {
        arena_read();
        if (arena.state == ARENA_ONLINE) {
            arena_post();
        }
        if (arena.state == ARENA_OFF) { /* ended there */
        } else if (tunnel.ended || (arena.state == ARENA_ASKS && past > TUNNEL_PATIENCE)) {
            r = TUNNEL_CUT;
        }
    }
    if (r) {
        arena_end(r);
    }
    return arena.version != was;
}

/* How long nothing has to be done if nothing comes, in ms; -1: for ever */
static int arena_rests(void)
{
    int ms;

    if (!arena.wanted || arena.held) {
        return -1;
    }
    if (arena.state == ARENA_OFF) {
        ms = (int)(arena.again - ng_ms());
        return ms < 0 ? 0 : ms;
    }
    ms = tunnel.up ? (int)gc_link_next_timeout(&tunnel.link, ng_ms()) : 200;
    return ms < 20 ? 20 : ms > 1000 ? 1000
                                    : ms;
}

#endif

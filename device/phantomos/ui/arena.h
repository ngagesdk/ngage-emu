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
#include "small.h"
#include "sync.h"

#define ARENA_PORT   5222
#define ARENA_USERS  1024 /* as many as the server has */
#define ARENA_NAME   32
#define ARENA_WRITE  300 /* characters of an own message: 960 bytes as UTF-8 at most */
#define ARENA_TEXT   400
#define ARENA_KEPT   150 /* messages */
#define ARENA_PARTS  20  /* of a log */
#define ARENA_IN     20480
#define ARENA_PIECES 60  /* of a picture: the server keeps 100 messages for somebody */
#define ARENA_PIECE  736 /* bytes of it: 920 letters */
#define ARENA_FLY    8   /* pieces without an answer yet */
#define ARENA_DIR    STORE "arena/"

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

/* One that comes or goes, in pieces */
typedef struct
{
    char who[ARENA_NAME + 1];
    int id, of; /* id 0: none */
    unsigned short size[ARENA_PIECES];
    unsigned char b[ARENA_PIECES * ARENA_PIECE];
} ArenaPicture;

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
    if (*of < k || *of > ARENA_PIECES || strncmp(t, " #", 2)) {
        return 0;
    }
    *id = atoi(t + 2);
    t = strchr(t, '\n');
    return t ? k : 0;
}

/* A picture goes the same way, as "Log 2/7 #123456 p" and its pieces as text, so that a
 * PhantomOS which does not know it shows one line for it as well. Here the message is only
 * "Log 1/7 #123456 p"; the picture is in a file. */
static int arena_picture(const char *t, int *of, int *id)
{
    int k = arena_part(t, of, id);
    const char *end = k ? strchr(t, '\n') : NULL;

    return end && end - t > 2 && !strncmp(end - 2, " p", 2) && *id > 0 ? k : 0;
}

static int arena_unread(const char *who) /* NULL: from all */
{
    int i, n = 0;

    for (i = 0; i < arena.mails; i++) {
        n += arena.mail[i].state == MAIL_NEW && (!who || !arena_compare(who, arena.mail[i].who));
    }
    return n;
}

static unsigned int arena_sum(unsigned int sum, const char *p)
{
    for (; *p; p++) {
        sum = sum * 33 + (unsigned char)(*p >= 'A' && *p <= 'Z' ? *p + 32 : *p);
    }
    return sum;
}

static const char *arena_file(void)
{
    static char path[sizeof ARENA_DIR + 16];

    snprintf(path, sizeof path, ARENA_DIR "%x.txt", arena_sum(5381, arena.name));
    return path;
}

/* share.h's: the files that go from phone to phone */
static int share_heard(const char *who, const char *t);
static void share_receipt(const char *state);
static void share_work(void);
static void share_cut(void);
static void share_forget(const Mail *m);

/* --- pictures: each is a file as small.h makes it, or .new while pieces are missing --- */

static ArenaPicture pic_in, pic_out;
static int pic_changed;              /* pic_in has more than its file */
static int pic_asked;                /* so often for the rest of it */
static unsigned int pic_since;       /* the last piece came */
static char pic_state[ARENA_PIECES]; /* of pic_out: 0 waits, 1 went, 2 is there */
static int pic_ids[ARENA_PIECES];    /* as which message */
static int pic_kept;                 /* some of it waits at the server */

static const char *arena_pic_file(const char *who, int mine, int id, int whole)
{
    static char path[sizeof ARENA_DIR + 32];

    snprintf(path, sizeof path, ARENA_DIR "%x%c%d.%s", arena_sum(arena_sum(5381, arena.name), who), mine ? 's' : 'r', id, whole ? "pic" : "new");
    return path;
}

static int arena_pic_write(const char *path, const void *from, int n)
{
    static Store s;
    const char *b = (const char *)from;

    if (store_begin(&s)) {
        return -1;
    }
    mkdir(ARENA_DIR, 0755);
    while (n--) {
        store_char(&s, *b++);
    }
    return store_end(&s, path, NULL);
}

static int arena_pic_read(const char *path, void *b, int max)
{
    int fd = open(path, O_RDONLY), n = fd < 0 ? -1 : (int)read(fd, b, (size_t)max);

    if (fd >= 0) {
        close(fd);
    }
    return n;
}

static void arena_pic_delete(const Mail *m)
{
    int of, id, i, mine = m->state < MAIL_NEW;

    if (!arena_picture(m->text, &of, &id)) {
        share_forget(m);
        return;
    }
    if (!mine && pic_in.id == id && !arena_compare(pic_in.who, m->who)) {
        pic_in.id = pic_changed = 0;
    }
    for (i = 0; i < 2; i++) {
        const char *path = arena_pic_file(m->who, mine, id, i);

        if (!access(path, F_OK) && !store_writable(1)) {
            unlink(path);
            store_writable(0);
        }
    }
}

static Mail *arena_pic_mail(const char *who, int mine, int id)
{
    int i, of, is;

    for (i = arena.mails - 1; i >= 0; i--) {
        Mail *m = &arena.mail[i];

        if ((m->state < MAIL_NEW) == mine && arena_picture(m->text, &of, &is) && is == id && !arena_compare(who, m->who)) {
            return m;
        }
    }
    return NULL;
}

/* What there is of pic_in, for the time when the rest comes */
static void arena_pic_keep(void)
{
    if (pic_in.id && pic_changed) {
        pic_changed = arena_pic_write(arena_pic_file(pic_in.who, 0, pic_in.id, 0), &pic_in, (int)sizeof pic_in) != 0;
    }
}

/* How much of it is here or has gone, in percent; 100 also if nothing says so */
static int arena_percent(const Mail *m)
{
    int of, id, i, n = 0, mine = m->state < MAIL_NEW;
    const ArenaPicture *p = mine ? &pic_out : &pic_in;

    if (!arena_picture(m->text, &of, &id)) {
        return 100;
    }
    if (p->id != id || arena_compare(p->who, m->who)) {
        return mine ? 0 : access(arena_pic_file(m->who, 0, id, 1), F_OK) ? 0
                                                                         : 100;
    }
    for (i = 0; i < p->of; i++) {
        n += mine ? pic_state[i] == 2 : p->size[i] != 0;
    }
    return n * 100 / p->of;
}

/* Makes pic_in this one, with what its file has of it */
static void arena_pic_open(const char *who, int of, int id)
{
    int i;

    if (pic_in.id == id && !arena_compare(pic_in.who, who)) {
        return;
    }
    arena_pic_keep();
    i = arena_pic_read(arena_pic_file(who, 0, id, 0), &pic_in, (int)sizeof pic_in);
    if (i != (int)sizeof pic_in || pic_in.id != id || pic_in.of != of) {
        memset(&pic_in, 0, sizeof pic_in);
    }
    for (i = 0; i < ARENA_PIECES; i++) {
        pic_in.size[i] = pic_in.size[i] > ARENA_PIECE ? 0 : pic_in.size[i];
    }
    strlcpy(pic_in.who, who, sizeof pic_in.who);
    pic_in.id = id;
    pic_in.of = of;
    pic_changed = pic_asked = 0;
    pic_since = ng_ms();
}

/* A piece has come: 1 if it is the first of its picture */
static int arena_piece(const char *who, const char *t, int k, int of, int id)
{
    const char *path;
    int n, i, all = 0;

    if (of > ARENA_PIECES) {
        return 0;
    }
    if (!access(arena_pic_file(who, 0, id, 1), F_OK)) {
        return !arena_pic_mail(who, 0, id); /* it came twice: its sender did not hear that it was here */
    }
    arena_pic_open(who, of, id);
    t = strchr(t, '\n') + 1;
    if (of != pic_in.of) {
        return 0;
    }
    n = small_from_text(pic_in.b + (k - 1) * ARENA_PIECE, ARENA_PIECE, t);
    if (n > 0 && (n == ARENA_PIECE || k == of)) {
        pic_in.size[k - 1] = (unsigned short)n;
        pic_changed = 1;
        pic_asked = 0;
        pic_since = ng_ms();
    }
    for (i = n = 0; i < of; i++) {
        n += pic_in.size[i] != 0;
        all += pic_in.size[i];
    }
    if (n == of && !arena_pic_write(arena_pic_file(who, 0, id, 1), pic_in.b, all)) {
        pic_changed = 0;
        path = arena_pic_file(who, 0, id, 0);
        if (!access(path, F_OK) && !store_writable(1)) {
            unlink(path);
            store_writable(0);
        }
    }
    arena.version++;
    return !arena_pic_mail(who, 0, id);
}

/* The picture of a message, as small.h has it: how many bytes, or 0 if not all of it is here */
static int arena_pic_get(const Mail *m, unsigned char *b, int max)
{
    int of, id, i, n = 0, mine = m->state < MAIL_NEW;

    if (!arena_picture(m->text, &of, &id)) {
        return 0;
    }
    if (!mine && pic_in.id == id && !arena_compare(pic_in.who, m->who)) { /* also without a card */
        for (i = 0; i < pic_in.of && pic_in.size[i]; i++) {
            n += pic_in.size[i];
        }
        if (i == pic_in.of && n <= max) {
            memcpy(b, pic_in.b, (size_t)n);
            return n;
        }
        return 0;
    }
    n = arena_pic_read(arena_pic_file(m->who, mine, id, 1), b, max);
    return n > 0 ? n : 0;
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
        arena_pic_delete(&arena.mail[0]);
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
        } else {
            arena_pic_delete(&arena.mail[i]);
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

/* A picture as small.h made it: 0, or -1 if the card does not take it */
static int arena_give(const char *who, const unsigned char *b, int n)
{
    char t[40];
    int id = (int)(ng_ms() % 900000) + 100000;

    if (arena_pic_write(arena_pic_file(who, 1, id, 1), b, n)) {
        return -1;
    }
    snprintf(t, sizeof t, "Log 1/%d #%d p\n", (n + ARENA_PIECE - 1) / ARENA_PIECE, id);
    arena_write(who, t);
    return 0;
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
    for (i = 0; i < ARENA_PIECES; i++) {
        pic_state[i] = pic_state[i] == 1 ? 0 : pic_state[i];
    }
    arena_pic_keep();
    share_cut();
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

static void arena_became(Mail *m, MailState state)
{
    m->state = (unsigned char)state;
    arena.became = state;
    strcpy(arena.from, m->who);
    arena.went++;
    arena.unsaved = 1;
    arena.version++;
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

/* One that is to go: into pic_out */
static int arena_pic_load(const char *who, int id)
{
    int i, n = arena_pic_read(arena_pic_file(who, 1, id, 1), pic_out.b, (int)sizeof pic_out.b);

    pic_out.id = 0;
    if (n <= 0) {
        return 0;
    }
    strlcpy(pic_out.who, who, sizeof pic_out.who);
    pic_out.id = id;
    pic_out.of = (n + ARENA_PIECE - 1) / ARENA_PIECE;
    for (i = 0; i < pic_out.of; i++, n -= ARENA_PIECE) {
        pic_out.size[i] = (unsigned short)(n < ARENA_PIECE ? n : ARENA_PIECE);
        pic_state[i] = 0;
    }
    pic_kept = 0;
    return 1;
}

/* What goes while a connection breaks can be lost, although the server takes it for
 * delivered. So the phone that waits for the rest asks for it, with "Log 1/1 #123456 r" and
 * the numbers of the pieces. */
static void arena_ask(void)
{
    char b[600];
    int i, n = 0;

    for (i = 0; i < pic_in.of; i++) {
        n += !pic_in.size[i];
    }
    if (!pic_in.id || !n || pic_asked >= 7 || ng_ms() - pic_since < 8000u << pic_asked || ng_ms() - arena.since < 8000 || !arena_is_online(pic_in.who)) {
        return;
    }
    arena.next_id = arena.next_id < 10 ? 10 : arena.next_id + 1;
    snprintf(b, sizeof b, "<iq type='set' id='%d' to='", arena.next_id);
    arena_put(b, sizeof b, pic_in.who);
    n = (int)strlen(b);
    snprintf(b + n, sizeof b - (size_t)n, "@ngage-auth'><message xmlns='phantomlink:message'><body>Log 1/1 #%d r\n", pic_in.id);
    for (i = 0; i < pic_in.of; i++) {
        if (!pic_in.size[i]) {
            n = (int)strlen(b);
            snprintf(b + n, sizeof b - (size_t)n, "%d ", i + 1);
        }
    }
    strlcat(b, "</body></message></iq>", sizeof b);
    if (arena_send(b)) {
        pic_asked++;
        pic_since = ng_ms();
    }
}

/* Somebody asks: 1 if this was such a message */
static int arena_asked(const char *who, const char *t)
{
    int of, id, k = arena_part(t, &of, &id), i;
    const char *p = k ? strchr(t, '\n') : NULL;
    Mail *m, *busy;

    if (!p || p - t < 3 || strncmp(p - 2, " r", 2)) {
        return 0;
    }
    m = arena_pic_mail(who, 1, id);
    busy = pic_out.id ? arena_pic_mail(pic_out.who, 1, pic_out.id) : NULL;
    if (!m || m->state == MAIL_WAITS || (busy && busy->state == MAIL_WAITS) || !arena_pic_load(who, id)) {
        return 1; /* it is on its way anyway, or they ask again */
    }
    for (i = 0; i < pic_out.of; i++) {
        pic_state[i] = 2;
    }
    while (*p) {
        for (; *p && (*p < '0' || *p > '9'); p++) {
        }
        i = atoi(p);
        if (i >= 1 && i <= pic_out.of) {
            pic_state[i - 1] = 0;
            m->state = MAIL_WAITS;
        }
        for (; *p >= '0' && *p <= '9'; p++) {
        }
    }
    arena.version++;
    return 1;
}

/* A picture: a few pieces at a time, so that other messages do not wait for all of it. 0 if
 * it cannot be read. */
static int arena_post_picture(const Mail *m)
{
    static char b[ARENA_PIECE / 4 * 5 + 400];
    int of, id, i, n, fly = 0;

    arena_picture(m->text, &of, &id);
    if (pic_out.id != id || arena_compare(pic_out.who, m->who)) {
        if (pic_out.id && arena_pic_mail(pic_out.who, 1, pic_out.id) && arena_pic_mail(pic_out.who, 1, pic_out.id)->state == MAIL_WAITS) {
            return 1; /* one after the other */
        }
        if (!arena_pic_load(m->who, id)) {
            return 0;
        }
    }
    for (i = 0; i < pic_out.of; i++) {
        fly += pic_state[i] == 1;
    }
    for (i = 0; i < pic_out.of && fly < ARENA_FLY; i++) {
        if (pic_state[i]) {
            continue;
        }
        pic_ids[i] = arena.next_id = arena.next_id < 10 ? 10 : arena.next_id + 1;
        snprintf(b, sizeof b, "<iq type='set' id='%d' to='", pic_ids[i]);
        arena_put(b, sizeof b, m->who);
        n = (int)strlen(b);
        snprintf(b + n, sizeof b - (size_t)n, "@ngage-auth'><message xmlns='phantomlink:message'><body>Log %d/%d #%d p\n", i + 1, pic_out.of, id);
        small_to_text(b + strlen(b), pic_out.b + i * ARENA_PIECE, pic_out.size[i]);
        strlcat(b, "</body></message></iq>", sizeof b);
        if (!arena_send(b)) {
            break;
        }
        pic_state[i] = 1;
        fly++;
    }
    return 1;
}

/* Sends what waits */
static void arena_post(void)
{
    static char b[6 * 3 * ARENA_WRITE + 500], utf[3 * ARENA_TEXT + 1];
    int i, of, id;

    for (i = 0; i < arena.mails; i++) {
        Mail *m = &arena.mail[i];

        if (m->state != MAIL_WAITS) {
            continue;
        }
        if (arena_picture(m->text, &of, &id)) {
            if (!arena_post_picture(m)) {
                arena_became(m, MAIL_FAILED);
            }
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

/* cable.h's: a message that is the link cable's, and the server's answer to one */
static int cable_heard(const char *who, const char *t);
static void cable_receipt(const char *state);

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
    arena.trouble = arena.tries = pic_asked = 0;
    arena_enter(ARENA_ONLINE);
    if (!arena_send("<presence/>") || !arena_list(0)) {
        arena_end(TUNNEL_CUT);
    }
}

static void arena_receipt(const char *state)
{
    MailState is = !strcmp(state, "delivered") ? MAIL_DELIVERED : !strcmp(state, "kept") ? MAIL_KEPT
                                                                                         : MAIL_FAILED;
    int i, of, id, there = 0;

    if (arena.id == 5) {
        cable_receipt(state);
        return;
    }
    if (arena.id == 6) {
        share_receipt(state);
        return;
    }
    for (i = 0; pic_out.id && i < pic_out.of && (pic_state[i] != 1 || pic_ids[i] != arena.id); i++) {
    }
    if (pic_out.id && i < pic_out.of) {
        Mail *m = arena_pic_mail(pic_out.who, 1, pic_out.id);

        pic_state[i] = 2;
        pic_kept |= is == MAIL_KEPT;
        for (i = 0; i < pic_out.of; i++) {
            there += pic_state[i] == 2;
        }
        if (is == MAIL_FAILED || there == pic_out.of) {
            pic_out.id = 0;
            if (m) {
                arena_became(m, is == MAIL_FAILED ? is : pic_kept ? MAIL_KEPT
                                                                  : is);
            }
        }
        arena.version++;
        return;
    }

    for (i = 0; i < arena.mails; i++) {
        Mail *m = &arena.mail[i];

        if (m->state == MAIL_SENT && m->id == arena.id) {
            if (!arena_part(m->text, &of, &id) || arena_part(m->text, &of, &id) == of) { /* one notice for a log */
                arena_became(m, is);
            }
            m->state = (unsigned char)is;
            arena.unsaved = 1;
            arena.version++;
        }
    }
}

static void arena_arrived(void)
{
    Mail *m;
    Date d;
    int of, id, k;

    arena.body[arena.body_n] = 0;
    if (!arena.sender[0] || !arena.body_n) {
        return;
    }
    arena_unescape(arena.body);
    text_from_utf8(arena.body);
    if (arena_asked(arena.sender, arena.body)) {
        return;
    }
    if (cable_heard(arena.sender, arena.body) || share_heard(arena.sender, arena.body)) {
        return;
    }
    k = arena_picture(arena.body, &of, &id);
    if (k) {
        if (!arena_piece(arena.sender, arena.body, k, of, id)) {
            return;
        }
        snprintf(arena.body, sizeof arena.body, "Log 1/%d #%d p\n", of, id);
    }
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

        s = arena_attribute(tag, "name");
        pic_asked = online && !arena_compare(s, pic_in.who) ? 0 : pic_asked; /* back again */
        arena_member(s, online);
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
    if (pic_changed && ng_ms() - pic_since > 5000) { /* the rest may come another day */
        arena_pic_keep();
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
            arena_ask();
            share_work();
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

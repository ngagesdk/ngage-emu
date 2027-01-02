/* Apps and games from phone to phone, through Arena. One phone offers a file (offer.h), and
 * nothing of it goes before the owner of the other one has agreed. That phone then asks for
 * the pieces, so what got lost is asked for again, and a file that came halfway goes on from
 * there. The server only passes them on, and both phones have to be online:
 *
 *   Log 1/1 #123456 g   "12 24", what it wants: from piece 12 up to 24; with " n" from there anew
 *   Log 1/1 #123456 d   the number of a piece, and on the next line the piece as text (small.h)
 *   Log 1/1 #123456 e   the file is not there any more
 *
 * The packed file is in nglinux/arena: .out with the one who offers it, .in with the other. */
#ifndef SHARE_H
#define SHARE_H

#include "arena.h"
#include "offer.h"
#include "pack.h"
#include "pksave.h"

#define SHARE_PIECE  ARENA_PIECE /* bytes: 920 letters, as the server takes 960 in a message */
#define SHARE_FLY    16          /* pieces that are asked for and not here yet */
#define SHARE_BUF    (32 * SHARE_PIECE)
#define SHARE_WAIT   6000 /* ms for a piece */
#define SHARE_TRIES  10
#define SHARE_ANSWER 6 /* arena.id of these messages */

typedef enum
{
    SHARE_FINE,
    SHARE_GONE,   /* with the other one */
    SHARE_SILENT, /* no answer */
    SHARE_CARD,   /* full, or cannot be written */
    SHARE_BROKEN,
    SHARE_MEMORY,
    SHARE_CANCEL
} ShareError;

static struct
{
    char who[ARENA_NAME + 1];
    int id, next, until, packed, open, fd;
    unsigned int since;
} share_out;

static struct
{
    char who[ARENA_NAME + 1];
    Offer o;
    int on, have, asked, n, tries, done; /* asked 0: from "have" anew; n bytes are in b; done: tell it */
    ShareError error;
    unsigned int since;
    unsigned char b[SHARE_BUF];
} share_in;

static const char *share_file(const char *who, int mine, int id)
{
    static char path[sizeof ARENA_DIR + 32];

    snprintf(path, sizeof path, ARENA_DIR "%x%c%d.%s", arena_sum(arena_sum(5381, arena.name), who), mine ? 's' : 'r', id, mine ? "out" : "in");
    return path;
}

static int share_size(const char *path)
{
    struct stat st;

    return stat(path, &st) ? -1 : (int)st.st_size;
}

static void share_unlink(const char *path)
{
    if (!access(path, F_OK) && !store_writable(1)) {
        unlink(path);
        store_writable(0);
    }
}

static int share_say(const char *who, int id, char what, const char *rest)
{
    static char b[SHARE_PIECE / 4 * 5 + 400];
    int n;

    snprintf(b, sizeof b, "<iq type='set' id='%d' to='", SHARE_ANSWER);
    arena_put(b, sizeof b, who);
    n = (int)strlen(b);
    snprintf(b + n, sizeof b - (size_t)n, "@ngage-auth'><message xmlns='phantomlink:message'><body>Log 1/1 #%d %c\n", id, what);
    strlcat(b, rest, sizeof b);
    strlcat(b, "</body></message></iq>", sizeof b);
    return arena_send(b);
}

/* --- the one who offers it --- */

static void share_out_end(void)
{
    if (share_out.open) {
        close(share_out.fd);
        share_out.open = 0;
    }
}

/* Only what was offered to this user is there for them. */
static int share_offered(const char *who, int id)
{
    Offer o;
    int i;

    for (i = 0; i < arena.mails; i++) {
        const Mail *m = &arena.mail[i];

        if (m->state < MAIL_NEW && !arena_compare(m->who, who) && offer_read(&o, m->text) && o.id == id) {
            return 1;
        }
    }
    return 0;
}

static void share_wanted(const char *who, int id, const char *t)
{
    int from = offer_number(&t, OFFER_MOST / SHARE_PIECE + 1, ' '), until = from < 0 ? -1 : atoi(t), of, same;
    const char *path;

    same = share_out.open && share_out.id == id && !arena_compare(share_out.who, who);
    if (from < 0 || until < from || (share_out.open && !same && ng_ms() - share_out.since < 10000)) {
        return; /* one after the other: they ask again */
    }
    if (!same) {
        share_out_end();
        path = share_file(who, 1, id);
        share_out.packed = share_offered(who, id) ? share_size(path) : -1;
        share_out.fd = share_out.packed > 0 ? open(path, O_RDONLY) : -1;
        if (share_out.fd < 0) {
            share_say(who, id, 'e', "");
            return;
        }
        strlcpy(share_out.who, who, sizeof share_out.who);
        share_out.id = id;
        share_out.open = 1;
    }
    of = (share_out.packed + SHARE_PIECE - 1) / SHARE_PIECE;
    if (!same || strchr(t, 'n')) {
        share_out.next = from;
    }
    share_out.until = until < of ? until : of;
    if (share_out.until > share_out.next + 2 * SHARE_FLY) {
        share_out.until = share_out.next + 2 * SHARE_FLY;
    }
    share_out.since = ng_ms();
    if (from >= of) { /* they have all of it */
        share_out_end();
    }
}

static void share_give(void)
{
    static unsigned char b[SHARE_PIECE];
    static char t[SHARE_PIECE / 4 * 5 + 20];
    int n, most = 4; /* at once: the page is not to stand still */

    while (share_out.open && share_out.next < share_out.until && most--) {
        n = lseek(share_out.fd, (off_t)share_out.next * SHARE_PIECE, SEEK_SET) < 0 ? -1 : (int)read(share_out.fd, b, sizeof b);
        if (n <= 0) {
            share_say(share_out.who, share_out.id, 'e', "");
            share_out_end();
            return;
        }
        snprintf(t, sizeof t, "%d\n", share_out.next);
        small_to_text(t + strlen(t), b, n);
        if (!share_say(share_out.who, share_out.id, 'd', t)) {
            return; /* the bridge has enough for now */
        }
        share_out.next++;
        share_out.since = ng_ms();
    }
    if (share_out.open && ng_ms() - share_out.since > 30000) {
        share_out_end();
    }
}

/* --- the one who gets it --- */

static int share_pieces(void) { return (share_in.o.packed + SHARE_PIECE - 1) / SHARE_PIECE; }

static int share_is(const char *who, int id) { return share_in.o.id == id && !arena_compare(share_in.who, who); }

static void share_stop(ShareError why)
{
    share_in.on = 0;
    share_in.error = why;
    arena.version++;
}

/* What has come goes to the card, some of it at a time */
static int share_keep(void)
{
    const char *path = share_file(share_in.who, 0, share_in.o.id);
    int fd, ok;

    if (!share_in.n) {
        return 1;
    }
    if (store_writable(1)) {
        return 0;
    }
    mkdir(ARENA_DIR, 0755);
    fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    ok = fd >= 0 && write(fd, share_in.b, (size_t)share_in.n) == share_in.n && !fsync(fd);
    if (fd >= 0) {
        close(fd);
    }
    store_writable(0);
    share_in.n = 0;
    return ok;
}

/* The owner has agreed: begins, or goes on with what is on the card */
static void share_get(const char *who, const Offer *o)
{
    int n;

    if (share_in.on) {
        share_keep();
    }
    strlcpy(share_in.who, who, sizeof share_in.who);
    share_in.o = *o;
    share_in.n = share_in.asked = share_in.tries = share_in.done = 0;
    share_in.error = SHARE_FINE;
    share_in.since = ng_ms();
    n = share_size(share_file(who, 0, o->id));
    if (n > 0 && (n > o->packed || (n < o->packed && n % SHARE_PIECE))) { /* a write that failed */
        share_unlink(share_file(who, 0, o->id));
        n = 0;
    }
    share_in.have = n > 0 ? (n + SHARE_PIECE - 1) / SHARE_PIECE : 0;
    share_in.on = share_in.have < share_pieces();
    share_in.done = !share_in.on;
    arena.version++;
}

/* All of it is on the card, or how much is here in percent. */
static int share_percent(const char *who, const Offer *o)
{
    int n = share_is(who, o->id) && share_in.on ? share_in.have * SHARE_PIECE : share_size(share_file(who, 0, o->id));

    return n <= 0 ? 0 : n >= o->packed ? share_is(who, o->id) && share_in.on ? 99 : 100
                                       : n / 1024 * 100 / (o->packed / 1024 + 1);
}

static void share_piece(const char *t)
{
    int k = offer_number(&t, OFFER_MOST / SHARE_PIECE, '\n'), want = share_in.o.packed - share_in.have * SHARE_PIECE, n;
    unsigned char b[SHARE_PIECE];

    if (k != share_in.have) {
        return; /* one before it was lost: after some time it asks from there anew */
    }
    want = want < SHARE_PIECE ? want : SHARE_PIECE;
    n = small_from_text(b, sizeof b, t);
    if (n < want || n > want + 3) {
        return;
    }
    memcpy(share_in.b + share_in.n, b, (size_t)want);
    share_in.n += want;
    share_in.have++;
    share_in.tries = 0;
    share_in.since = ng_ms();
    if (share_in.have == share_pieces() || share_in.n + SHARE_PIECE > SHARE_BUF) {
        if (!share_keep()) {
            share_stop(SHARE_CARD);
            return;
        }
    }
    if (share_in.have == share_pieces()) {
        share_in.done = 1;
        share_stop(SHARE_FINE);
    }
    arena.version++;
}

static void share_ask(void)
{
    char t[40];
    int until, of = share_pieces();

    if (!share_in.on && !share_in.done) {
        return;
    }
    if (share_in.done == 1) { /* the other one can close it */
        snprintf(t, sizeof t, "%d %d", of, of);
        share_in.done += share_say(share_in.who, share_in.o.id, 'g', t);
    }
    if (!share_in.on || !arena_is_online(share_in.who)) {
        share_in.since = ng_ms();
        share_in.asked = 0;
        return;
    }
    if (share_in.asked && ng_ms() - share_in.since > SHARE_WAIT) {
        share_in.asked = 0;
        if (++share_in.tries == SHARE_TRIES) {
            share_keep();
            share_stop(SHARE_SILENT);
            return;
        }
    }
    until = share_in.have + SHARE_FLY < of ? share_in.have + SHARE_FLY : of;
    if (!share_in.asked || (share_in.asked < of && share_in.asked - share_in.have <= SHARE_FLY / 2)) {
        snprintf(t, sizeof t, share_in.asked ? "%d %d" : "%d %d n", share_in.have, until);
        if (share_say(share_in.who, share_in.o.id, 'g', t)) {
            share_in.since = share_in.asked ? share_in.since : ng_ms();
            share_in.asked = until;
        }
    }
}

/* --- what arena.h calls --- */

static int share_heard(const char *who, const char *t)
{
    const char *end = strchr(t, '\n');
    int of, id;

    if (!end || arena_part(t, &of, &id) != 1 || of != 1 || end - t < 3 || end[-2] != ' ' || !strchr("gde", end[-1])) {
        return 0;
    }
    if (arena.stamp) { /* it waited at the server: too old */
        return 1;
    }
    if (end[-1] == 'g') {
        share_wanted(who, id, end + 1);
    } else if (share_in.on && share_is(who, id)) {
        if (end[-1] == 'd') {
            share_piece(end + 1);
        } else {
            share_keep();
            share_stop(SHARE_GONE);
        }
    }
    return 1;
}

/* A piece that did not arrive: the other one is not online any more. */
static void share_receipt(const char *state)
{
    if (strcmp(state, "delivered")) {
        share_out_end();
    }
}

static void share_work(void)
{
    share_give();
    share_ask();
}

static void share_cut(void)
{
    share_out_end();
    share_in.asked = 0;
    share_in.since = ng_ms();
}

static int share_busy(void) { return share_in.on || share_out.open; }

static void share_forget(const Mail *m)
{
    Offer o;
    int mine = m->state < MAIL_NEW;

    if (!offer_read(&o, m->text)) {
        return;
    }
    if (mine && share_out.open && share_out.id == o.id && !arena_compare(share_out.who, m->who)) {
        share_out_end();
    }
    if (!mine && share_is(m->who, o.id)) {
        share_in.on = share_in.done = share_in.n = share_in.o.id = 0;
    }
    share_unlink(share_file(m->who, mine, o.id));
}

/* --- packing and unpacking --- */

typedef struct ShareWork
{
    Pack pack; /* or what inflate.h needs, in its place */
    int from, to, size, n, whole, stop;
    unsigned int crc;
    int (*step)(int percent); /* 1 to stop */
} ShareWork;

static int share_pack_get(void *with, unsigned char *to, int n)
{
    ShareWork *w = (ShareWork *)with;
    int k = w->stop ? 0 : (int)read(w->from, to, (size_t)n);

    if (k <= 0) {
        w->stop |= k < 0 ? SHARE_BROKEN : 0;
        return 0;
    }
    w->crc = pk_crc_more(w->crc, to, k);
    w->n += k;
    if (w->step(w->n / 1024 * 100 / (w->whole / 1024 + 1))) {
        w->stop = SHARE_CANCEL;
    }
    return k;
}

static int share_pack_put(void *with, const unsigned char *from, int n)
{
    ShareWork *w = (ShareWork *)with;

    w->size += n;
    if (!w->stop && write(w->to, from, (size_t)n) != n) {
        w->stop = SHARE_CARD;
    }
    return !w->stop;
}

/* The file at path as .out for somebody: fills in the sizes, the CRC and flat */
static ShareError share_pack(const char *path, const char *who, Offer *o, int (*step)(int percent))
{
    static unsigned char b[8192];
    ShareWork *w = calloc(1, sizeof *w);
    const char *to = share_file(who, 1, o->id);
    int n, error;

    if (!w) {
        return SHARE_MEMORY;
    }
    w->step = step;
    w->from = open(path, O_RDONLY);
    w->whole = share_size(path);
    if (w->from < 0 || w->whole <= 0 || w->whole > OFFER_MOST) {
        if (w->from >= 0) {
            close(w->from);
        }
        free(w);
        return SHARE_BROKEN;
    }
    if (store_writable(1)) {
        close(w->from);
        free(w);
        return SHARE_CARD;
    }
    mkdir(ARENA_DIR, 0755);
    w->to = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    w->stop = w->to < 0 ? SHARE_CARD : SHARE_FINE;
    w->pack.get = share_pack_get;
    w->pack.put = share_pack_put;
    w->pack.with = w;
    if (!w->stop && !pack_all(&w->pack) && !w->stop) {
        w->stop = SHARE_BROKEN;
    }
    o->flat = !w->stop && w->size >= w->whole; /* packed already, as most of a .jar is */
    if (o->flat) {
        w->size = 0;
        close(w->to);
        w->to = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (w->to < 0 || lseek(w->from, 0, SEEK_SET) < 0) {
            w->stop = SHARE_CARD;
        }
        while (!w->stop && (n = (int)read(w->from, b, sizeof b)) > 0) {
            share_pack_put(w, b, n);
        }
    }
    if (!w->stop && w->n != w->whole) {
        w->stop = SHARE_BROKEN;
    }
    if (w->to >= 0) {
        w->stop = fsync(w->to) && !w->stop ? SHARE_CARD : w->stop;
        close(w->to);
    }
    close(w->from);
    if (w->stop) {
        store_writable(1);
        unlink(to);
    }
    store_writable(0);
    o->packed = w->size;
    o->whole = w->whole;
    o->crc = w->crc;
    error = w->stop;
    free(w);
    return (ShareError)error;
}

typedef struct ShareOpen
{
    PkBits bits;
    int from, to, n, whole, stop;
    unsigned int crc;
    int (*step)(int percent);
    unsigned char in[8192], out[2 * PK_WINDOW];
} ShareOpen;

static ShareOpen *share_now; /* for the two functions that inflate.h calls */

static int share_more(PkBits *b)
{
    int n = (int)read(share_now->from, share_now->in, sizeof share_now->in);

    b->in_at = 0;
    b->in_n = n > 0 ? n : 0;
    return n > 0;
}

static int share_put(const unsigned char *b, int n)
{
    ShareOpen *w = share_now;

    if (n > w->whole - w->n) { /* more than it says: before the card is full of it */
        w->stop = SHARE_BROKEN;
    } else if (write(w->to, b, (size_t)n) != n) {
        w->stop = SHARE_CARD;
    }
    w->crc = pk_crc_more(w->crc, b, n);
    w->n += n;
    w->step(w->n / 1024 * 100 / (w->whole / 1024 + 1));
    return !w->stop;
}

static int share_room(PkBits *b)
{
    int n = b->out_at - PK_WINDOW;

    if (!share_put(b->out + PK_WINDOW, n)) {
        return 0;
    }
    memmove(b->out, b->out + n, PK_WINDOW);
    b->out_at = PK_WINDOW;
    return 1;
}

/* The .in of this offer as the file "to", which is there only if all of it is right. The card
 * is writable then. */
static ShareError share_unpack(const char *who, const Offer *o, const char *to, int (*step)(int percent))
{
    ShareOpen *w = calloc(1, sizeof *w);
    int n, error;

    if (!w) {
        return SHARE_MEMORY;
    }
    share_now = w;
    w->step = step;
    w->whole = o->whole;
    w->from = open(share_file(who, 0, o->id), O_RDONLY);
    w->to = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0755);
    w->stop = w->from < 0 ? SHARE_BROKEN : w->to < 0 ? SHARE_CARD
                                                     : SHARE_FINE;
    if (o->flat) {
        while (!w->stop && (n = (int)read(w->from, w->in, sizeof w->in)) > 0) {
            share_put(w->in, n);
        }
    } else if (!w->stop) {
        w->bits.in = w->in;
        w->bits.out = w->out; /* the first half is the window, empty at first */
        w->bits.out_n = sizeof w->out;
        w->bits.out_at = PK_WINDOW;
        w->bits.more = share_more;
        w->bits.room = share_room;
        if (!pk_inflate_all(&w->bits)) {
            w->stop = w->stop ? w->stop : SHARE_BROKEN;
        } else if (w->bits.out_at > PK_WINDOW) {
            share_put(w->out + PK_WINDOW, w->bits.out_at - PK_WINDOW);
        }
    }
    if (!w->stop && (w->n != o->whole || w->crc != o->crc)) {
        w->stop = SHARE_BROKEN;
    }
    if (w->from >= 0) {
        close(w->from);
    }
    if (w->to >= 0) {
        w->stop = fsync(w->to) && !w->stop ? SHARE_CARD : w->stop;
        close(w->to);
    }
    if (w->stop) {
        unlink(to);
    }
    error = w->stop;
    share_now = NULL;
    free(w);
    return (ShareError)error;
}

#endif

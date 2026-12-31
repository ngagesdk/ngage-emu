/* For the computer that builds: patches from one system to the next, for updates that
 * need not send all of it (ui/delta.h has the format), and the kernel's gzip.
 *
 *   patch make OLD NEW PATCH      nothing is written if the phone could not use it
 *   patch apply OLD PATCH NEW     what a phone does
 *   patch -n -f -9 < IN > OUT     instead of gzip, with ui/pack.h
 */
#include <stdio.h>

#include "../ui/delta.h"

typedef struct Image
{
    unsigned char *b, *plain; /* as delta_unpack() writes it, but new ones without gzip's head */
    int n, gzip, whole, behind, plain_n;
    unsigned int crc;
} Image;

typedef struct Out
{
    unsigned char *b;
    int n, room, at;
} Out;

static Delta sums;

static int fail(const char *what)
{
    fprintf(stderr, "patch: %s\n", what);
    exit(1);
}

static void add(Out *o, const void *b, int n)
{
    if (o->n + n > o->room) {
        o->room = 2 * (o->n + n);
        o->b = realloc(o->b, (size_t)o->room);
        if (!o->b) {
            fail("no memory");
        }
    }
    memcpy(o->b + o->n, b, (size_t)n);
    o->n += n;
}

static void add_word(Out *o, unsigned int v)
{
    const unsigned char b[4] = { (unsigned char)v, (unsigned char)(v >> 8), (unsigned char)(v >> 16), (unsigned char)(v >> 24) };

    add(o, b, 4);
}

static void add_number(Out *o, int v)
{
    unsigned char b;

    do {
        b = (unsigned char)((v & 127) | (v > 127 ? 128 : 0));
        add(o, &b, 1);
        v >>= 7;
    } while (v);
}

static int out_get(void *with, unsigned char *to, int n)
{
    Out *o = with;

    n = n < o->n - o->at ? n : o->n - o->at;
    if (n) {
        memcpy(to, o->b + o->at, (size_t)n);
    }
    o->at += n;
    return n;
}

static int out_put(void *with, const unsigned char *from, int n)
{
    add((Out *)with + 1, from, n);
    return 1;
}

static void add_packed(Out *to, const Out *part)
{
    static Pack p;
    Out io[2] = { *part, { NULL, 0, 0, 0 } };

    memset(&p, 0, sizeof p);
    p.get = out_get;
    p.put = out_put;
    p.with = io;
    io[0].at = 0;
    pack_all(&p);
    add(to, io[1].b, io[1].n);
    free(io[1].b);
}

/* Where the kernel in it begins and ends, and all of it unpacked */
static Image image_of(const char *path, int with_head)
{
    static const unsigned char gzip[3] = { 0x1f, 0x8b, 8 };
    Image m;
    FILE *f = fopen(path, "rb");
    PkBits bits;

    memset(&m, 0, sizeof m);
    m.b = malloc(DELTA_MOST);
    m.plain = malloc(DELTA_MOST);
    if (!f || !m.b || !m.plain) {
        fail(path);
    }
    m.n = (int)fread(m.b, 1, DELTA_MOST, f);
    fclose(f);
    m.crc = delta_crc(&sums, 0, m.b, m.n);
    while (m.gzip + 18 < m.n && (memcmp(m.b + m.gzip, gzip, 3) || m.b[m.gzip + 3])) {
        m.gzip++;
    }
    if (m.gzip + 18 >= m.n) {
        fail("no gzip in the image");
    }
    m.plain_n = m.gzip + (with_head ? 10 : 0);
    memcpy(m.plain, m.b, (size_t)m.plain_n);
    memset(&bits, 0, sizeof bits);
    bits.in = m.b + m.gzip + 10;
    bits.in_n = m.n - m.gzip - 10;
    bits.out = m.plain + m.plain_n;
    bits.out_n = DELTA_MOST - m.plain_n - m.n;
    if (!pk_inflate_all(&bits)) {
        fail("the image is damaged");
    }
    m.whole = bits.out_at;
    m.plain_n += m.whole;
    m.behind = bits.in_n - bits.in_at;
    if (!with_head) { /* its checksum and length are made again */
        m.behind -= 8;
        bits.in_at += 8;
    }
    memcpy(m.plain + m.plain_n, bits.in + bits.in_at, (size_t)m.behind);
    m.plain_n += m.behind;
    return m;
}

#define SEED  8
#define TABLE (1 << 20)
#define TRIES 256

static int *first, *next;

static unsigned int seed(const unsigned char *p)
{
    unsigned int a = pk_get(p, 4), b = pk_get(p + 4, 4);

    return (a * 0x9e3779b1u ^ b * 0x85ebca6bu) >> 12;
}

/* The longest piece of the old one that is at new + at */
static int longest(const Image *o, const Image *n, int at, int *where)
{
    int best = 0, tries = TRIES, p, k, most;

    if (at + SEED > n->plain_n) {
        return 0;
    }
    for (p = first[seed(n->plain + at)]; p && tries--; p = next[p - 1]) {
        most = o->plain_n - (p - 1) < n->plain_n - at ? o->plain_n - (p - 1) : n->plain_n - at;
        if (best < most && o->plain[p - 1 + best] == n->plain[at + best]) {
            for (k = 0; k < most && o->plain[p - 1 + k] == n->plain[at + k]; k++) {
            }
            if (k > best) {
                best = k;
                *where = p - 1;
            }
        }
    }
    return best;
}

/* What is the same, and what is about the same: code whose addresses have moved. The
 * way of bsdiff (Colin Percival, "Naive differences of executable code"). */
static void compare(const Image *o, const Image *n, Out part[3])
{
    const unsigned char *a = o->plain, *b = n->plain;
    int at = 0, where = 0, length = 0, last = 0, last_where = 0, shift = 0, ended = 0, k, i, s, best, forward, back, score, scored, v;

    first = calloc(TABLE, sizeof *first);
    next = calloc((size_t)o->plain_n + 1, sizeof *next);
    if (!first || !next) {
        fail("no memory");
    }
    for (i = o->plain_n - SEED; i >= 0; i--) {
        next[i] = first[seed(a + i)];
        first[seed(a + i)] = i + 1;
    }
    while (at < n->plain_n) {
        score = 0;
        for (scored = at += length; at < n->plain_n; at++) {
            length = longest(o, n, at, &where);
            for (; scored < at + length; scored++) {
                score += scored + shift >= 0 && scored + shift < o->plain_n && a[scored + shift] == b[scored];
            }
            if ((length == score && length) || length > score + 8) {
                break;
            }
            score -= at < scored && at + shift >= 0 && at + shift < o->plain_n && a[at + shift] == b[at];
            scored = scored > at + 1 ? scored : at + 1;
        }
        if (length == score && at < n->plain_n) {
            continue;
        }
        /* as far as more than half stays the same, from the last one on and from this one back */
        for (i = s = best = forward = 0; last + i < at && last_where + i < o->plain_n;) {
            s += a[last_where + i] == b[last + i];
            i++;
            if (2 * s - i > 2 * best - forward) {
                best = s;
                forward = i;
            }
        }
        back = 0;
        if (at < n->plain_n) {
            for (s = best = 0, i = 1; at >= last + i && where >= i; i++) {
                s += a[where - i] == b[at - i];
                if (2 * s - i > 2 * best - back) {
                    best = s;
                    back = i;
                }
            }
        }
        if (last + forward > at - back) { /* both have it: where one is better than the other */
            k = last + forward - (at - back);
            for (i = s = best = v = 0; i < k; i++) {
                s += b[last + forward - k + i] == a[last_where + forward - k + i];
                s -= b[at - back + i] == a[where - back + i];
                if (s > best) {
                    best = s;
                    v = i + 1;
                }
            }
            forward += v - k;
            back -= v;
        }
        /* The step before this one ends here: what it takes of the old, then what is new.
         * The format has the new bytes first, so they go with the next one. */
        if (forward) {
            add_number(&part[0], forward);
            v = last_where - ended;
            add_number(&part[0], v < 0 ? (-v - 1) << 1 | 1 : v << 1);
            for (i = 0; i < forward; i += k) {
                for (k = 0; i + k < forward && a[last_where + i + k] == b[last + i + k]; k++) {
                }
                add_number(&part[0], k);
                i += k;
                for (k = 0; i + k < forward && a[last_where + i + k] != b[last + i + k]; k++) {
                    const unsigned char c = (unsigned char)(b[last + i + k] - a[last_where + i + k]);

                    add(&part[1], &c, 1);
                }
                add_number(&part[0], k);
            }
            ended = last_where + forward;
        } else {
            add_number(&part[0], 0);
            add_number(&part[0], 0);
        }
        add_number(&part[0], at - back - (last + forward));
        add(&part[2], b + last + forward, at - back - (last + forward));
        last = at - back;
        last_where = where - back;
        shift = where - at;
    }
    add_number(&part[0], 0);
    add_number(&part[0], 0);
}

static int make(char **name)
{
    static Out part[3], all, packed[3];
    Image o, n;
    char fresh[1100], plain[1100];
    FILE *f;
    int i;

    delta_table(&sums);
    o = image_of(name[0], 1);
    n = image_of(name[1], 0);
    add_number(&part[0], 0); /* new bytes of the first step */
    compare(&o, &n, part);
    add(&all, "NGP1", 4);
    add_word(&all, (unsigned int)o.n);
    add_word(&all, o.crc);
    add_word(&all, (unsigned int)o.gzip);
    add_word(&all, (unsigned int)n.n);
    add_word(&all, n.crc);
    add_word(&all, (unsigned int)n.gzip);
    add_word(&all, (unsigned int)n.whole);
    add_word(&all, (unsigned int)n.behind);
    for (i = 0; i < 3; i++) {
        add_packed(&packed[i], &part[i]);
        add_word(&all, (unsigned int)packed[i].n);
        add_word(&all, (unsigned int)part[i].n);
    }
    for (i = 0; i < 3; i++) {
        add(&all, packed[i].b, packed[i].n);
    }
    f = fopen(name[2], "wb");
    if (!f || fwrite(all.b, 1, (size_t)all.n, f) != (size_t)all.n || fclose(f)) {
        fail(name[2]);
    }
    snprintf(fresh, sizeof fresh, "%s.new", name[2]);
    snprintf(plain, sizeof plain, "%s.old", name[2]);
    i = delta_apply(name[0], name[2], plain, fresh);
    unlink(fresh);
    if (!i) {
        unlink(name[2]);
        fail("this patch does not give the new image");
    }
    printf("%d bytes (steps %d, changes %d, new %d) instead of %d\n", all.n, packed[0].n, packed[1].n, packed[2].n, n.n);
    return 0;
}

static int in_get(void *with, unsigned char *to, int n)
{
    n = (int)fread(to, 1, (size_t)n, stdin);
    sums.crc = delta_crc(&sums, sums.crc, to, n);
    *(unsigned int *)with += (unsigned int)n;
    return n;
}

static int in_put(void *with, const unsigned char *from, int n)
{
    (void)with;
    return fwrite(from, 1, (size_t)n, stdout) == (size_t)n;
}

static int gzip(void)
{
    static const unsigned char head[10] = { 0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 2, 3 };
    static Pack p;
    static Out end;
    unsigned int n = 0;

    delta_table(&sums);
    p.get = in_get;
    p.put = in_put;
    p.with = &n;
    if (!in_put(NULL, head, sizeof head) || !pack_all(&p) || ferror(stdin)) {
        return 1;
    }
    add_word(&end, sums.crc);
    add_word(&end, n);
    return !in_put(NULL, end.b, end.n) || fflush(stdout);
}

int main(int argc, char **argv)
{
    if (argc == 5 && !strcmp(argv[1], "make")) {
        return make(argv + 2);
    }
    if (argc == 5 && !strcmp(argv[1], "apply")) {
        char plain[1100];

        snprintf(plain, sizeof plain, "%s.old", argv[4]);
        return delta_apply(argv[2], argv[3], plain, argv[4]) ? 0 : fail("it does not fit");
    }
    if (argc > 1 && argv[1][0] == '-') {
        return gzip();
    }
    return fail("make OLD NEW PATCH, apply OLD PATCH NEW, or as gzip with -9");
}

/* Pocket Kingdom's save, on the phone and at PhantomLink's server. The phone's
 * save.dat is encrypted with Blowfish; the key is the IMEI as text and four bytes that
 * the game keeps on C:. The server has a ZIP with save.dat, mostly as it is without
 * that, and identity.cfg, the IMEI that an account belongs to. This has the formats and
 * the decision which side is newer, without files and connections: tests/test_pksave.c
 * runs it on a PC. The formats are PhantomKingdom's (docs/FORMATS.md and
 * src/net/pk_cloud.c there). */
#ifndef PKSAVE_H
#define PKSAVE_H

#include "../symbian/phantomlink/gcs_blowfish_tab.h"
#include <string.h>

#define PK_SAVE     0x2958 /* the last four bytes are the CRC of the others */
#define PK_SALT     4
#define PK_PHONE    (PK_SAVE + PK_SALT) /* a phone's save in an archive: encrypted, with the four bytes */
#define PK_IMEI     15
#define PK_IDENTITY 4096
#define PK_ARCHIVE  65536 /* more does not come through a bridge */
#define PK_ETAG     24

static unsigned int pk_get(const unsigned char *p, int n)
{
    unsigned int v = 0;

    while (n--) {
        v = v << 8 | p[n];
    }
    return v;
}

static unsigned char *pk_put(unsigned char *p, int n, unsigned int v)
{
    for (; n--; v >>= 8) {
        *p++ = (unsigned char)v;
    }
    return p;
}

/* before is the CRC of what comes before p */
static unsigned int pk_crc_more(unsigned int before, const unsigned char *p, int n)
{
    unsigned int c = ~before;
    int i;

    while (n--) {
        c ^= *p++;
        for (i = 0; i < 8; i++) {
            c = c >> 1 ^ (c & 1 ? 0xedb88320u : 0);
        }
    }
    return ~c;
}

static unsigned int pk_crc(const unsigned char *p, int n) { return pk_crc_more(0, p, n); }

/* The CRC says at once whether two saves are the same. */
static unsigned int pk_mark(const unsigned char *save) { return pk_get(save + PK_SAVE - 4, 4); }

static int pk_is_plain(const unsigned char *save) { return pk_crc(save, PK_SAVE - 4) == pk_mark(save); }

/* --- Blowfish --- */

typedef struct PkKey
{
    unsigned int p[18], s[4][256];
} PkKey;

static unsigned int pk_f(const PkKey *k, unsigned int x)
{
    return ((k->s[0][x >> 24] + k->s[1][x >> 16 & 255]) ^ k->s[2][x >> 8 & 255]) + k->s[3][x & 255];
}

static void pk_block(const PkKey *k, unsigned int *l, unsigned int *r, int decrypt)
{
    unsigned int a = *l, b = *r, t;
    int i;

    for (i = 0; i < 16; i++) {
        a ^= k->p[decrypt ? 17 - i : i];
        b ^= pk_f(k, a);
        t = a;
        a = b;
        b = t;
    }
    *l = b ^ k->p[decrypt ? 0 : 17];
    *r = a ^ k->p[decrypt ? 1 : 16];
}

static void pk_key(PkKey *k, const char *imei, const unsigned char *salt)
{
    unsigned char text[PK_IMEI + PK_SALT];
    unsigned int l = 0, r = 0;
    int n = (int)strlen(imei), i, j, at = 0;

    n = n > PK_IMEI ? PK_IMEI : n;
    memcpy(text, imei, (size_t)n);
    memcpy(text + n, salt, PK_SALT);
    n += PK_SALT;
    memcpy(k->p, GCS_BF_PI, sizeof k->p);
    memcpy(k->s, GCS_BF_PI + 18, sizeof k->s);
    for (i = 0; i < 18; i++) {
        unsigned int v = 0;

        for (j = 0; j < 4; j++, at = (at + 1) % n) {
            v = v << 8 | text[at];
        }
        k->p[i] ^= v;
    }
    for (i = 0; i < 18; i += 2) {
        pk_block(k, &l, &r, 0);
        k->p[i] = l;
        k->p[i + 1] = r;
    }
    for (i = 0; i < 4 * 256; i += 2) {
        pk_block(k, &l, &r, 0);
        k->s[i / 256][i % 256] = l;
        k->s[i / 256][i % 256 + 1] = r;
    }
}

static void pk_crypt(const PkKey *k, unsigned char *to, const unsigned char *from, int decrypt)
{
    int i;

    for (i = 0; i < PK_SAVE; i += 8) {
        unsigned int l = pk_get(from + i, 4), r = pk_get(from + i + 4, 4);

        pk_block(k, &l, &r, decrypt);
        pk_put(pk_put(to + i, 4, l), 4, r);
    }
}

/* 1 if this is the key; plain has the save then. */
static int pk_decrypt(unsigned char *plain, const unsigned char *save, const char *imei, const unsigned char *salt)
{
    static PkKey k;

    pk_key(&k, imei, salt);
    pk_crypt(&k, plain, save, 1);
    return pk_is_plain(plain);
}

static void pk_encrypt(unsigned char *save, const unsigned char *plain, const char *imei, const unsigned char *salt)
{
    static PkKey k;

    pk_key(&k, imei, salt);
    pk_crypt(&k, save, plain, 0);
}

/* --- Deflate, for the archives from Android (RFC 1951) --- */

typedef struct PkBits
{
    const unsigned char *in;
    unsigned char *out;
    int in_n, in_at, out_n, out_at, have, bad;
    unsigned int bits;
} PkBits;

typedef struct PkCodes
{
    short count[16], symbol[288];
} PkCodes;

static int pk_bits(PkBits *b, int n)
{
    int v;

    while (b->have < n) {
        if (b->in_at == b->in_n) {
            b->bad = 1;
            return 0;
        }
        b->bits |= (unsigned int)b->in[b->in_at++] << b->have;
        b->have += 8;
    }
    v = (int)(b->bits & ((1u << n) - 1));
    b->bits >>= n;
    b->have -= n;
    return v;
}

/* 0 if there are more codes than there can be. */
static int pk_codes(PkCodes *c, const unsigned char *length, int n)
{
    int first[16], i, left = 1;

    memset(c->count, 0, sizeof c->count);
    for (i = 0; i < n; i++) {
        c->count[length[i]]++;
    }
    c->count[0] = 0;
    first[1] = 0;
    for (i = 1; i < 16; i++) {
        left = left * 2 - c->count[i];
        if (left < 0) {
            return 0;
        }
        if (i < 15) {
            first[i + 1] = first[i] + c->count[i];
        }
    }
    for (i = 0; i < n; i++) {
        if (length[i]) {
            c->symbol[first[length[i]]++] = (short)i;
        }
    }
    return 1;
}

static int pk_symbol(PkBits *b, const PkCodes *c)
{
    int code = 0, first = 0, at = 0, i;

    for (i = 1; i < 16 && !b->bad; i++) {
        code |= pk_bits(b, 1);
        if (code - first < c->count[i]) {
            return c->symbol[at + code - first];
        }
        at += c->count[i];
        first = (first + c->count[i]) * 2;
        code *= 2;
    }
    b->bad = 1;
    return 0;
}

static void pk_block_of(PkBits *b, const PkCodes *lengths, const PkCodes *distances)
{
    static const short base[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
    static const unsigned char more[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };

    while (!b->bad) {
        int s = pk_symbol(b, lengths), n, d;

        if (b->bad || s == 256) {
            return;
        }
        if (s < 256) {
            if (b->out_at == b->out_n) {
                break;
            }
            b->out[b->out_at++] = (unsigned char)s;
            continue;
        }
        if (s > 285) {
            break;
        }
        n = base[s - 257] + pk_bits(b, more[s - 257]);
        d = pk_symbol(b, distances);
        if (d > 29) {
            break;
        }
        s = d < 4 ? 0 : d / 2 - 1;
        d = (d < 4 ? d : (2 + d % 2) << s) + 1 + pk_bits(b, s);
        if (d > b->out_at || n > b->out_n - b->out_at) {
            break;
        }
        for (; n--; b->out_at++) {
            b->out[b->out_at] = b->out[b->out_at - d];
        }
    }
    b->bad = 1;
}

/* 1 if it is whole and has exactly out_n bytes. */
static int pk_inflate(const unsigned char *in, int in_n, unsigned char *out, int out_n)
{
    static const unsigned char order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    static PkCodes lengths, distances;
    PkBits b = { in, out, in_n, 0, out_n, 0, 0, 0, 0 };
    unsigned char l[320];
    int last, kind, i, n, d, k;

    do {
        last = pk_bits(&b, 1);
        kind = pk_bits(&b, 2);
        if (kind == 0) {
            b.bits = 0;
            b.have = 0;
            n = in_n - b.in_at < 4 ? -1 : (int)pk_get(in + b.in_at, 2);
            if (n < 0 || (n ^ 0xffff) != (int)pk_get(in + b.in_at + 2, 2) || n > in_n - b.in_at - 4 || n > out_n - b.out_at) {
                return 0;
            }
            memcpy(out + b.out_at, in + b.in_at + 4, (size_t)n);
            b.in_at += n + 4;
            b.out_at += n;
            continue;
        }
        if (kind == 1) {
            for (i = 0; i < 288; i++) {
                l[i] = i < 144 ? 8 : i < 256 ? 9
                                 : i < 280   ? 7
                                             : 8;
            }
            pk_codes(&lengths, l, 288);
            memset(l, 5, 30);
            pk_codes(&distances, l, 30);
        } else if (kind == 2) {
            n = pk_bits(&b, 5) + 257;
            d = pk_bits(&b, 5) + 1;
            k = pk_bits(&b, 4) + 4;
            memset(l, 0, sizeof l);
            for (i = 0; i < k; i++) {
                l[order[i]] = (unsigned char)pk_bits(&b, 3);
            }
            if (b.bad || n > 286 || d > 30 || !pk_codes(&lengths, l, 19)) {
                return 0;
            }
            for (i = 0; i < n + d;) {
                int s = pk_symbol(&b, &lengths), again;

                if (b.bad || (s == 16 && !i)) {
                    return 0;
                }
                if (s < 16) {
                    l[i++] = (unsigned char)s;
                    continue;
                }
                again = s == 16 ? 3 + pk_bits(&b, 2) : s == 17 ? 3 + pk_bits(&b, 3)
                                                               : 11 + pk_bits(&b, 7);
                if (again > n + d - i) {
                    return 0;
                }
                memset(l + i, s == 16 ? l[i - 1] : 0, (size_t)again);
                i += again;
            }
            if (!pk_codes(&lengths, l, n) || !pk_codes(&distances, l + n, d)) {
                return 0;
            }
        } else {
            return 0;
        }
        pk_block_of(&b, &lengths, &distances);
    } while (!last && !b.bad);
    return !b.bad && b.out_at == out_n;
}

/* --- the server's archive --- */

typedef struct PkArchive
{
    int save_n, identity_n;
    unsigned char save[PK_PHONE], identity[PK_IDENTITY];
} PkArchive;

#define PK_LOCAL   0x04034b50u
#define PK_CENTRAL 0x02014b50u
#define PK_END     0x06054b50u

/* to has room for PK_ARCHIVE; the length. */
static int pk_zip(unsigned char *to, const PkArchive *a)
{
    static const char *const names[2] = { "save.dat", "identity.cfg" };
    const unsigned char *data[2] = { a->save, a->identity };
    unsigned int size[2] = { (unsigned int)a->save_n, (unsigned int)a->identity_n }, at[2];
    unsigned char *p = to, *central;
    int i;

    for (i = 0; i < 2; i++) {
        at[i] = (unsigned int)(p - to);
        p = pk_put(p, 4, PK_LOCAL);
        p = pk_put(p, 2, 20);
        p = pk_put(p, 4, 0);        /* no flags, not compressed */
        p = pk_put(p, 4, 0x210000); /* 1980-01-01 */
        p = pk_put(p, 4, pk_crc(data[i], (int)size[i]));
        p = pk_put(p, 4, size[i]);
        p = pk_put(p, 4, size[i]);
        p = pk_put(p, 4, (unsigned int)strlen(names[i]));
        memcpy(p, names[i], strlen(names[i]));
        p += strlen(names[i]);
        memcpy(p, data[i], size[i]);
        p += size[i];
    }
    central = p;
    for (i = 0; i < 2; i++) {
        p = pk_put(p, 4, PK_CENTRAL);
        p = pk_put(p, 4, 20 << 16 | 20);
        p = pk_put(p, 4, 0);
        p = pk_put(p, 4, 0x210000);
        p = pk_put(p, 4, pk_crc(data[i], (int)size[i]));
        p = pk_put(p, 4, size[i]);
        p = pk_put(p, 4, size[i]);
        p = pk_put(p, 4, (unsigned int)strlen(names[i]));
        memset(p, 0, 10);
        p = pk_put(p + 10, 4, at[i]);
        memcpy(p, names[i], strlen(names[i]));
        p += strlen(names[i]);
    }
    at[0] = (unsigned int)(p - central);
    p = pk_put(p, 4, PK_END);
    p = pk_put(p, 4, 0);
    p = pk_put(p, 4, 2 << 16 | 2);
    p = pk_put(p, 4, at[0]);
    p = pk_put(p, 4, (unsigned int)(central - to));
    p = pk_put(p, 2, 0);
    return (int)(p - to);
}

/* 1 if both files are there, whole, and nothing else is. */
static int pk_unzip(PkArchive *a, const unsigned char *zip, int n)
{
    int end = n - 22, at, size, count, i;

    a->save_n = a->identity_n = -1;
    if (n > PK_ARCHIVE) {
        return 0;
    }
    while (end >= 0 && (pk_get(zip + end, 4) != PK_END || end + 22 + (int)pk_get(zip + end + 20, 2) != n)) {
        end--;
    }
    if (end < 0) {
        return 0;
    }
    count = (int)pk_get(zip + end + 10, 2);
    if (pk_get(zip + end + 12, 4) > (unsigned int)end || pk_get(zip + end + 16, 4) > (unsigned int)end - pk_get(zip + end + 12, 4)) {
        return 0;
    }
    at = (int)pk_get(zip + end + 16, 4);
    size = at + (int)pk_get(zip + end + 12, 4); /* where the list ends */
    for (i = 0; i < count; i++) {
        const unsigned char *c = zip + at, *local;
        unsigned int packed, whole, place;
        int name, method, *length, max;
        unsigned char *to;

        if (size - at < 46 || pk_get(c, 4) != PK_CENTRAL) {
            return 0;
        }
        name = (int)pk_get(c + 28, 2);
        at += 46 + name + (int)pk_get(c + 30, 2) + (int)pk_get(c + 32, 2);
        if (at > size) {
            return 0;
        }
        if (name == 8 && !memcmp(c + 46, "save.dat", 8)) {
            to = a->save;
            length = &a->save_n;
            max = sizeof a->save;
        } else if (name == 12 && !memcmp(c + 46, "identity.cfg", 12)) {
            to = a->identity;
            length = &a->identity_n;
            max = sizeof a->identity;
        } else {
            return 0;
        }
        method = (int)pk_get(c + 10, 2);
        packed = pk_get(c + 20, 4);
        whole = pk_get(c + 24, 4);
        place = pk_get(c + 42, 4);
        if (*length >= 0 || c[8] & 1 || whole > (unsigned int)max || place > (unsigned int)n || (unsigned int)n - place < 30) {
            return 0;
        }
        local = zip + place;
        place += 30 + pk_get(local + 26, 2) + pk_get(local + 28, 2);
        if (pk_get(local, 4) != PK_LOCAL || place > (unsigned int)n || packed > (unsigned int)n - place) {
            return 0;
        }
        if (method == 0 && packed == whole) {
            memcpy(to, zip + place, whole);
        } else if (method != 8 || !pk_inflate(zip + place, (int)packed, to, (int)whole)) {
            return 0;
        }
        if (pk_crc(to, (int)whole) != pk_get(c + 16, 4)) {
            return 0;
        }
        *length = (int)whole;
    }
    return a->save_n >= 0 && a->identity_n >= 0;
}

static int pk_is_imei(const char *s)
{
    int i, v, sum = 0;

    for (i = 0; i < PK_IMEI; i++) {
        if (s[i] < '0' || s[i] > '9') {
            return 0;
        }
        v = (s[i] - '0') << i % 2;
        sum += v / 10 + v % 10;
    }
    return !s[i] && sum % 10 == 0;
}

/* The IMEI in an identity.cfg, which has to have one line "imei=" of that kind. */
static int pk_identity(const PkArchive *a, char *imei)
{
    const unsigned char *p = a->identity, *end = p + a->identity_n;
    int found = 0;

    while (p < end) {
        const unsigned char *next = p;

        while (next < end && *next != '\n' && *next != '\r') {
            next++;
        }
        if (next - p >= 5 && !memcmp(p, "imei=", 5)) {
            if (found++ || next - p != 5 + PK_IMEI) {
                return 0;
            }
            memcpy(imei, p + 5, PK_IMEI);
            imei[PK_IMEI] = 0;
        }
        p = next + 1;
    }
    return found && pk_is_imei(imei);
}

/* The save in an archive as it is without encryption; 0 if there is none that is right. */
static int pk_open(const PkArchive *a, unsigned char *plain)
{
    char imei[PK_IMEI + 1];

    if (!pk_identity(a, imei)) {
        return 0;
    }
    if (a->save_n == PK_SAVE) {
        memcpy(plain, a->save, PK_SAVE);
        return pk_is_plain(plain);
    }
    return a->save_n == PK_PHONE && pk_decrypt(plain, a->save, imei, a->save + PK_SAVE);
}

/* --- which one is newer --- */

/* What both sides had after the last sync */
typedef struct PkBase
{
    int known;
    char etag[PK_ETAG + 1]; /* the server's number for it, with quotes */
    unsigned int mark;
} PkBase;

typedef enum PkAction
{
    PK_SAME,
    PK_UPLOAD,
    PK_DOWNLOAD,
    PK_ASK /* both have changed, or nobody knows */
} PkAction;

/* server: NULL if it has none */
static PkAction pk_decide(const unsigned char *phone, const unsigned char *server, const char *etag, const PkBase *base)
{
    if (!server) {
        return PK_UPLOAD;
    }
    if (!memcmp(phone, server, PK_SAVE)) {
        return PK_SAME;
    }
    if (!base->known) {
        return PK_ASK;
    }
    if (!strcmp(etag, base->etag) || pk_mark(server) == base->mark) {
        return PK_UPLOAD;
    }
    return pk_mark(phone) == base->mark ? PK_DOWNLOAD : PK_ASK;
}

/* --- HTTP, as far as the server speaks it --- */

static int pk_is_etag(const char *s)
{
    int n = (int)strlen(s), i;

    if (n < 3 || n > PK_ETAG || s[0] != '"' || s[n - 1] != '"' || s[1] == '0') {
        return 0;
    }
    for (i = 1; i < n - 1; i++) {
        if (s[i] < '0' || s[i] > '9') {
            return 0;
        }
    }
    return 1;
}

static void pk_base64(char *to, const char *from)
{
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int n = (int)strlen(from), i;

    for (i = 0; i < n; i += 3) {
        unsigned int v = (unsigned int)(unsigned char)from[i] << 16;

        v |= i + 1 < n ? (unsigned int)(unsigned char)from[i + 1] << 8 : 0;
        v |= i + 2 < n ? (unsigned char)from[i + 2] : 0;
        *to++ = digits[v >> 18];
        *to++ = digits[v >> 12 & 63];
        *to++ = i + 1 < n ? digits[v >> 6 & 63] : '=';
        *to++ = i + 2 < n ? digits[v & 63] : '=';
    }
    *to = 0;
}

typedef struct PkAnswer
{
    int status;
    char etag[PK_ETAG + 1]; /* empty: none that is right */
    const unsigned char *body;
    int n;
} PkAnswer;

/* 1 if it is a whole answer. */
static int pk_answer(PkAnswer *a, const unsigned char *d, int n)
{
    int at, next, i, length = -1;

    memset(a, 0, sizeof *a);
    if (n < 13 || memcmp(d, "HTTP/1.", 7) || d[8] != ' ') {
        return 0;
    }
    for (i = 9; i < 12; i++) {
        if (d[i] < '0' || d[i] > '9') {
            return 0;
        }
        a->status = a->status * 10 + d[i] - '0';
    }
    for (at = 0;; at = next + 2) {
        for (next = at; next + 1 < n && (d[next] != '\r' || d[next + 1] != '\n'); next++) {
        }
        if (next + 1 >= n) {
            return 0; /* it ends in its head */
        }
        if (next == at) {
            break;
        }
        for (i = 0; i < 15 && at + i < next && (d[at + i] | 32) == "content-length:"[i]; i++) {
        }
        if (i == 15) {
            for (i += at; i < next && d[i] == ' '; i++) {
            }
            for (length = 0; i < next; i++) {
                if (d[i] < '0' || d[i] > '9' || length > 1 << 24) {
                    return 0;
                }
                length = length * 10 + d[i] - '0';
            }
        }
        for (i = 0; i < 5 && at + i < next && (d[at + i] | 32) == "etag:"[i]; i++) {
        }
        if (i == 5) {
            for (i += at; i < next && d[i] == ' '; i++) {
            }
            if (next - i <= PK_ETAG) {
                memcpy(a->etag, d + i, (size_t)(next - i));
                a->etag[next - i] = 0;
            }
            if (!pk_is_etag(a->etag)) {
                a->etag[0] = 0;
            }
        }
    }
    a->body = d + next + 2;
    a->n = n - next - 2;
    return length < 0 || length == a->n;
}

#endif

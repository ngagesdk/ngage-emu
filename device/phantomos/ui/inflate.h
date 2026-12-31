/* Unpacks Deflate (RFC 1951): the archives from PhantomLink's server and what is in
 * SIS files. In memory, or in pieces with the two functions in PkBits. */
#ifndef INFLATE_H
#define INFLATE_H

#include <stddef.h>
#include <string.h>

#define PK_WINDOW 32768 /* how far back it can refer */

static unsigned int pk_get(const unsigned char *p, int n)
{
    unsigned int v = 0;

    while (n--) {
        v = v << 8 | p[n];
    }
    return v;
}

typedef struct PkBits
{
    const unsigned char *in;
    unsigned char *out;
    int in_n, in_at, out_n, out_at, have, bad;
    unsigned int bits;
    int (*more)(struct PkBits *b); /* gets more of in, 0 at the end; or NULL if in is all */
    int (*room)(struct PkBits *b); /* makes room in out, but keeps its last PK_WINDOW bytes; or NULL */
} PkBits;

typedef struct PkCodes
{
    short count[16], symbol[288];
} PkCodes;

static int pk_bits(PkBits *b, int n)
{
    int v;

    while (b->have < n) {
        if (b->in_at == b->in_n && (!b->more || !b->more(b))) {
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

static void pk_out(PkBits *b, int c)
{
    if (b->out_at == b->out_n && (!b->room || !b->room(b))) {
        b->bad = 1;
        return;
    }
    b->out[b->out_at++] = (unsigned char)c;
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
            pk_out(b, s);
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
        if (b->bad || d > b->out_at) {
            break;
        }
        while (n-- && !b->bad) {
            pk_out(b, b->out[b->out_at - d]);
        }
    }
    b->bad = 1;
}

/* 1 if it is whole. What is in out then has not gone through room(). */
static int pk_inflate_all(PkBits *b)
{
    static const unsigned char order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    static PkCodes lengths, distances;
    unsigned char l[320];
    int last, kind, i, n, d, k;

    do {
        last = pk_bits(b, 1);
        kind = pk_bits(b, 2);
        if (kind == 0) {
            b->bits = 0; /* the rest of the byte */
            b->have = 0;
            n = pk_bits(b, 16);
            if (pk_bits(b, 16) != (n ^ 0xffff)) {
                return 0;
            }
            while (n-- && !b->bad) {
                pk_out(b, pk_bits(b, 8));
            }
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
            n = pk_bits(b, 5) + 257;
            d = pk_bits(b, 5) + 1;
            k = pk_bits(b, 4) + 4;
            memset(l, 0, sizeof l);
            for (i = 0; i < k; i++) {
                l[order[i]] = (unsigned char)pk_bits(b, 3);
            }
            if (b->bad || n > 286 || d > 30 || !pk_codes(&lengths, l, 19)) {
                return 0;
            }
            for (i = 0; i < n + d;) {
                int s = pk_symbol(b, &lengths), again;

                if (b->bad || (s == 16 && !i)) {
                    return 0;
                }
                if (s < 16) {
                    l[i++] = (unsigned char)s;
                    continue;
                }
                again = s == 16 ? 3 + pk_bits(b, 2) : s == 17 ? 3 + pk_bits(b, 3)
                                                              : 11 + pk_bits(b, 7);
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
        pk_block_of(b, &lengths, &distances);
    } while (!last && !b->bad);
    return !b->bad;
}

/* 1 if it is whole and has exactly out_n bytes. */
static int pk_inflate(const unsigned char *in, int in_n, unsigned char *out, int out_n)
{
    PkBits b = { in, out, in_n, 0, out_n, 0, 0, 0, 0, NULL, NULL };

    return pk_inflate_all(&b) && b.out_at == out_n;
}

#endif

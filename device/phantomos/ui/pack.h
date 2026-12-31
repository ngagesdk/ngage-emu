/* Packs with Deflate (RFC 1951). The build packs the kernel with this, and a phone packs
 * it again after an update that came as a patch (delta.h): both have to get the same
 * bytes, on any computer. So whoever changes what comes out here makes the next update
 * a whole one, and nothing in it may depend on the machine. */
#ifndef PACK_H
#define PACK_H

#include <string.h>

#define PACK_WINDOW 32768
#define PACK_BUFFER (4 * PACK_WINDOW)
#define PACK_HASH   32768
#define PACK_BLOCK  16384 /* symbols that share a table */
#define PACK_LONG   258
#define PACK_AHEAD  1024 /* so much of the input is there, but at its end */
#define PACK_TRIES  16   /* places that are looked at for a match: more take long on a phone, for 1 % */
#define PACK_GOOD   6    /* with a match like this fewer do */
#define PACK_NICE   32   /* and this one is enough */

typedef struct Pack
{
    int (*get)(void *with, unsigned char *to, int n);         /* up to n bytes, 0 at the end */
    int (*put)(void *with, const unsigned char *from, int n); /* 0: it failed */
    void *with;
    unsigned int bits;
    int have, n, bad;
    int base, end, over; /* where the buffer begins and ends in the input; that is all of it */
    int symbols;
    unsigned int often[286], often_far[30];
    unsigned short length[PACK_BLOCK], far[PACK_BLOCK]; /* far 0: length is a byte */
    int head[PACK_HASH], before[PACK_WINDOW];           /* places in the input and 1 */
    unsigned char out[8192], in[PACK_BUFFER];
} Pack;

static void pack_bits(Pack *p, unsigned int v, int n)
{
    p->bits |= v << p->have;
    p->have += n;
    while (p->have >= 8) {
        if (p->n == (int)sizeof p->out) {
            p->bad |= !p->put(p->with, p->out, p->n);
            p->n = 0;
        }
        p->out[p->n++] = (unsigned char)p->bits;
        p->bits >>= 8;
        p->have -= 8;
    }
}

/* The code's lengths for n symbols, most of them short for what comes often; none is
 * longer than most. */
static void pack_lengths(const unsigned int *often, int n, int most, unsigned char *length)
{
    unsigned int w[286], total;
    unsigned short who[286];
    int count[33], used = 0, i, k, gap, a, b, next, depth, free;

    memset(length, 0, (size_t)n);
    for (i = 0; i < n; i++) {
        if (often[i]) {
            who[used++] = (unsigned short)i;
        }
    }
    if (used < 2) { /* one code is no code for some that unpack: there are always two */
        length[used ? who[0] : 0] = 1;
        length[used && who[0] == 0 ? 1 : used ? 0
                                              : 1] = 1;
        return;
    }
    for (gap = 121; gap; gap /= 3) { /* the rarest first */
        for (i = gap; i < used; i++) {
            const unsigned short s = who[i];

            for (k = i; k >= gap && (often[who[k - gap]] > often[s] || (often[who[k - gap]] == often[s] && who[k - gap] > s)); k -= gap) {
                who[k] = who[k - gap];
            }
            who[k] = s;
        }
    }
    for (i = 0; i < used; i++) {
        w[i] = often[who[i]];
    }
    /* Moffat and Katajainen: the tree's depths in the place of the weights */
    w[0] += w[1];
    for (next = 1, a = 0, b = 2; next < used - 1; next++) {
        if (b >= used || w[a] < w[b]) {
            w[next] = w[a];
            w[a++] = (unsigned int)next;
        } else {
            w[next] = w[b++];
        }
        if (b >= used || (a < next && w[a] < w[b])) {
            w[next] += w[a];
            w[a++] = (unsigned int)next;
        } else {
            w[next] += w[b++];
        }
    }
    w[used - 2] = 0;
    for (next = used - 3; next >= 0; next--) {
        w[next] = w[w[next]] + 1;
    }
    memset(count, 0, sizeof count);
    for (free = 1, depth = 0, a = used - 2, next = used - 1; free > 0; depth++) {
        for (k = 0; a >= 0 && (int)w[a] == depth; a--) {
            k++;
        }
        for (; free > k; free--, next--) {
            count[depth > 32 ? 32 : depth]++;
        }
        free = 2 * k;
    }
    for (i = most + 1; i <= 32; i++) {
        count[most] += count[i];
        count[i] = 0;
    }
    for (total = 0, i = 1; i <= most; i++) {
        total += (unsigned int)count[i] << (most - i);
    }
    while (total > 1u << most) { /* too many of the longest: a shorter one becomes two */
        count[most]--;
        for (i = most - 1; !count[i]; i--) {
        }
        count[i]--;
        count[i + 1] += 2;
        total--;
    }
    for (i = most, k = 0; i > 0; i--) {
        for (a = count[i]; a > 0; a--) {
            length[who[k++]] = (unsigned char)i;
        }
    }
}

/* The codes themselves, with their first bit lowest */
static void pack_codes(const unsigned char *length, int n, unsigned short *code)
{
    unsigned int next[17] = { 0 }, count[17] = { 0 }, c, v;
    int i, k;

    for (i = 0; i < n; i++) {
        count[length[i]]++;
    }
    count[0] = 0;
    for (i = 1; i <= 16; i++) {
        next[i] = (next[i - 1] + count[i - 1]) << 1;
    }
    for (i = 0; i < n; i++) {
        for (c = length[i] ? next[length[i]]++ : 0, v = 0, k = 0; k < length[i]; k++, c >>= 1) {
            v = v << 1 | (c & 1);
        }
        code[i] = (unsigned short)v;
    }
}

/* The symbol of a length or a distance, and the bits after it */
static int pack_length(int length, int *extra, int *n)
{
    int v = length - 3, k = 0;

    if (length == PACK_LONG) {
        *extra = *n = 0;
        return 285;
    }
    while (v >> (k + 3)) {
        k++;
    }
    *n = k;
    *extra = v & ((1 << k) - 1);
    return 257 + 4 * k + (v >> k);
}

static int pack_far(int far, int *extra, int *n)
{
    int v = far - 1, k = 0;

    while (v >> (k + 2)) {
        k++;
    }
    *n = k;
    *extra = v & ((1 << k) - 1);
    return 2 * k + (v >> k);
}

static void pack_block(Pack *p, int last)
{
    static const unsigned char order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    unsigned char all[286 + 30], far[30], table[19];
    unsigned short code[286], far_code[30], table_code[19], run[286 + 30];
    unsigned int often[19] = { 0 };
    int n = 286, n_far = 30, runs = 0, i, k, extra, bits, s;

    p->often[256] = 1;
    pack_lengths(p->often, 286, 15, all);
    pack_lengths(p->often_far, 30, 15, far);
    pack_codes(all, 286, code);
    pack_codes(far, 30, far_code);
    while (n > 257 && !all[n - 1]) {
        n--;
    }
    while (n_far > 1 && !far[n_far - 1]) {
        n_far--;
    }
    memcpy(all + n, far, (size_t)n_far);
    for (i = 0; i < n + n_far; i += k) { /* a symbol, and what follows it above that */
        for (k = 1; i + k < n + n_far && all[i + k] == all[i]; k++) {
        }
        if (!all[i] && k >= 3) {
            k = k > 138 ? 138 : k;
            s = k > 10 ? 18 | (k - 11) << 5 : 17 | (k - 3) << 5;
        } else if (i && all[i] == all[i - 1] && k >= 3) {
            k = k > 6 ? 6 : k;
            s = 16 | (k - 3) << 5;
        } else {
            k = 1;
            s = all[i];
        }
        run[runs++] = (unsigned short)s;
        often[s & 31]++;
    }
    pack_lengths(often, 19, 7, table);
    pack_codes(table, 19, table_code);
    for (k = 19; k > 4 && !table[order[k - 1]]; k--) {
    }
    pack_bits(p, (unsigned int)last | 2 << 1, 3);
    pack_bits(p, (unsigned int)(n - 257), 5);
    pack_bits(p, (unsigned int)(n_far - 1), 5);
    pack_bits(p, (unsigned int)(k - 4), 4);
    for (i = 0; i < k; i++) {
        pack_bits(p, table[order[i]], 3);
    }
    for (i = 0; i < runs; i++) {
        s = run[i] & 31;
        pack_bits(p, table_code[s], table[s]);
        if (s > 15) {
            pack_bits(p, run[i] >> 5, s == 16 ? 2 : s == 17 ? 3
                                                            : 7);
        }
    }
    /* The lengths of the far ones took the place of some that nothing uses */
    for (i = 0; i < p->symbols; i++) {
        if (!p->far[i]) {
            pack_bits(p, code[p->length[i]], all[p->length[i]]);
            continue;
        }
        s = pack_length(p->length[i], &extra, &bits);
        pack_bits(p, code[s], all[s]);
        pack_bits(p, (unsigned int)extra, bits);
        s = pack_far(p->far[i], &extra, &bits);
        pack_bits(p, far_code[s], far[s]);
        pack_bits(p, (unsigned int)extra, bits);
    }
    pack_bits(p, code[256], all[256]);
    memset(p->often, 0, sizeof p->often);
    memset(p->often_far, 0, sizeof p->often_far);
    p->symbols = 0;
}

static void pack_symbol(Pack *p, int length, int far)
{
    int extra, bits;

    if (p->symbols == PACK_BLOCK) {
        pack_block(p, 0);
    }
    p->length[p->symbols] = (unsigned short)length;
    p->far[p->symbols++] = (unsigned short)far;
    p->often[far ? pack_length(length, &extra, &bits) : length]++;
    if (far) {
        p->often_far[pack_far(far, &extra, &bits)]++;
    }
}

/* Enough of the input behind at, if there is more */
static void pack_fill(Pack *p, int at)
{
    int n;

    if (p->over || p->end - at >= PACK_AHEAD) {
        return;
    }
    n = (at - p->base - PACK_WINDOW) & ~(PACK_WINDOW - 1);
    if (n > 0) {
        memmove(p->in, p->in + n, (size_t)(p->end - p->base - n));
        p->base += n;
    }
    while (!p->over && p->end - p->base < PACK_BUFFER) {
        n = p->get(p->with, p->in + (p->end - p->base), PACK_BUFFER - (p->end - p->base));
        p->over = n <= 0;
        p->end += n > 0 ? n : 0;
    }
}

/* Notes the place; the one before it with the same three bytes, and 1, or 0 */
static int pack_note(Pack *p, int at)
{
    const unsigned char *s = p->in + (at - p->base);
    unsigned int h;
    int was;

    if (p->end - at < 3) {
        return 0;
    }
    h = (((unsigned int)s[0] << 16 | (unsigned int)s[1] << 8 | s[2]) * 0x9e3779b1u) >> 17;
    was = p->head[h];
    p->before[at & (PACK_WINDOW - 1)] = was;
    p->head[h] = at + 1;
    return was;
}

/* The longest match that is longer than best */
static int pack_match(const Pack *p, int at, int from, int best, int *far)
{
    const unsigned char *s = p->in + (at - p->base), *t;
    int most = p->end - at < PACK_LONG ? p->end - at : PACK_LONG, tries = best >= PACK_GOOD ? PACK_TRIES / 4 : PACK_TRIES, n;

    while (from && at - (from - 1) < PACK_WINDOW && tries-- && best < most) {
        t = p->in + (from - 1 - p->base);
        if (t[best] == s[best] && t[0] == s[0] && t[1] == s[1]) {
            for (n = 2; n < most && t[n] == s[n]; n++) {
            }
            if (n > best) {
                best = n;
                *far = at - (from - 1);
                if (n >= PACK_NICE) {
                    break;
                }
            }
        }
        from = p->before[(from - 1) & (PACK_WINDOW - 1)];
    }
    return best;
}

/* p has get, put and with, and is 0 else. 1 if all went well. */
static int pack_all(Pack *p)
{
    int at = 0, length = 2, far = 0, was, was_far, i;

    for (;; at++) { /* a match counts if there is no better one at the next place */
        pack_fill(p, at);
        if (at >= p->end) {
            break;
        }
        was = length;
        was_far = far;
        i = pack_note(p, at);
        length = 2;
        if (was < PACK_NICE) {
            length = pack_match(p, at, i, was > 2 ? was : 2, &far);
            if (length <= was || (length == 3 && far > 4096)) {
                length = 2;
            }
        }
        if (was > 2 && length == 2) { /* the one before is it, from at - 1 */
            pack_symbol(p, was, was_far);
            for (i = was - 2; i > 0; i--) {
                pack_note(p, ++at);
            }
            far = 0;
            continue;
        }
        if (was_far) {
            pack_symbol(p, p->in[at - 1 - p->base], 0);
        }
        if (length == 2) { /* nothing here */
            pack_symbol(p, p->in[at - p->base], 0);
            far = 0;
        }
    }
    if (far) { /* one that reached the end and waited */
        pack_symbol(p, p->in[at - 1 - p->base], 0);
    }
    pack_block(p, 1);
    pack_bits(p, 0, 7);
    p->bad |= p->n && !p->put(p->with, p->out, p->n);
    return !p->bad;
}

#endif

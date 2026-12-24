/* ngage-emu: reading zip files. See zipread.h. */
#include "zipread.h"

#include <string.h>

static u32 rd16(const u8 *p)
{
    return (u32)p[0] | (u32)p[1] << 8;
}

static u32 rd32(const u8 *p)
{
    return rd16(p) | rd16(p + 2) << 16;
}

/* --- CRC-32 ------------------------------------------------------------ */

u32 ng_crc32(const u8 *p, size_t n)
{
    static u32 table[256];
    static int ready;
    u32 crc = 0xFFFFFFFFu;
    size_t i;
    if (!ready) {
        u32 k, b;
        for (k = 0; k < 256; k++) {
            u32 c = k;
            for (b = 0; b < 8; b++) {
                c = c & 1u ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            }
            table[k] = c;
        }
        ready = 1;
    }
    for (i = 0; i < n; i++) {
        crc = table[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

/* --- inflate (RFC 1951) ------------------------------------------------- */

typedef struct Inflate
{
    const u8 *in;
    size_t n, pos;
    u32 bitbuf;
    int bitcnt;
    u8 *out;
    size_t out_n, out_pos;
    int err;
} Inflate;

/* A canonical Huffman code: codes per length, symbols in code order. */
typedef struct Huffman
{
    u16 count[16];
    u16 symbol[288];
} Huffman;

static u32 bits(Inflate *s, int need)
{
    u32 v;
    while (s->bitcnt < need) {
        if (s->pos >= s->n) {
            s->err = 1;
            return 0;
        }
        s->bitbuf |= (u32)s->in[s->pos++] << s->bitcnt;
        s->bitcnt += 8;
    }
    v = s->bitbuf & ((1u << need) - 1u);
    s->bitbuf >>= need;
    s->bitcnt -= need;
    return v;
}

/* Builds a code from n lengths. Returns 0 if it is over-subscribed (an
   incomplete code is allowed: a distance code may have one symbol). */
static int build(Huffman *h, const u8 *len, int n)
{
    u16 offs[16];
    int i, left = 1;
    memset(h->count, 0, sizeof h->count);
    for (i = 0; i < n; i++) {
        h->count[len[i]]++;
    }
    for (i = 1; i < 16; i++) {
        left <<= 1;
        left -= h->count[i];
        if (left < 0) {
            return 0;
        }
    }
    offs[1] = 0;
    for (i = 1; i < 15; i++) {
        offs[i + 1] = (u16)(offs[i] + h->count[i]);
    }
    for (i = 0; i < n; i++) {
        if (len[i]) {
            h->symbol[offs[len[i]]++] = (u16)i;
        }
    }
    return 1;
}

static int decode(Inflate *s, const Huffman *h)
{
    int code = 0, first = 0, index = 0, len;
    for (len = 1; len < 16; len++) {
        int count = h->count[len];
        code |= (int)bits(s, 1);
        if (s->err) {
            return -1;
        }
        if (code - count < first) {
            return h->symbol[index + (code - first)];
        }
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    s->err = 1;
    return -1;
}

static int stored(Inflate *s)
{
    u32 len;
    s->bitbuf = 0;
    s->bitcnt = 0;
    if (s->pos + 4 > s->n) {
        return 0;
    }
    len = rd16(s->in + s->pos);
    if ((len ^ 0xFFFFu) != rd16(s->in + s->pos + 2)) {
        return 0;
    }
    s->pos += 4;
    if (s->pos + len > s->n || s->out_pos + len > s->out_n) {
        return 0;
    }
    memcpy(s->out + s->out_pos, s->in + s->pos, len);
    s->pos += len;
    s->out_pos += len;
    return 1;
}

static int codes(Inflate *s, const Huffman *lit, const Huffman *dist)
{
    static const u16 lbase[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27,
                                   31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
    static const u8 lext[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
    static const u16 dbase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129,
                                   193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
    static const u8 dext[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
    for (;;) {
        int sym = decode(s, lit);
        if (sym < 0) {
            return 0;
        }
        if (sym < 256) {
            if (s->out_pos >= s->out_n) {
                return 0;
            }
            s->out[s->out_pos++] = (u8)sym;
        } else if (sym == 256) {
            return 1;
        } else {
            u32 len, d;
            sym -= 257;
            if (sym >= 29) {
                return 0;
            }
            len = lbase[sym] + bits(s, lext[sym]);
            sym = decode(s, dist);
            if (sym < 0 || sym >= 30) {
                return 0;
            }
            d = dbase[sym] + bits(s, dext[sym]);
            if (s->err || d > s->out_pos || s->out_pos + len > s->out_n) {
                return 0;
            }
            while (len--) {
                s->out[s->out_pos] = s->out[s->out_pos - d];
                s->out_pos++;
            }
        }
    }
}

static int fixed(Inflate *s)
{
    static Huffman lit, dist;
    static int ready;
    if (!ready) {
        u8 len[288];
        int i;
        for (i = 0; i < 144; i++) {
            len[i] = 8;
        }
        for (; i < 256; i++) {
            len[i] = 9;
        }
        for (; i < 280; i++) {
            len[i] = 7;
        }
        for (; i < 288; i++) {
            len[i] = 8;
        }
        build(&lit, len, 288);
        for (i = 0; i < 30; i++) {
            len[i] = 5;
        }
        build(&dist, len, 30);
        ready = 1;
    }
    return codes(s, &lit, &dist);
}

static int dynamic(Inflate *s)
{
    static const u8 order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    u8 len[320];
    Huffman lencode, lit, dist;
    int nlen = (int)bits(s, 5) + 257, ndist = (int)bits(s, 5) + 1, ncode = (int)bits(s, 4) + 4, i;
    if (s->err || nlen > 286 || ndist > 30) {
        return 0;
    }
    memset(len, 0, sizeof len);
    for (i = 0; i < ncode; i++) {
        len[order[i]] = (u8)bits(s, 3);
    }
    if (s->err || !build(&lencode, len, 19)) {
        return 0;
    }
    i = 0;
    while (i < nlen + ndist) {
        int sym = decode(s, &lencode), rep;
        u8 v = 0;
        if (sym < 0) {
            return 0;
        }
        if (sym < 16) {
            len[i++] = (u8)sym;
            continue;
        }
        if (sym == 16) {
            if (!i) {
                return 0;
            }
            v = len[i - 1];
            rep = 3 + (int)bits(s, 2);
        } else if (sym == 17) {
            rep = 3 + (int)bits(s, 3);
        } else {
            rep = 11 + (int)bits(s, 7);
        }
        if (s->err || i + rep > nlen + ndist) {
            return 0;
        }
        while (rep--) {
            len[i++] = v;
        }
    }
    if (!len[256] || !build(&lit, len, nlen) || !build(&dist, len + nlen, ndist)) {
        return 0;
    }
    return codes(s, &lit, &dist);
}

int ng_inflate(const u8 *in, size_t n, u8 *out, size_t out_n)
{
    Inflate s;
    int last;
    memset(&s, 0, sizeof s);
    s.in = in;
    s.n = n;
    s.out = out;
    s.out_n = out_n;
    do {
        u32 type;
        last = (int)bits(&s, 1);
        type = bits(&s, 2);
        if (s.err) {
            return 0;
        }
        if (type == 0) {
            if (!stored(&s)) {
                return 0;
            }
        } else if (type == 1) {
            if (!fixed(&s)) {
                return 0;
            }
        } else if (type == 2) {
            if (!dynamic(&s)) {
                return 0;
            }
        } else {
            return 0;
        }
    } while (!last);
    return s.out_pos == out_n;
}

/* --- zip --------------------------------------------------------------- */

int ng_zip_open(NgZip *z, const u8 *data, size_t size)
{
    size_t i, stop;
    memset(z, 0, sizeof *z);
    if (size < 22) {
        return 0;
    }
    /* the end of central directory record, before a comment of up to 64K */
    stop = size > 22u + 65535u ? size - 22u - 65535u : 0u;
    for (i = size - 22u;; i--) {
        const u8 *e = data + i;
        if (rd32(e) == 0x06054B50u && i + 22u + rd16(e + 20) == size) {
            u32 dsize = rd32(e + 12), doff = rd32(e + 16);
            if (rd16(e + 4) || rd16(e + 6) || doff == 0xFFFFFFFFu || (size_t)doff + dsize > i) {
                return 0; /* multi-part or zip64 */
            }
            z->data = data;
            z->size = size;
            z->entries = rd16(e + 10);
            z->dir = doff;
            z->dir_size = dsize;
            return 1;
        }
        if (i == stop) {
            return 0;
        }
    }
}

/* Appends a Latin-1 character (0x80-0xFF) as UTF-8; returns the new
   length or -1. */
static int put_utf8(char *out, int k, int max, u32 c)
{
    if (k + 2 >= max) {
        return -1;
    }
    out[k++] = (char)(0xC0u | c >> 6);
    out[k++] = (char)(0x80u | (c & 0x3Fu));
    return k;
}

int ng_zip_next(const NgZip *z, u32 *pos, NgZipEntry *e)
{
    const u8 *h;
    size_t off = (size_t)z->dir + *pos, end = (size_t)z->dir + z->dir_size;
    u32 nlen, i;
    int k = 0;
    if (*pos >= z->dir_size) {
        return 0;
    }
    h = z->data + off;
    if (off + 4u <= end && rd32(h) == 0x05054B50u) {
        *pos = z->dir_size; /* a digital signature comes after the entries */
        return 0;
    }
    if (off + 46u > end || rd32(h) != 0x02014B50u) {
        *pos = NG_ZIP_DAMAGED;
        return 0;
    }
    nlen = rd16(h + 28);
    if (off + 46u + nlen > end) {
        *pos = NG_ZIP_DAMAGED;
        return 0;
    }
    for (i = 0; i < nlen; i++) {
        u8 c = h[46 + i];
        /* Names are UTF-8 with flag bit 11, else code page 437, taken as
           Latin-1 here. Backslashes become slashes. */
        if (rd16(h + 8) & 0x0800u || c < 0x80u) {
            if (k + 1 >= (int)sizeof e->name) {
                k = -1;
            } else {
                e->name[k++] = (char)(c == '\\' ? '/' : c);
            }
        } else {
            k = put_utf8(e->name, k, (int)sizeof e->name, c);
        }
        if (k < 0) {
            *pos = NG_ZIP_DAMAGED;
            return 0;
        }
    }
    e->name[k] = 0;
    e->method = rd16(h + 10) | (rd16(h + 8) & 1u ? 0x10000u : 0u); /* encrypted: unsupported */
    e->crc = rd32(h + 16);
    e->csize = rd32(h + 20);
    e->usize = rd32(h + 24);
    e->local = rd32(h + 42);
    off += 46u + nlen + rd16(h + 30) + rd16(h + 32);
    *pos = off < end ? (u32)(off - z->dir) : z->dir_size;
    return 1;
}

int ng_zip_extract(const NgZip *z, const NgZipEntry *e, u8 *out)
{
    const u8 *h = z->data + e->local;
    size_t start;
    if ((size_t)e->local + 30u > z->size || rd32(h) != 0x04034B50u) {
        return 0;
    }
    start = (size_t)e->local + 30u + rd16(h + 26) + rd16(h + 28);
    if (start + e->csize > z->size) {
        return 0;
    }
    if (e->method == 0) {
        if (e->csize != e->usize) {
            return 0;
        }
        memcpy(out, z->data + start, e->usize);
    } else if (e->method == 8) {
        if (!ng_inflate(z->data + start, e->csize, out, e->usize)) {
            return 0;
        }
    } else {
        return 0;
    }
    return ng_crc32(out, e->usize) == e->crc;
}

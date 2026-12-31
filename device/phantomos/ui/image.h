/* Pictures: BMP, PNG and JPEG, read from the start to the end and made smaller on the
 * way, so that a large photo does not need more memory than what is kept of it. This has
 * no screen and no files, for tests/test_image.c; ui.c has those. */
#ifndef IMAGE_H
#define IMAGE_H

#include <stdlib.h>
#include <string.h>

#define IMAGE_SIDE 20000   /* pixels, more than any camera has */
#define IMAGE_MOST 400000  /* pixels that are kept, 2 bytes each */
#define JPEG_MOST  3000000 /* bytes for the coefficients of a progressive one */

typedef struct Image
{
    int (*read)(void *from, unsigned char *b, int max); /* 0 at the end, or to stop */
    void *from;
    int width, height;  /* as the file has it */
    int w, h;           /* what is kept */
    int turn, mirror;   /* how to show it: quarters clockwise, and then left to right */
    unsigned short *px; /* red, green and blue with 5, 6 and 5 bits */
    /* the rest is only for reading */
    unsigned char in[1024];
    int at, n, end;
    int from_w, from_h, row; /* the rows that come */
    int up;                  /* the last one first */
    unsigned int *sum;       /* red, green, blue and how many, for each pixel of a row */
    int sum_row;
} Image;

static int image_byte(Image *m)
{
    if (m->at == m->n) {
        m->at = m->n = 0;
        if (!m->end) {
            m->n = m->read(m->from, m->in, sizeof m->in);
        }
        if (m->n <= 0) {
            m->n = 0;
            m->end = 1;
            return 0;
        }
    }
    return m->in[m->at++];
}

static unsigned int image_le(Image *m, int bytes)
{
    unsigned int v = 0;
    int i;

    for (i = 0; i < bytes; i++) {
        v |= (unsigned int)image_byte(m) << (8 * i);
    }
    return v;
}

static unsigned int image_be(Image *m, int bytes)
{
    unsigned int v = 0;

    while (bytes--) {
        v = v << 8 | (unsigned int)image_byte(m);
    }
    return v;
}

static void image_skip(Image *m, unsigned int n)
{
    while (n-- && !m->end) {
        image_byte(m);
    }
}

/* What is kept of a picture with this size */
static void image_fit(int *w, int *h)
{
    int by = 1024; /* the part that stays, in 1/1024 */

    while (by > 1 && (*w * by / 1024) * (*h * by / 1024) > IMAGE_MOST) {
        by--;
    }
    *w = *w * by / 1024;
    *h = *h * by / 1024;
    *w = *w ? *w : 1;
    *h = *h ? *h : 1;
}

/* w and h: of the rows that will come. 0 without memory. */
static int image_begin(Image *m, int w, int h)
{
    m->from_w = m->w = w;
    m->from_h = m->h = h;
    image_fit(&m->w, &m->h);
    m->px = (unsigned short *)calloc((size_t)m->w * (size_t)m->h, 2);
    m->sum = (unsigned int *)calloc((size_t)m->w * 4, sizeof *m->sum);
    m->row = m->sum_row = 0;
    return m->px && m->sum;
}

static unsigned short image_565(unsigned int r, unsigned int g, unsigned int b)
{
    return (unsigned short)((r >> 3) << 11 | (g >> 2) << 5 | b >> 3);
}

static void image_flush(Image *m)
{
    unsigned short *to = m->px + (m->up ? m->h - 1 - m->sum_row : m->sum_row) * m->w;
    unsigned int *s = m->sum;
    unsigned int n = 0, by = 0; /* the phone's processor has no division */
    int i;

    for (i = 0; i < m->w; i++, s += 4) {
        if (s[3] != n && s[3]) {
            n = s[3];
            by = (65535 + n) / n;
        }
        if (s[3]) {
            to[i] = image_565(s[0] * by >> 16, s[1] * by >> 16, s[2] * by >> 16);
        }
    }
    memset(m->sum, 0, (size_t)m->w * 4 * sizeof *m->sum);
}

/* The next row: red, green and blue, a byte each */
static void image_row(Image *m, const unsigned char *rgb)
{
    int y, i, part = 0;
    unsigned int *s = m->sum;

    if (m->row >= m->from_h) {
        return;
    }
    y = m->row++ * m->h / m->from_h;
    if (y != m->sum_row) {
        image_flush(m);
        m->sum_row = y;
    }
    for (i = 0; i < m->from_w; i++, rgb += 3) {
        s[0] += rgb[0];
        s[1] += rgb[1];
        s[2] += rgb[2];
        s[3]++;
        part += m->w;
        if (part >= m->from_w) {
            part -= m->from_w;
            s += 4;
        }
    }
}

static void image_dot(Image *m, int x, int y, const unsigned char *rgb)
{
    m->px[y * m->h / m->from_h * m->w + x * m->w / m->from_w] = image_565(rgb[0], rgb[1], rgb[2]);
}

static int image_size_ok(int w, int h) { return w > 0 && h > 0 && w <= IMAGE_SIDE && h <= IMAGE_SIDE; }

/* --- BMP --- */

/* The part of a pixel that a mask has, as a byte */
static unsigned char bmp_part(unsigned int v, unsigned int mask)
{
    if (!mask) {
        return 0;
    }
    if (!(mask & 0xFF)) {
        mask >>= 8;
        v >>= 8;
    }
    while (!(mask & 1)) {
        mask >>= 1;
        v >>= 1;
    }
    v &= mask;
    while (mask > 0xFF) {
        mask >>= 1;
        v >>= 1;
    }
    return (unsigned char)(mask == 0xFF ? v : v * 255 / mask);
}

/* Packed rows of 4 or 8 bits a pixel */
static void bmp_packed(Image *m, int bits, const unsigned char *colors, unsigned char *rgb)
{
    int x = 0, y = 0, i;

    memset(rgb, 0, (size_t)m->width * 3);
    while (!m->end && y < m->height) {
        int n = image_byte(m), v = image_byte(m), raw = 0, down = 0;

        if (!n && v < 3) {
            if (v == 2) { /* go right and down */
                x += image_byte(m);
                x = x < m->width ? x : m->width;
                down = image_byte(m);
            } else {
                down = v ? m->height : 1;
                x = 0;
            }
            for (; down && y < m->height; down--, y++) {
                image_row(m, rgb);
                memset(rgb, 0, (size_t)m->width * 3);
            }
            continue;
        }
        if (!n) { /* as many as they are */
            n = v;
            raw = 1;
        }
        for (i = 0; i < n; i++) {
            int c;

            if (raw && (bits == 8 || !(i & 1))) {
                v = image_byte(m);
            }
            c = bits == 8 ? v : i & 1 ? v & 15
                                      : v >> 4;
            if (x < m->width) {
                memcpy(rgb + x++ * 3, colors + c * 3, 3);
            }
        }
        if (raw && ((bits == 8 ? n : (n + 1) / 2) & 1)) {
            image_byte(m);
        }
    }
}

static const char *image_bmp(Image *m)
{
    unsigned char colors[256 * 3], *rgb;
    unsigned int start, head, packed = 0, used = 0, mask[3] = { 0, 0, 0 }, read = 14;
    int bits, i, n, x, in_byte;

    memset(colors, 0, sizeof colors);
    image_skip(m, 8); /* the letters are read already */
    start = image_le(m, 4);
    head = image_le(m, 4);
    if (head == 12) {
        m->width = (int)image_le(m, 2);
        m->height = (int)image_le(m, 2);
        image_le(m, 2);
        bits = (int)image_le(m, 2);
    } else if (head >= 40 && head <= 200) {
        m->width = (int)image_le(m, 4);
        m->height = (int)image_le(m, 4);
        image_le(m, 2);
        bits = (int)image_le(m, 2);
        packed = image_le(m, 4);
        image_skip(m, 12);
        used = image_le(m, 4);
        image_le(m, 4);
        read += 40;
        if (packed == 3 || packed == 6) {
            for (i = 0; i < 3; i++) {
                mask[i] = image_le(m, 4);
            }
            read += 12;
        }
    } else {
        return "This kind of BMP is not known here.";
    }
    if (head == 12) {
        read += 12;
    } else if (14 + head > read) {
        image_skip(m, 14 + head - read);
        read = 14 + head;
    }
    m->up = 1;
    if (m->height < 0 && m->height >= -IMAGE_SIDE) {
        m->up = 0;
        m->height = -m->height;
    }
    if (!image_size_ok(m->width, m->height)) {
        return "This picture is too large, or damaged.";
    }
    if ((bits != 1 && bits != 4 && bits != 8 && bits != 16 && bits != 24 && bits != 32) || (packed == 1 && bits != 8) || (packed == 2 && bits != 4) || (packed > 3 && packed != 6)) {
        return "This kind of BMP is not known here.";
    }
    if (bits <= 8) {
        n = used && used < 1u << bits ? (int)used : 1 << bits;
        for (i = 0; i < n; i++) {
            if (head == 12 && start < read + 3) {
                break;
            }
            colors[i * 3 + 2] = (unsigned char)image_byte(m);
            colors[i * 3 + 1] = (unsigned char)image_byte(m);
            colors[i * 3] = (unsigned char)image_byte(m);
            if (head != 12) {
                image_byte(m);
            }
            read += head == 12 ? 3 : 4;
        }
    } else if (!mask[0] && !mask[1] && !mask[2]) {
        mask[0] = bits == 16 ? 0x7C00 : 0xFF0000;
        mask[1] = bits == 16 ? 0x3E0 : 0xFF00;
        mask[2] = bits == 16 ? 0x1F : 0xFF;
    }
    if (start > read) {
        image_skip(m, start - read);
    }
    rgb = (unsigned char *)malloc((size_t)m->width * 3);
    if (!rgb || !image_begin(m, m->width, m->height)) {
        free(rgb);
        return "There is not enough memory for this picture.";
    }
    if (packed == 1 || packed == 2) {
        bmp_packed(m, bits, colors, rgb);
        free(rgb);
        return NULL;
    }
    in_byte = bits <= 8 ? 8 / bits : 1;
    for (n = 0; n < m->height && !m->end; n++) {
        unsigned int v = 0;

        for (x = 0; x < m->width; x++) {
            unsigned char *to = rgb + x * 3;

            if (bits <= 8) {
                int k = x & (in_byte - 1);

                v = k ? v : (unsigned int)image_byte(m);
                memcpy(to, colors + (v >> (8 - bits - k * bits) & ((1u << bits) - 1)) * 3, 3);
            } else if (bits == 24) {
                to[2] = (unsigned char)image_byte(m);
                to[1] = (unsigned char)image_byte(m);
                to[0] = (unsigned char)image_byte(m);
            } else {
                v = image_le(m, bits / 8);
                for (i = 0; i < 3; i++) {
                    to[i] = bmp_part(v, mask[i]);
                }
            }
        }
        image_skip(m, (unsigned int)(-((m->width * bits + 7) / 8) & 3));
        if (!m->end) {
            image_row(m, rgb);
        }
    }
    free(rgb);
    return NULL;
}

/* --- PNG --- */

typedef struct Huffman
{
    unsigned short count[16], symbol[288];
    unsigned short fast[512]; /* for the next 9 bits: symbol and length */
} Huffman;

typedef struct Png
{
    Image *m;
    unsigned int left; /* of the piece of data */
    unsigned int hold;
    int held;
    int depth, kind, lace; /* bits, colours, Adam7 */
    int parts;             /* of a pixel */
    int pass, y, at, bytes, unit, filter, done;
    int pass_w, pass_h;
    unsigned char *row, *above, *rgb;
    unsigned char colors[256][4];
    int clear[3]; /* the one colour that is see-through, or -1 */
    unsigned int out;
    Huffman codes, distances;
    unsigned char window[32768];
} Png;

/* The next byte of the data, which can be in several pieces */
static int png_byte(Png *p)
{
    while (!p->left) {
        image_skip(p->m, 4); /* the check sum */
        p->left = image_be(p->m, 4);
        if (image_be(p->m, 4) != 0x49444154 || p->m->end) { /* IDAT */
            p->m->end = 1;
            return 0;
        }
    }
    p->left--;
    return image_byte(p->m);
}

static int png_bits(Png *p, int n)
{
    int v;

    while (p->held < n) {
        p->hold |= (unsigned int)png_byte(p) << p->held;
        p->held += 8;
    }
    v = (int)(p->hold & ((1u << n) - 1));
    p->hold >>= n;
    p->held -= n;
    return v;
}

static const int png_x0[] = { 0, 4, 0, 2, 0, 1, 0 }, png_y0[] = { 0, 0, 4, 0, 2, 0, 1 };
static const int png_dx[] = { 8, 8, 4, 4, 2, 2, 1 }, png_dy[] = { 8, 8, 8, 4, 4, 2, 2 };

/* Sizes for the pass, or the next one that has any pixels */
static void png_pass(Png *p)
{
    for (; p->pass < 7; p->pass++) {
        p->pass_w = p->lace ? (p->m->width - png_x0[p->pass] + png_dx[p->pass] - 1) / png_dx[p->pass] : p->m->width;
        p->pass_h = p->lace ? (p->m->height - png_y0[p->pass] + png_dy[p->pass] - 1) / png_dy[p->pass] : p->m->height;
        if (p->pass_w > 0 && p->pass_h > 0) {
            break;
        }
    }
    if (p->pass == 7) {
        p->done = 1;
        return;
    }
    p->bytes = (p->pass_w * p->parts * p->depth + 7) / 8;
    p->y = 0;
    p->at = -1;
    memset(p->above, 0, (size_t)p->bytes);
}

static void png_next(Png *p)
{
    unsigned char *t = p->row;

    p->row = p->above;
    p->above = t;
    p->at = -1;
    if (++p->y == p->pass_h) {
        p->pass = p->lace ? p->pass + 1 : 7;
        png_pass(p);
    }
}

/* A whole row is there: undo its filter, then make colours of it. */
static void png_row(Png *p)
{
    const unsigned char *up = p->above;
    unsigned char *r = p->row;
    int i, k, unit = p->unit;

    for (i = 0; i < unit && p->filter; i++) { /* with nothing to the left */
        int b = up[i];

        r[i] = (unsigned char)(r[i] + (p->filter == 2 || p->filter == 4 ? b : p->filter == 3 ? b / 2
                                                                                             : 0));
    }
    if (p->filter == 1) {
        for (; i < p->bytes; i++) {
            r[i] = (unsigned char)(r[i] + r[i - unit]);
        }
    } else if (p->filter == 2) {
        for (; i < p->bytes; i++) {
            r[i] = (unsigned char)(r[i] + up[i]);
        }
    } else if (p->filter == 3) {
        for (; i < p->bytes; i++) {
            r[i] = (unsigned char)(r[i] + (r[i - unit] + up[i]) / 2);
        }
    } else if (p->filter == 4) {
        for (; i < p->bytes; i++) {
            int a = r[i - unit], b = up[i], c = up[i - unit], pa = abs(b - c), pb = abs(a - c), pc = abs(a + b - 2 * c);

            r[i] = (unsigned char)(r[i] + (pa <= pb && pa <= pc ? a : pb <= pc ? b
                                                                               : c));
        }
    }
    if (p->kind == 2 && p->depth == 8 && p->clear[0] < 0 && !p->lace) { /* most are like that */
        image_row(p->m, r);
        png_next(p);
        return;
    }
    for (i = 0; i < p->pass_w; i++) {
        unsigned char *to = p->rgb + i * 3;
        int v[4] = { 0, 0, 0, 0 }, alpha = 255;

        for (k = 0; k < p->parts && p->depth == 8; k++) {
            v[k] = r[i * p->parts + k];
        }
        for (; k < p->parts; k++) {
            int bit = (i * p->parts + k) * p->depth;

            v[k] = p->depth == 16 ? r[bit / 8] << 8 | r[bit / 8 + 1] : r[bit / 8] >> (8 - p->depth - bit % 8) & ((1 << p->depth) - 1);
        }
        if (p->kind == 3) {
            const unsigned char *c = p->colors[v[0]];

            to[0] = c[0];
            to[1] = c[1];
            to[2] = c[2];
            alpha = c[3];
        } else {
            int full = (1 << p->depth) - 1, color = p->kind & 2;

            if (p->clear[0] == v[0] && (!color || (p->clear[1] == v[1] && p->clear[2] == v[2]))) {
                alpha = 0;
            }
            if (p->kind & 4) {
                alpha = p->depth == 8 ? v[p->parts - 1] : v[p->parts - 1] * 255 / full;
            }
            for (k = 0; k < 3; k++) {
                to[k] = (unsigned char)(p->depth == 8 ? v[color ? k : 0] : v[color ? k : 0] * 255 / full);
            }
        }
        if (alpha < 255) { /* paper behind it */
            for (k = 0; k < 3; k++) {
                to[k] = (unsigned char)((to[k] * alpha + 255 * (255 - alpha)) / 255);
            }
        }
        if (p->lace) {
            image_dot(p->m, png_x0[p->pass] + i * png_dx[p->pass], png_y0[p->pass] + p->y * png_dy[p->pass], to);
        }
    }
    if (!p->lace) {
        image_row(p->m, p->rgb);
    }
    png_next(p);
}

static void png_out(Png *p, int b)
{
    p->window[p->out++ & 32767] = (unsigned char)b;
    if (p->done) {
        return;
    }
    if (p->at < 0) {
        p->filter = b;
        p->at = 0;
    } else {
        p->row[p->at++] = (unsigned char)b;
    }
    if (p->at == p->bytes) {
        png_row(p);
    }
}

static void huffman_make(Huffman *h, const unsigned char *length, int n)
{
    int i, k, bit, code = 0, s = 0, at[16];

    memset(h->count, 0, sizeof h->count);
    for (i = 0; i < n; i++) {
        h->count[length[i]]++;
    }
    h->count[0] = 0;
    for (at[1] = 0, i = 1; i < 15; i++) {
        at[i + 1] = at[i] + h->count[i];
    }
    for (i = 0; i < n; i++) {
        if (length[i]) {
            h->symbol[at[length[i]]++] = (unsigned short)i;
        }
    }
    memset(h->fast, 0, sizeof h->fast);
    for (i = 1; i < 10; i++, code <<= 1) {
        for (k = 0; k < h->count[i]; k++, code++) {
            int turned = 0; /* the first bit is the lowest */

            for (bit = 0; bit < i; bit++) {
                turned |= (code >> bit & 1) << (i - 1 - bit);
            }
            for (; turned < 512; turned += 1 << i) {
                h->fast[turned] = (unsigned short)(h->symbol[s] << 4 | i);
            }
            s++;
        }
    }
}

/* -1 if there is no such code */
static int huffman_get(Png *p, const Huffman *h)
{
    int code = 0, first = 0, at = 0, i;

    if (p->held < 9 && p->left > 4) { /* near the end bit by bit, to read nothing behind it */
        p->hold |= (unsigned int)png_byte(p) << p->held;
        p->held += 8;
        if (p->held < 9) {
            p->hold |= (unsigned int)png_byte(p) << p->held;
            p->held += 8;
        }
    }
    i = p->held < 9 ? 0 : h->fast[p->hold & 511];
    if (i) {
        p->hold >>= i & 15;
        p->held -= i & 15;
        return i >> 4;
    }
    for (i = 1; i < 16; i++) {
        code |= png_bits(p, 1);
        if (code - h->count[i] < first) {
            return h->symbol[at + code - first];
        }
        at += h->count[i];
        first = (first + h->count[i]) << 1;
        code <<= 1;
    }
    return -1;
}

static void png_inflate(Png *p)
{
    static const unsigned short length[] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
    static const unsigned short distance[] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
    static const unsigned char order[] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    unsigned char l[320];
    int last = 0, n, i;

    png_bits(p, 16);
    while (!last && !p->done && !p->m->end) {
        int kind;

        last = png_bits(p, 1);
        kind = png_bits(p, 2);
        if (!kind) { /* as it is */
            png_bits(p, p->held & 7);
            n = png_bits(p, 16);
            png_bits(p, 16);
            while (n-- && !p->m->end) {
                png_out(p, png_bits(p, 8));
            }
            continue;
        } else if (kind == 1) {
            for (i = 0; i < 288; i++) {
                l[i] = i < 144 ? 8 : i < 256 ? 9
                                 : i < 280   ? 7
                                             : 8;
            }
            huffman_make(&p->codes, l, 288);
            memset(l, 5, 30);
            huffman_make(&p->distances, l, 30);
        } else if (kind == 2) {
            int codes = png_bits(p, 5) + 257, distances = png_bits(p, 5) + 1, k = png_bits(p, 4) + 4;

            memset(l, 0, sizeof l);
            for (i = 0; i < k; i++) {
                l[order[i]] = (unsigned char)png_bits(p, 3);
            }
            if (codes > 286) {
                return;
            }
            huffman_make(&p->codes, l, 19);
            memset(l, 0, sizeof l);
            for (i = 0; i < codes + distances;) {
                int s = huffman_get(p, &p->codes), v = 0;

                if (s < 0 || p->m->end || (s == 16 && !i)) {
                    return;
                }
                if (s < 16) {
                    l[i++] = (unsigned char)s;
                    continue;
                }
                v = s == 16 ? l[i - 1] : 0;
                n = s == 16 ? 3 + png_bits(p, 2) : s == 17 ? 3 + png_bits(p, 3)
                                                           : 11 + png_bits(p, 7);
                while (n-- && i < codes + distances) {
                    l[i++] = (unsigned char)v;
                }
            }
            huffman_make(&p->codes, l, codes);
            huffman_make(&p->distances, l + codes, distances);
        } else {
            return;
        }
        while (!p->done && !p->m->end) {
            int s = huffman_get(p, &p->codes), d;

            if (s < 0 || s > 285) {
                return;
            }
            if (s < 256) {
                png_out(p, s);
                continue;
            }
            if (s == 256) {
                break;
            }
            s -= 257;
            n = length[s] + (s < 8 || s == 28 ? 0 : png_bits(p, s / 4 - 1));
            d = huffman_get(p, &p->distances);
            if (d < 0 || d > 29) {
                return;
            }
            d = distance[d] + (d < 4 ? 0 : png_bits(p, d / 2 - 1));
            while (n--) {
                png_out(p, p->window[(p->out - (unsigned int)d) & 32767]);
            }
        }
    }
}

static const char *image_png(Image *m)
{
    static const unsigned char parts[] = { 1, 0, 3, 1, 2, 0, 4 };
    const char *error = "This PNG is damaged.";
    Png *p = (Png *)malloc(sizeof *p);
    int i;

    if (!p) {
        return "There is not enough memory for this picture.";
    }
    memset(p, 0, sizeof *p);
    p->m = m;
    image_skip(m, 6 + 8); /* the rest of its sign, and the first piece's head */
    m->width = (int)image_be(m, 4);
    m->height = (int)image_be(m, 4);
    p->depth = image_byte(m);
    p->kind = image_byte(m);
    image_skip(m, 2);
    p->lace = image_byte(m);
    image_skip(m, 4);
    p->clear[0] = -1;
    if (!image_size_ok(m->width, m->height) || p->kind > 6 || !parts[p->kind] || (p->depth != 1 && p->depth != 2 && p->depth != 4 && p->depth != 8 && p->depth != 16) || (p->kind == 3 && p->depth > 8)) {
        free(p);
        return m->width > IMAGE_SIDE || m->height > IMAGE_SIDE ? "This picture is too large, or damaged." : error;
    }
    p->parts = parts[p->kind];
    while (!m->end) {
        unsigned int n = image_be(m, 4), name = image_be(m, 4), k = 0;

        if (name == 0x49444154) { /* IDAT */
            p->left = n;
            break;
        } else if (name == 0x504C5445) { /* PLTE */
            for (; k + 3 <= n && k < 768; k += 3) {
                for (i = 0; i < 3; i++) {
                    p->colors[k / 3][i] = (unsigned char)image_byte(m);
                }
                p->colors[k / 3][3] = 255;
            }
        } else if (name == 0x74524E53 && p->kind == 3) { /* tRNS */
            for (; k < n && k < 256; k++) {
                p->colors[k][3] = (unsigned char)image_byte(m);
            }
        } else if (name == 0x74524E53) {
            for (; k + 2 <= n && k < 6; k += 2) {
                p->clear[k / 2] = (int)image_be(m, 2);
            }
        }
        image_skip(m, n - k);
        image_skip(m, 4);
    }
    i = (m->width * p->parts * p->depth + 7) / 8;
    p->unit = p->parts * p->depth / 8;
    p->unit = p->unit ? p->unit : 1;
    p->row = (unsigned char *)malloc((size_t)i);
    p->above = (unsigned char *)malloc((size_t)i);
    p->rgb = (unsigned char *)malloc((size_t)m->width * 3);
    if (m->end) {
        /* nothing in it */
    } else if (!p->row || !p->above || !p->rgb || !image_begin(m, m->width, m->height)) {
        error = "There is not enough memory for this picture.";
    } else {
        png_pass(p);
        png_inflate(p);
        error = NULL;
    }
    free(p->row);
    free(p->above);
    free(p->rgb);
    free(p);
    return error;
}

/* --- JPEG: baseline and progressive, with Huffman codes --- */

typedef struct JpegCodes
{
    unsigned char count[17], symbol[256];
    unsigned short fast[256]; /* for the next 8 bits: length and symbol */
} JpegCodes;

typedef struct JpegPart /* brightness and the two colours */
{
    int id, across, down, table, dc, ac;
    int last;           /* DC of the block before */
    int blocks_w;       /* with those that only fill the last unit */
    int own_w, own_h;   /* those of a scan with this part alone */
    short *kept;        /* coefficients: size x size for each block */
    unsigned int *used; /* a bit for each that is not 0, two words a block */
    unsigned char *strip;
    int strip_w;
} JpegPart;

typedef struct Jpeg
{
    Image *m;
    int parts, progressive, most_across, most_down, units_w, units_h;
    int size; /* pixels that become of a block's 8, both ways: 8, 4, 2, 1 */
    int restart, transform, broken;
    unsigned int hold;
    int held, marker, run;
    int first, last, high, low; /* of a progressive scan */
    JpegPart part[4];
    unsigned short table[4][64];
    JpegCodes codes[8];
    int wave[8][8]; /* [pixel][coefficient], in 1/8192 */
    unsigned char *rgb;
} Jpeg;

static const unsigned char jpeg_order[64] = { 0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
                                              35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63 };

static void jpeg_fill(Jpeg *j)
{
    while (j->held <= 24) {
        int b = 0;

        if (!j->marker && !j->m->end) {
            b = image_byte(j->m);
            if (b == 0xFF) {
                int c;

                do {
                    c = image_byte(j->m);
                } while (c == 0xFF && !j->m->end);
                if (c) { /* the data ends here; zeros from now on */
                    j->marker = c;
                    b = 0;
                }
            }
        }
        j->hold |= (unsigned int)b << (24 - j->held);
        j->held += 8;
    }
}

static int jpeg_bits(Jpeg *j, int n)
{
    int v;

    if (!n) {
        return 0;
    }
    if (j->held < n) {
        jpeg_fill(j);
    }
    v = (int)(j->hold >> (32 - n));
    j->hold <<= n;
    j->held -= n;
    return v;
}

/* A number of n bits, whose first says if it is positive */
static int jpeg_number(Jpeg *j, int n)
{
    int v = jpeg_bits(j, n);

    return n && v < 1 << (n - 1) ? v - (1 << n) + 1 : v;
}

static int jpeg_code(Jpeg *j, const JpegCodes *h)
{
    int code, first = 0, at = 0, i;

    if (j->held < 16) {
        jpeg_fill(j);
    }
    i = h->fast[j->hold >> 24];
    if (i) {
        jpeg_bits(j, i >> 8);
        return i & 255;
    }
    for (i = 1; i < 17; i++) {
        code = (int)(j->hold >> (32 - i));
        if (code - h->count[i] < first) {
            jpeg_bits(j, i);
            return h->symbol[(at + code - first) & 255];
        }
        at += h->count[i];
        first = (first + h->count[i]) << 1;
    }
    j->broken = 1;
    return 0;
}

static void jpeg_codes(Image *m, Jpeg *j, int left)
{
    while (left >= 17 && !m->end) {
        int which = image_byte(m), n = 0, i, k, code = 0, at = 0;
        JpegCodes *h = &j->codes[(which >> 4 & 1) * 4 + (which & 3)];

        memset(h, 0, sizeof *h);
        for (i = 1; i < 17; i++) {
            h->count[i] = (unsigned char)image_byte(m);
            n += h->count[i];
        }
        for (i = 0; i < n; i++) {
            k = image_byte(m);
            if (i < 256) {
                h->symbol[i] = (unsigned char)k;
            }
        }
        for (i = 1; i < 9; i++, code <<= 1) {
            for (k = 0; k < h->count[i]; k++, code++, at++) {
                int from = code << (8 - i), to = (code + 1) << (8 - i);

                for (; from < to && from < 256; from++) {
                    h->fast[from] = (unsigned short)(i << 8 | h->symbol[at & 255]);
                }
            }
        }
        left -= 17 + n;
    }
}

static int jpeg_limit(int v) { return v < -32768 ? -32768 : v > 32767 ? 32767
                                                                      : v; }

/* c has size x size coefficients, multiplied already */
static void jpeg_pixels(const Jpeg *j, const int *c, unsigned char *to, int step)
{
    int n = j->size, x, y, k, mid[64];

    for (x = 0; x < n; x++) {
        int any = 0;

        for (k = 1; k < n; k++) {
            any |= c[k * n + x];
        }
        for (y = 0; y < n; y++) {
            int v = c[x] * j->wave[0][0];

            for (k = 1; any && k < n; k++) {
                v += c[k * n + x] * j->wave[y][k];
            }
            mid[y * n + x] = jpeg_limit((v + 512) >> 10); /* 3 bits more than whole numbers */
        }
    }
    for (y = 0; y < n; y++, to += step) {
        const int *r = mid + y * n;

        for (x = 0; x < n; x++) {
            int v = r[0] * j->wave[0][0];

            for (k = 1; k < n; k++) {
                v += r[k] * j->wave[x][k];
            }
            v = ((v + (1 << 15)) >> 16) + 128;
            to[x] = (unsigned char)(v < 0 ? 0 : v > 255 ? 255
                                                        : v);
        }
    }
}

/* A block of a picture whose blocks come one after the other */
static void jpeg_block(Jpeg *j, JpegPart *p, int *c)
{
    const unsigned short *q = j->table[p->table];
    int k, n = j->size;

    memset(c, 0, (size_t)(n * n) * sizeof *c);
    p->last = jpeg_limit(p->last + jpeg_number(j, jpeg_code(j, &j->codes[p->dc]) & 15));
    c[0] = jpeg_limit(p->last * q[0]);
    for (k = 1; k < 64; k++) {
        int s = jpeg_code(j, &j->codes[4 + p->ac]), v, z;

        k += s >> 4;
        if (!(s & 15)) {
            if (s >> 4 != 15) {
                break;
            }
            continue;
        }
        v = jpeg_number(j, s & 15);
        if (k > 63) {
            break;
        }
        z = jpeg_order[k];
        if ((z & 7) < n && z >> 3 < n) {
            c[(z >> 3) * n + (z & 7)] = jpeg_limit(v * q[k]);
        }
    }
}

/* Where a coefficient is kept, or NULL if it is only noted that it is not 0 */
static short *jpeg_place(const Jpeg *j, short *block, int k)
{
    int z = jpeg_order[k], n = j->size;

    return (z & 7) < n && z >> 3 < n ? block + (z >> 3) * n + (z & 7) : NULL;
}

/* One more bit for the coefficients that are not 0 */
static void jpeg_finer(Jpeg *j, short *block, int k)
{
    short *c = jpeg_place(j, block, k);

    if (jpeg_bits(j, 1) && c) {
        *c = (short)jpeg_limit(*c + (*c < 0 ? -(1 << j->low) : 1 << j->low));
    }
}

/* A block of one of many scans: its coefficients are kept */
static void jpeg_kept(Jpeg *j, JpegPart *p, short *block, unsigned int *used)
{
    int k = j->first, s, r, v = 0;

    if (!j->progressive) { /* scans for each colour, but whole ones */
        p->last = jpeg_limit(p->last + jpeg_number(j, jpeg_code(j, &j->codes[p->dc]) & 15));
        block[0] = (short)p->last;
        k = 1;
    } else if (!k) {
        if (j->high) {
            block[0] = (short)(block[0] | jpeg_bits(j, 1) << j->low);
        } else {
            p->last = jpeg_limit(p->last + jpeg_number(j, jpeg_code(j, &j->codes[p->dc]) & 15));
            block[0] = (short)jpeg_limit(p->last * (1 << j->low));
        }
        return;
    }
    if (!j->high) {
        if (j->run) {
            j->run--;
            return;
        }
        for (; k <= j->last; k++) {
            short *c;

            s = jpeg_code(j, &j->codes[4 + p->ac]);
            r = s >> 4;
            if (!(s & 15)) {
                if (r < 15) {
                    j->run = j->progressive ? (1 << r) - 1 + jpeg_bits(j, r) : 0;
                    break;
                }
                k += 15;
                continue;
            }
            k += r;
            v = jpeg_number(j, s & 15);
            if (k > 63) {
                break;
            }
            used[k >> 5] |= 1u << (k & 31);
            c = jpeg_place(j, block, k);
            if (c) {
                *c = (short)jpeg_limit(v * (1 << j->low));
            }
        }
        return;
    }
    if (!j->run) {
        for (; k <= j->last; k++) {
            s = jpeg_code(j, &j->codes[4 + p->ac]);
            r = s >> 4;
            if (s & 15) {
                v = jpeg_bits(j, 1) ? 1 : -1;
            } else if (r < 15) {
                j->run = (1 << r) + jpeg_bits(j, r);
                break;
            }
            for (; k <= j->last; k++) { /* past r that are 0 */
                if (used[k >> 5] >> (k & 31) & 1) {
                    jpeg_finer(j, block, k);
                } else if (!r--) {
                    break;
                }
            }
            if (s & 15 && k <= j->last) {
                short *c = jpeg_place(j, block, k);

                used[k >> 5] |= 1u << (k & 31);
                if (c) {
                    *c = (short)(v * (1 << j->low));
                }
            }
        }
    }
    if (j->run) {
        for (; k <= j->last; k++) {
            if (used[k >> 5] >> (k & 31) & 1) {
                jpeg_finer(j, block, k);
            }
        }
        j->run--;
    }
}

/* The rows of a line of units */
static void jpeg_rows(Jpeg *j)
{
    int y, x, i, w = j->m->from_w, h = j->most_down * j->size, half[4];

    for (i = 0; i < j->parts; i++) {
        half[i] = j->part[i].across == j->most_across ? 0 : 2 * j->part[i].across == j->most_across ? 1
                                                                                                    : 2;
    }
    for (y = 0; y < h; y++) {
        const unsigned char *r[4] = { NULL, NULL, NULL, NULL };
        unsigned char *to = j->rgb;

        for (i = 0; i < j->parts; i++) {
            r[i] = j->part[i].strip + y * j->part[i].down / j->most_down * j->part[i].strip_w;
        }
        for (x = 0; x < w; x++, to += 3) {
            int v[4], k;

            for (i = 0; i < j->parts; i++) {
                v[i] = r[i][half[i] == 1 ? x >> 1 : half[i] ? x * j->part[i].across / j->most_across
                                                            : x];
            }
            if (j->parts < 3) {
                to[0] = to[1] = to[2] = (unsigned char)v[0];
                continue;
            }
            if (j->transform) {
                int b = v[1] - 128, c = v[2] - 128, a = v[0];

                v[0] = a + ((91881 * c + 32768) >> 16);
                v[1] = a - ((22554 * b + 46802 * c + 32768) >> 16);
                v[2] = a + ((116130 * b + 32768) >> 16);
            }
            for (k = 0; k < 3; k++) {
                int c = v[k] < 0 ? 0 : v[k] > 255 ? 255
                                                  : v[k];

                to[k] = (unsigned char)(j->parts == 4 ? c * v[3] / 255 : c); /* printers' colours, upside down as Adobe has them */
            }
        }
        image_row(j->m, j->rgb);
    }
}

/* The next byte that begins a marker; restarts do not count. */
static int jpeg_marker(Jpeg *j)
{
    int b = j->marker;

    j->marker = 0;
    while (!b && !j->m->end) {
        if (image_byte(j->m) == 0xFF) {
            do {
                b = image_byte(j->m);
            } while (b == 0xFF && !j->m->end);
        }
        if (b >= 0xD0 && b <= 0xD8) {
            b = 0;
        }
    }
    return b;
}

static void jpeg_reset(Jpeg *j)
{
    int i;

    j->hold = 0;
    j->held = j->run = 0;
    for (i = 0; i < j->parts; i++) {
        j->part[i].last = 0;
    }
}

static void jpeg_scan(Jpeg *j, JpegPart **scan, int n, int direct)
{
    int alone = n == 1, w = alone ? scan[0]->own_w : j->units_w, h = alone ? scan[0]->own_h : j->units_h;
    int x, y, i, a, d, left = j->restart, c[64];

    if (direct) { /* one part: its units are blocks, but for this all count */
        alone = 0;
        w = j->units_w;
        h = j->units_h;
    }
    jpeg_reset(j);
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            if (j->restart && !left--) {
                int b = j->marker;

                while (!b && !j->m->end) { /* up to the next one */
                    if (image_byte(j->m) == 0xFF) {
                        b = image_byte(j->m);
                    }
                }
                if (b < 0xD0 || b > 0xD7) {
                    j->marker = b;
                    return;
                }
                j->marker = 0;
                jpeg_reset(j);
                left = j->restart - 1;
            }
            for (i = 0; i < n; i++) {
                JpegPart *p = scan[i];

                for (d = 0; d < (alone ? 1 : p->down); d++) {
                    for (a = 0; a < (alone ? 1 : p->across); a++) {
                        int bx = alone ? x : x * p->across + a, by = alone ? y : y * p->down + d;

                        if (direct) {
                            jpeg_block(j, p, c);
                            jpeg_pixels(j, c, p->strip + (d * p->strip_w + bx) * j->size, p->strip_w);
                        } else {
                            int at = by * p->blocks_w + bx;

                            jpeg_kept(j, p, p->kept + at * j->size * j->size, p->used + at * 2);
                        }
                    }
                }
            }
            if (j->broken || (j->m->end && !j->marker && !j->hold)) {
                return;
            }
        }
        if (direct) {
            jpeg_rows(j);
        }
    }
}

/* Pixels out of the coefficients that were kept */
static void jpeg_finish(Jpeg *j)
{
    int y, i, d, x, k, n = j->size, c[64];

    for (y = 0; y < j->units_h; y++) {
        for (i = 0; i < j->parts; i++) {
            JpegPart *p = &j->part[i];
            int q[64];

            for (k = 0; k < 64; k++) {
                int z = jpeg_order[k];

                if ((z & 7) < n && z >> 3 < n) {
                    q[(z >> 3) * n + (z & 7)] = j->table[p->table][k];
                }
            }
            for (d = 0; d < p->down; d++) {
                for (x = 0; x < p->blocks_w; x++) {
                    const short *s = p->kept + ((y * p->down + d) * p->blocks_w + x) * n * n;

                    for (k = 0; k < n * n; k++) {
                        c[k] = jpeg_limit(s[k] * q[k]);
                    }
                    jpeg_pixels(j, c, p->strip + (d * p->strip_w + x) * n, p->strip_w);
                }
            }
        }
        jpeg_rows(j);
    }
}

/* How a photo was held, out of its Exif data */
static void jpeg_exif(Image *m, int left)
{
    unsigned char b[512];
    int n = left < (int)sizeof b ? left : (int)sizeof b, i, big, at, k;

    for (i = 0; i < n; i++) {
        b[i] = (unsigned char)image_byte(m);
    }
    image_skip(m, (unsigned int)(left - n));
    if (n < 24 || memcmp(b, "Exif", 4)) {
        return;
    }
    big = b[6] == 'M';
#define EXIF2(p) (big ? b[p] << 8 | b[(p) + 1] : b[(p) + 1] << 8 | b[p])
    at = 6 + (big ? EXIF2(12) : EXIF2(10));
    if (at + 2 > n) {
        return;
    }
    k = EXIF2(at);
    for (at += 2; k-- && at + 12 <= n; at += 12) {
        if (EXIF2(at) == 0x112) {
            static const unsigned char how[9] = { 0, 0, 4, 2, 6, 5, 1, 7, 3 }; /* quarters, 4: mirrored */
            int v = EXIF2(at + 8);

            if (v > 0 && v < 9) {
                m->turn = how[v] & 3;
                m->mirror = how[v] >> 2;
            }
        }
    }
#undef EXIF2
}

/* Memory for the picture, once all about it is known. 0 without enough. */
static int jpeg_begin(Jpeg *j, int direct)
{
    static const short cosine[9] = { 8192, 8035, 7568, 6811, 5793, 4551, 3135, 1598, 0 };
    Image *m = j->m;
    int w = m->width, h = m->height, i, x, k, n;

    image_fit(&w, &h);
    for (n = 8; n > 1 && (m->width * (n / 2) + 7) / 8 >= w && (m->height * (n / 2) + 7) / 8 >= h; n /= 2) {
    }
    for (; !direct; n /= 2) {
        long long bytes = 0;

        for (i = 0; i < j->parts; i++) {
            bytes += (long long)j->part[i].blocks_w * j->units_h * j->part[i].down * (8 + 2 * n * n);
        }
        if (bytes <= JPEG_MOST) {
            break;
        } else if (n == 1) {
            return 0;
        }
    }
    j->size = n;
    for (x = 0; x < n; x++) {
        for (k = 0; k < n; k++) {
            int a = (2 * x + 1) * k * (8 / n) & 31;

            a = a > 16 ? 32 - a : a;
            j->wave[x][k] = k ? (a > 8 ? -cosine[16 - a] : cosine[a]) / 2 : 5793 / 2;
        }
    }
    for (i = 0; i < j->parts; i++) {
        JpegPart *p = &j->part[i];
        size_t all = (size_t)(p->blocks_w * j->units_h * p->down);

        p->strip_w = p->blocks_w * n;
        p->strip = (unsigned char *)calloc((size_t)(p->strip_w * p->down * n), 1);
        if (!direct) {
            p->kept = (short *)calloc(all * (size_t)(n * n), sizeof *p->kept);
            p->used = (unsigned int *)calloc(all * 2, sizeof *p->used);
        }
        if (!p->strip || (!direct && (!p->kept || !p->used))) {
            return 0;
        }
    }
    w = (m->width * n + 7) / 8;
    h = (m->height * n + 7) / 8;
    j->rgb = (unsigned char *)malloc((size_t)w * 3);
    return j->rgb && image_begin(m, w, h);
}

static const char *jpeg_frame(Jpeg *j)
{
    Image *m = j->m;
    int i, bits;

    bits = image_byte(m);
    m->height = (int)image_be(m, 2);
    m->width = (int)image_be(m, 2);
    j->parts = image_byte(m);
    if (!image_size_ok(m->width, m->height) || bits != 8 || (j->parts != 1 && j->parts != 3 && j->parts != 4)) {
        j->parts = 0;
        return "This kind of JPEG is not known here.";
    }
    j->most_across = j->most_down = 1;
    for (i = 0; i < j->parts; i++) {
        JpegPart *p = &j->part[i];
        int v;

        p->id = image_byte(m);
        v = image_byte(m);
        p->across = v >> 4;
        p->down = v & 15;
        p->table = image_byte(m) & 3;
        if (!p->across || !p->down || p->across > 4 || p->down > 4) {
            j->parts = 0;
            return "This JPEG is damaged.";
        }
        if (j->parts == 1) { /* it makes no difference then */
            p->across = p->down = 1;
        }
        j->most_across = p->across > j->most_across ? p->across : j->most_across;
        j->most_down = p->down > j->most_down ? p->down : j->most_down;
    }
    j->units_w = (m->width + 8 * j->most_across - 1) / (8 * j->most_across);
    j->units_h = (m->height + 8 * j->most_down - 1) / (8 * j->most_down);
    for (i = 0; i < j->parts; i++) {
        JpegPart *p = &j->part[i];

        p->blocks_w = j->units_w * p->across;
        p->own_w = ((m->width * p->across + j->most_across - 1) / j->most_across + 7) / 8;
        p->own_h = ((m->height * p->down + j->most_down - 1) / j->most_down + 7) / 8;
    }
    return NULL;
}

static const char *jpeg_read(Jpeg *j)
{
    Image *m = j->m;
    const char *error;
    int i, k, begun = 0;

    j->transform = -1;
    while (!m->end && !j->broken) {
        int b = jpeg_marker(j), left;

        if (m->end || b == 0xD9) {
            break;
        }
        left = (int)image_be(m, 2) - 2;
        if (left < 0) {
            break;
        }
        if (b == 0xC4) {
            jpeg_codes(m, j, left);
        } else if (b == 0xDB) {
            while (left >= 65) {
                int t = image_byte(m), wide = t >> 4 ? 2 : 1;

                for (i = 0; i < 64; i++) {
                    j->table[t & 3][i] = (unsigned short)image_be(m, wide);
                }
                left -= 1 + 64 * wide;
            }
        } else if (b == 0xDD) {
            j->restart = (int)image_be(m, 2);
        } else if (b == 0xE1 && !begun) {
            jpeg_exif(m, left);
        } else if (b == 0xEE && left >= 12) {
            image_skip(m, 11);
            j->transform = image_byte(m);
            image_skip(m, (unsigned int)left - 12);
        } else if (b >= 0xC0 && b <= 0xC2 && !j->parts) {
            j->progressive = b == 0xC2;
            error = jpeg_frame(j);
            if (error) {
                return error;
            }
        } else if (b >= 0xC3 && b <= 0xCF && b != 0xC8 && b != 0xCC) {
            return "This kind of JPEG is not known here.";
        } else if (b == 0xDA && j->parts) {
            JpegPart *scan[4];
            int n = image_byte(m), direct;

            if (n < 1 || n > j->parts) {
                break;
            }
            for (i = 0; i < n; i++) {
                int id = image_byte(m), c = image_byte(m);

                scan[i] = NULL;
                for (k = 0; k < j->parts; k++) {
                    if (j->part[k].id == id) {
                        scan[i] = &j->part[k];
                        scan[i]->dc = c >> 4 & 3;
                        scan[i]->ac = c & 3;
                    }
                }
                if (!scan[i]) {
                    return begun ? NULL : "This JPEG is damaged.";
                }
            }
            j->first = image_byte(m);
            j->last = image_byte(m);
            k = image_byte(m);
            j->high = k >> 4;
            j->low = k & 15;
            if (!j->progressive) {
                j->first = j->high = j->low = 0;
                j->last = 63;
            }
            if (j->last > 63 || j->low > 13 || (j->first && n > 1)) {
                break;
            }
            direct = !j->progressive && n == j->parts;
            if (!begun) {
                if (j->transform < 0) {
                    j->transform = j->parts == 3;
                }
                if (!jpeg_begin(j, direct)) {
                    return "There is not enough memory for this picture.";
                }
                begun = direct ? 1 : 2;
            } else if (begun == 1) {
                break;
            }
            jpeg_scan(j, scan, n, begun == 1);
        } else {
            image_skip(m, (unsigned int)left);
        }
    }
    if (begun == 2) {
        jpeg_finish(j);
    }
    return begun ? NULL : "This JPEG is damaged.";
}

static const char *image_jpeg(Image *m)
{
    Jpeg *j = (Jpeg *)malloc(sizeof *j);
    const char *error;
    int i;

    if (!j) {
        return "There is not enough memory for this picture.";
    }
    memset(j, 0, sizeof *j);
    j->m = m;
    error = jpeg_read(j);
    for (i = 0; i < 4; i++) {
        free(j->part[i].kept);
        free(j->part[i].used);
        free(j->part[i].strip);
    }
    free(j->rgb);
    free(j);
    return error;
}

/* --- all --- */

static void image_free(Image *m)
{
    free(m->px);
    m->px = NULL;
}

/* read and from are set, the rest is 0. NULL, or what is wrong. A file that ends too
 * early gives as much as there is. */
static const char *image_load(Image *m)
{
    const char *error = "This is no BMP, JPEG or PNG picture.";
    int a = image_byte(m), b = image_byte(m);

    if (a == 'B' && b == 'M') {
        error = image_bmp(m);
    } else if (a == 0x89 && b == 'P') {
        error = image_png(m);
    } else if (a == 0xFF && b == 0xD8) {
        error = image_jpeg(m);
    }
    if (!error) {
        image_flush(m);
    }
    free(m->sum);
    m->sum = NULL;
    if (error) {
        image_free(m);
    }
    return error;
}

/* The size as it is shown, and a pixel of that */
static void image_shown(const Image *m, int *w, int *h)
{
    *w = m->turn & 1 ? m->h : m->w;
    *h = m->turn & 1 ? m->w : m->h;
}

static unsigned short image_pixel(const Image *m, int x, int y)
{
    int w = m->turn & 1 ? m->h : m->w, h = m->turn & 1 ? m->w : m->h, sx, sy;

    if (m->mirror) {
        x = w - 1 - x;
    }
    sx = m->turn == 0 ? x : m->turn == 1 ? y
                        : m->turn == 2   ? w - 1 - x
                                         : h - 1 - y;
    sy = m->turn == 0 ? y : m->turn == 1 ? w - 1 - x
                        : m->turn == 2   ? h - 1 - y
                                         : x;
    return m->px[sy * m->w + sx];
}

#endif

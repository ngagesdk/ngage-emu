/* A picture of the screen made small for its way through the Arena, without losing anything.
 * Each pixel is guessed from those around it, and an arithmetic coder writes whether that was
 * right, in less than a bit if it mostly is. No screen and no files here, so
 * tests/test_small.c can check it on a PC. */
#ifndef SMALL_H
#define SMALL_H

#include <string.h>

#define SMALL_MOST_W 176
#define SMALL_MOST_H 208
#define SMALL_HEAD   3 /* bytes: what follows, width, height */
#define SMALL_KIND   1

typedef struct Chance /* that the bit is 1, of 65536: one learns quickly, one slowly */
{
    unsigned short quick, slow;
} Chance;

typedef struct Small
{
    unsigned char *b;
    int n, max, reads;
    unsigned int low, high, code;
    Chance same[4][64], tone[3][3][8][31];
} Small;

/* Writes the bit, or reads it. What is as likely as it was takes little room. */
static int small_bit(Small *s, Chance *c, int bit)
{
    unsigned int span = s->high - s->low, p = ((unsigned int)c->quick + c->slow) >> 1;
    unsigned int mid = s->low + (span >> 16) * p + ((span & 0xFFFF) * p >> 16);

    if (s->reads) {
        bit = s->code <= mid;
    }
    if (bit) {
        s->high = mid;
        c->quick = (unsigned short)(c->quick + ((65535 - c->quick) >> 4));
        c->slow = (unsigned short)(c->slow + ((65535 - c->slow) >> 7));
    } else {
        s->low = mid + 1;
        c->quick = (unsigned short)(c->quick - (c->quick >> 4));
        c->slow = (unsigned short)(c->slow - (c->slow >> 7));
    }
    while (!((s->low ^ s->high) >> 24)) {
        if (s->reads) {
            s->code = s->code << 8 | (s->n < s->max ? s->b[s->n] : 0);
        } else if (s->n < s->max) {
            s->b[s->n] = (unsigned char)(s->high >> 24);
        }
        s->n++;
        s->low <<= 8;
        s->high = s->high << 8 | 255;
    }
    return bit;
}

static int small_tone(int px, int c) { return px >> (8 - 4 * c) & 15; }

/* One pixel. px points into the picture, whose earlier pixels are there. */
static void small_pixel(Small *s, unsigned short *px, int x, int y, int w)
{
    int left = x ? px[-1] : y ? px[-w]
                              : 0;
    int up = y ? px[-w] : left, corner = x && y ? px[-w - 1] : up, right = y && x < w - 1 ? px[1 - w] : up;
    int further = x > 1 ? px[-2] : left, above = y > 1 ? px[-2 * w] : up;
    int like = (left == up) | (up == corner) << 1 | (left == corner) << 2 | (up == right) << 3 | (left == further) << 4 | (up == above) << 5;
    int guess[4], next[4], n = 0, i, k, c, off = 0, made = 0;

    next[0] = left == corner ? up : left; /* an edge goes on */
    next[1] = left == corner ? left : up;
    next[2] = right;
    next[3] = corner;
    for (i = 0; i < 4; i++) {
        for (k = 0; k < n && guess[k] != next[i]; k++) {
        }
        if (k == n) {
            guess[n++] = next[i];
        }
    }
    for (i = 0; i < n; i++) {
        if (small_bit(s, &s->same[i][like], *px == guess[i])) {
            *px = (unsigned short)guess[i];
            return;
        }
    }
    /* Another colour: for red, green and blue the distance from what the ones around make */
    for (c = 0; c < 3; c++) {
        int a = small_tone(left, c), b = small_tone(up, c), d = small_tone(corner, c), low = a < b ? a : b, high = a < b ? b : a;
        int rough = high - low > 3 ? 2 : high > low, m = d >= high ? low : d <= low ? high
                                                                                    : a + b - d;
        int as = !c ? 0 : off < -2 ? 1
                      : off > 2    ? 7
                                   : off + 4, /* how the colour before was off */
            at = 0, rest = 16, was = m;

        m += off;
        m = m < 0 ? 0 : m > 15 ? 15
                               : m;
        for (k = 0; rest; k++) { /* 0, 1, -1, 2, -2 and so on */
            at = k & 1 ? m + (k + 1) / 2 : m - k / 2;
            if (at >= 0 && at <= 15 && (!--rest || small_bit(s, &s->tone[c][rough][as][k], at == small_tone(*px, c)))) {
                break;
            }
        }
        off = at - was;
        made = made << 4 | at;
    }
    *px = (unsigned short)made;
}

static void small_all(Small *s, unsigned short *px, int w, int h)
{
    Chance *c = s->same[0];
    int x, y, i;

    for (i = 0; i < (int)((sizeof s->same + sizeof s->tone) / sizeof *c); i++) {
        c[i].quick = c[i].slow = 32768;
    }
    s->low = 0;
    s->high = 0xFFFFFFFFu;
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            small_pixel(s, px + y * w + x, x, y, w);
        }
    }
}

/* The picture (4 bits each of red, green and blue) into b: how many bytes, or 0 if max are
 * too few */
static int small_make(Small *s, unsigned short *px, int w, int h, unsigned char *b, int max)
{
    int i;

    if (w < 1 || h < 1 || w > SMALL_MOST_W || h > SMALL_MOST_H || max < SMALL_HEAD + 4) {
        return 0;
    }
    b[0] = SMALL_KIND;
    b[1] = (unsigned char)w;
    b[2] = (unsigned char)h;
    s->b = b;
    s->n = SMALL_HEAD;
    s->max = max;
    s->reads = 0;
    small_all(s, px, w, h);
    for (i = 0; i < 4; i++, s->n++) {
        if (s->n < max) {
            b[s->n] = (unsigned char)(s->low >> (24 - 8 * i));
        }
    }
    return s->n <= max ? s->n : 0;
}

/* And back: px has room for the largest. 0 if n bytes at b are no such picture, but nothing
 * says so if only some of them are wrong. */
static int small_read(Small *s, unsigned char *b, int n, unsigned short *px, int *w, int *h)
{
    int i;

    if (n < SMALL_HEAD + 4 || b[0] != SMALL_KIND || !b[1] || !b[2] || b[1] > SMALL_MOST_W || b[2] > SMALL_MOST_H) {
        return 0;
    }
    *w = b[1];
    *h = b[2];
    s->b = b;
    s->n = SMALL_HEAD;
    s->max = n;
    s->reads = 1;
    s->code = 0;
    for (i = 0; i < 4; i++) {
        s->code = s->code << 8 | b[s->n++];
    }
    memset(px, 0, sizeof *px * (size_t)(*w * *h));
    small_all(s, px, *w, *h);
    return 1;
}

/* --- as text, five letters for four bytes, with none that XML or a file would change --- */

static const char small_letters[] = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ!#$()*+,-./:;=?@[]^_{}~";

/* t has room for (n + 3) / 4 * 5 + 1 */
static void small_to_text(char *t, const unsigned char *b, int n)
{
    int i, k;

    for (i = 0; i < n; i += 4, t += 5) {
        unsigned int v = 0;

        for (k = 0; k < 4; k++) {
            v = v << 8 | (i + k < n ? b[i + k] : 0);
        }
        for (k = 4; k >= 0; k--) {
            t[k] = small_letters[v % 85];
            v /= 85;
        }
    }
    *t = 0;
}

/* How many bytes, whole fours; -1 if that is no such text or more than max */
static int small_from_text(unsigned char *b, int max, const char *t)
{
    int n, k;

    for (n = 0; *t; n += 4) {
        unsigned int v = 0;

        for (k = 0; k < 5; k++) {
            const char *at = *t ? strchr(small_letters, *t++) : NULL;
            unsigned int d = at ? (unsigned int)(at - small_letters) : 85;

            if (d > 84 || v > (0xFFFFFFFFu - d) / 85) {
                return -1;
            }
            v = v * 85 + d;
        }
        if (n + 4 > max) {
            return -1;
        }
        b[n] = (unsigned char)(v >> 24);
        b[n + 1] = (unsigned char)(v >> 16);
        b[n + 2] = (unsigned char)(v >> 8);
        b[n + 3] = (unsigned char)v;
    }
    return n;
}

#endif

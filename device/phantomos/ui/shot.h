/* A picture of the screen as a PNG, which every phone, computer and web page reads. Its
 * data is not compressed: that saves the code for it, and 110 KB are little on a card. This
 * has no screen and no files, for tests/test_image.c; ui.c has those. */
#ifndef SHOT_H
#define SHOT_H

#include <string.h>

#define SHOT_W_MOST 320 /* pixels a row */

typedef struct Shot
{
    int (*write)(void *to, const unsigned char *b, int n); /* 0 if all of it is written */
    void *to;
    int bad;
    unsigned int table[16]; /* of the sum that ends each piece, for 4 bits */
} Shot;

static unsigned char *shot_be(unsigned char *b, unsigned int v)
{
    b[0] = (unsigned char)(v >> 24);
    b[1] = (unsigned char)(v >> 16);
    b[2] = (unsigned char)(v >> 8);
    b[3] = (unsigned char)v;
    return b + 4;
}

/* A piece: b has 8 bytes of room for its head, then n bytes, and 4 of room for the sum. */
static void shot_piece(Shot *s, unsigned char *b, const char *name, int n)
{
    unsigned int sum = 0xffffffff;
    int i;

    shot_be(b, (unsigned int)n);
    memcpy(b + 4, name, 4);
    for (i = 4; i < 8 + n; i++) {
        sum ^= b[i];
        sum = sum >> 4 ^ s->table[sum & 15];
        sum = sum >> 4 ^ s->table[sum & 15];
    }
    shot_be(b + 8 + n, ~sum);
    s->bad |= s->bad || s->write(s->to, b, 12 + n);
}

/* px: red, green and blue in the lowest 12 bits, as the screen has them. 0 if all of it is
 * written. */
static int shot_write(Shot *s, const unsigned short *px, int w, int h)
{
    static const unsigned char sign[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
    static unsigned char b[8 + 2 + 5 + 1 + SHOT_W_MOST * 3 + 4 + 4];
    unsigned int one = 1, two = 0, i, k, n = 1 + (unsigned int)w * 3;
    int x, y;

    if (w < 1 || h < 1 || w > SHOT_W_MOST) {
        return -1;
    }
    for (i = 0; i < 16; i++) {
        s->table[i] = i;
        for (k = 0; k < 4; k++) {
            s->table[i] = s->table[i] >> 1 ^ (s->table[i] & 1 ? 0xedb88320 : 0);
        }
    }
    s->bad = s->write(s->to, sign, sizeof sign);
    shot_be(shot_be(b + 8, (unsigned int)w), (unsigned int)h);
    memcpy(b + 16, "\10\2\0\0", 5); /* 8 bits for each of three colours */
    shot_piece(s, b, "IHDR", 13);
    for (y = 0; y < h && !s->bad; y++) { /* a piece for each row */
        unsigned char *p = b + 8, *row;

        if (!y) {
            *p++ = 0x78;
            *p++ = 1;
        }
        *p++ = y == h - 1; /* the last of the blocks, which are as they are */
        *p++ = (unsigned char)n;
        *p++ = (unsigned char)(n >> 8);
        *p++ = (unsigned char)~n;
        *p++ = (unsigned char)(~n >> 8);
        row = p;
        *p++ = 0; /* without a filter */
        for (x = 0; x < w; x++) {
            unsigned int v = *px++;

            *p++ = (unsigned char)((v >> 8 & 15) * 17);
            *p++ = (unsigned char)((v >> 4 & 15) * 17);
            *p++ = (unsigned char)((v & 15) * 17);
        }
        for (; row < p; row++) {
            one = (one + *row) % 65521;
            two = (two + one) % 65521;
        }
        if (y == h - 1) {
            p = shot_be(p, two << 16 | one);
        }
        shot_piece(s, b, "IDAT", (int)(p - b) - 8);
    }
    shot_piece(s, b, "IEND", 0);
    return s->bad ? -1 : 0;
}

#endif

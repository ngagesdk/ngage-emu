/* What a program for the N-Gage's Linux needs: screen, text and keys. A
 * program is one C file that includes this; it is built with the kernel's
 * nolibc. Draw into ng_px, then call ng_show. */
#ifndef NG_H
#define NG_H

#include "ngfonts.h"
#include "nolibc.h"
#include <linux/input-event-codes.h>
#include <linux/kd.h>

/* --- the ARMv4T has no division, and nolibc brings none --- */

unsigned long long __aeabi_uidivmod(unsigned int n, unsigned int d);
unsigned int __aeabi_uidiv(unsigned int n, unsigned int d);
long long __aeabi_idivmod(int n, int d);
int __aeabi_idiv(int n, int d);

unsigned long long __aeabi_uidivmod(unsigned int n, unsigned int d)
{
    unsigned int q = 0, r = 0;
    int i;

    for (i = 31; i >= 0 && d; i--) {
        r = r << 1 | (n >> i & 1);
        if (r >= d) {
            r -= d;
            q |= 1u << i;
        }
    }
    return (unsigned long long)r << 32 | q;
}

unsigned int __aeabi_uidiv(unsigned int n, unsigned int d)
{
    return (unsigned int)__aeabi_uidivmod(n, d);
}

long long __aeabi_idivmod(int n, int d)
{
    unsigned long long u = __aeabi_uidivmod(n < 0 ? -(unsigned int)n : (unsigned int)n,
                                            d < 0 ? -(unsigned int)d : (unsigned int)d);
    unsigned int q = (unsigned int)u, r = (unsigned int)(u >> 32);

    if ((n < 0) != (d < 0)) {
        q = -q;
    }
    if (n < 0) {
        r = -r;
    }
    return (long long)((unsigned long long)r << 32 | q);
}

int __aeabi_idiv(int n, int d)
{
    return (int)__aeabi_idivmod(n, d);
}

/* --- screen: 176 x 208, 4 bits each of red, green and blue --- */

#define NG_W        176
#define NG_H_PX     208
#define NG_RGB(rgb) ((unsigned short)(rgb)) /* 0xRGB */

typedef struct NgFont
{
    const unsigned char *bits; /* 128 characters, a byte a line */
    int w, h;
} NgFont;

static const NgFont ng_small = { ng_font_6x10, 6, 10 };
static const NgFont ng_large = { ng_font_8x16, 8, 16 };

static unsigned short ng_px[NG_W * NG_H_PX];
static int ng_fb = -1, ng_keys = -1;

static __attribute__((unused)) void ng_rect(int x, int y, int w, int h, int color)
{
    int i, j;

    for (j = y < 0 ? 0 : y; j < y + h && j < NG_H_PX; j++) {
        for (i = x < 0 ? 0 : x; i < x + w && i < NG_W; i++) {
            ng_px[j * NG_W + i] = NG_RGB(color);
        }
    }
}

/* Draws up to the right edge of the box that is w wide; returns the x after. */
static __attribute__((unused)) int ng_text(const NgFont *f, int x, int y, int w, int color, const char *s)
{
    int right = x + w, i, j;

    if (right > NG_W) {
        right = NG_W;
    }
    for (; *s && x + f->w <= right; s++, x += f->w) {
        const unsigned char *g = f->bits + (*s & 127) * f->h;

        for (j = 0; j < f->h; j++) {
            for (i = 0; i < f->w; i++) {
                if (g[j] & (0x80 >> i) && y + j >= 0 && y + j < NG_H_PX && x + i >= 0) {
                    ng_px[(y + j) * NG_W + x + i] = NG_RGB(color);
                }
            }
        }
    }
    return x;
}

static __attribute__((unused)) void ng_text_mid(const NgFont *f, int x, int y, int w, int color, const char *s)
{
    int n = (int)strlen(s) * f->w;

    ng_text(f, n < w ? x + (w - n) / 2 : x, y, w, color, s);
}

static __attribute__((unused)) void ng_show(void)
{
    lseek(ng_fb, 0, SEEK_SET);
    write(ng_fb, ng_px, sizeof ng_px);
}

/* --- keys: the KEY_ codes of linux/input-event-codes.h --- */

#define NG_LSOFT  KEY_F1
#define NG_RSOFT  KEY_F2
#define NG_SELECT KEY_ENTER
#define NG_CLEAR  KEY_BACKSPACE

typedef struct NgEvent
{
    unsigned int sec, usec;
    unsigned short type, code;
    int value; /* 1 pressed, 2 repeated, 0 released */
} NgEvent;

/* The next key pressed (or repeated, if held), or 0 after ms milliseconds;
 * waits for ever with -1. */
static __attribute__((unused)) int ng_key(int ms)
{
    struct pollfd p = { ng_keys, POLLIN, 0 };
    NgEvent e;

    while (poll(&p, 1, ms) > 0) {
        if (read(ng_keys, &e, sizeof e) != sizeof e) {
            return 0;
        }
        if (e.type == EV_KEY && e.value) {
            return e.code;
        }
    }
    return 0;
}

static __attribute__((unused)) unsigned int ng_ms(void)
{
    struct timeval t;

    gettimeofday(&t, NULL);
    return (unsigned int)t.tv_sec * 1000u + (unsigned int)t.tv_usec / 1000u;
}

/* 0, or -1 if there is no screen or no keys. */
static __attribute__((unused)) int ng_open(void)
{
    ng_fb = open("/dev/fb0", O_RDWR);
    ng_keys = open("/dev/input/event0", O_RDONLY);
    return ng_fb < 0 || ng_keys < 0 ? -1 : 0;
}

#endif

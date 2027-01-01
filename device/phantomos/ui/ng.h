/* What a program for the N-Gage's Linux needs: screen, text and keys. A
 * program is one C file that includes this; it is built with the kernel's
 * nolibc. Draw into ng_px, then call ng_show. */
#ifndef NG_H
#define NG_H

#include "ngfonts.h"
#include "ngicons.h"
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

/* The colours of an N-Gage QD: graphite and silver, its orange keys, the red
 * N of its name. */
#define NG_BACK   0x111
#define NG_PANEL  0x222 /* a box, and the dark end of a bar */
#define NG_SELECT 0x444
#define NG_SILVER 0xCCD
#define NG_TEXT   0xEEE
#define NG_DIM    0x999
#define NG_ACCENT 0xF70
#define NG_RED    0xE12

typedef struct NgFont
{
    const unsigned char *bits; /* 256 characters (letters.h), a byte a line */
    int w, h;
} NgFont;

/* The two signs of letters.h: with the letter before they are one of the ng_signed, which
 * the fonts have after their 256 characters. */
#define NG_SIGN(c) ((c) == '\t' || (c) == '\r')

static const NgFont ng_small = { ng_font_6x10, 6, 10 };
static const __attribute__((unused)) NgFont ng_tiny = { ng_font_4x6, 4, 6 };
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

/* A bar across the screen, lit from above. */
static __attribute__((unused)) void ng_bar(int y, int h)
{
    int i;

    for (i = 0; i < h; i++) {
        ng_rect(0, y + i, NG_W, 1, i == 0 ? 0x777 : i < h / 3   ? 0x444
                                                : i < 2 * h / 3 ? 0x333
                                                                : NG_PANEL);
    }
}

/* One of ngicons.h, 24 x 24. */
static __attribute__((unused)) void ng_icon(int x, int y, const unsigned char *icon, int color)
{
    int i, j, k;

    for (j = 0; j < 24; j++) {
        for (i = 0; i < 24; i++) {
            int a = icon[j * 12 + i / 2] >> (i & 1 ? 0 : 4) & 15;
            unsigned short *p;

            if (!a || x + i < 0 || x + i >= NG_W || y + j < 0 || y + j >= NG_H_PX) {
                continue;
            }
            p = &ng_px[(y + j) * NG_W + x + i];
            for (k = 0; k < 12; k += 4) {
                int under = *p >> k & 15, v = ((color >> k & 15) * a + under * (15 - a) + 7) * 17 >> 8;

                *p = (unsigned short)((*p & ~(15 << k)) | v << k);
            }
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
        int at = (unsigned char)*s;
        const unsigned char *g;

        if (NG_SIGN(s[1])) {
            for (i = 0; i < NG_SIGNED; i++) {
                if (ng_signed[i][0] == at && ng_signed[i][1] == s[1]) {
                    at = 256 + i;
                    break;
                }
            }
            s++;
        }
        g = f->bits + at * f->h;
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

/* How many characters wide a text is */
static __attribute__((unused)) int ng_cells(const char *s)
{
    int n = 0;

    for (; *s; s++) {
        n += !NG_SIGN(*s);
    }
    return n;
}

static __attribute__((unused)) void ng_text_mid(const NgFont *f, int x, int y, int w, int color, const char *s)
{
    int n = ng_cells(s) * f->w;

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
#define NG_OK     KEY_ENTER
#define NG_CLEAR  KEY_BACKSPACE
#define NG_PENCIL KEY_LEFTSHIFT
#define NG_TASKS  0x300 /* the menu key, held for NG_HOLD ms */
#define NG_HOLD   600
#define NG_HOME   0x301 /* the menu key, let go before that: every page goes back */

typedef struct NgEvent
{
    unsigned int sec, usec;
    unsigned short type, code;
    int value; /* 1 pressed, 2 repeated, 0 released */
} NgEvent;

static __attribute__((unused)) unsigned int ng_ms(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t); /* setting the clock does not move it */
    return (unsigned int)t.tv_sec * 1000u + (unsigned int)t.tv_nsec / 1000000u;
}

static int ng_repeats(int key) /* while held; a digit of a PIN had better not */
{
    return key == KEY_UP || key == KEY_DOWN || key == KEY_LEFT || key == KEY_RIGHT || key == NG_CLEAR;
}

/* The next key pressed (or repeated, if held), or 0 after ms milliseconds;
 * waits for ever with -1. */
static __attribute__((unused)) int ng_key(int ms)
{
    struct pollfd p = { ng_keys, POLLIN, 0 };
    static unsigned int menu; /* when it was pressed, or 0; by the events' own time, as a game can delay the reading */
    NgEvent e;

    while (poll(&p, 1, ms) > 0) {
        if (read(ng_keys, &e, sizeof e) != sizeof e) {
            return 0;
        }
        if (e.type == EV_KEY && e.code == KEY_MENU) {
            unsigned int time = e.sec * 1000u + e.usec / 1000u;

            if (e.value == 2 && menu && time - menu >= NG_HOLD) {
                menu = 0;
                return NG_TASKS;
            }
            if (!e.value && menu && time - menu < NG_HOLD) {
                menu = 0;
                return NG_HOME;
            }
            menu = e.value == 1 ? time | 1 : e.value ? menu
                                                     : 0;
        } else if (e.type == EV_KEY && (e.value == 1 || (e.value && ng_repeats(e.code)))) {
            return e.code;
        }
    }
    return 0;
}

#define NG_LIGHT "/sys/module/uem/parameters/light" /* the seconds it stays on */

/* Turns the light on, as a key does. */
static __attribute__((unused)) void ng_light(void)
{
    char b[12];
    int fd = open(NG_LIGHT, O_RDWR), n;

    if (fd >= 0) {
        n = (int)read(fd, b, sizeof b);
        if (n > 0) {
            write(fd, b, (size_t)n);
        }
        close(fd);
    }
}

/* 0, or -1 if there is no screen or no keys. */
static __attribute__((unused)) int ng_open(void)
{
    ng_fb = open("/dev/fb0", O_RDWR);
    ng_keys = open("/dev/input/event0", O_RDWR); /* to write: a test can press keys with it */
    return ng_fb < 0 || ng_keys < 0 ? -1 : 0;
}

/* Whether a comes after b, without regard to capitals */
static __attribute__((unused)) int later(const char *a, const char *b)
{
    while (*a && (*a | 32) == (*b | 32)) {
        a++;
        b++;
    }
    return (*a | 32) > (*b | 32);
}

#endif

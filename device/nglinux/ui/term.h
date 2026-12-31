/* What a terminal shows: takes what programs print, with the control sequences of a VT100
 * and those of Linux' console that BusyBox uses. This has no screen and no programs, for
 * tests/test_term.c; ui.c has those. */
#ifndef TERM_H
#define TERM_H

#include "letters.h"
#include <string.h>

#define TERM_W   44 /* at most, with the small letters */
#define TERM_H_  29
#define TERM_OLD 150 /* lines that have gone up, to scroll back */

/* A place on the screen: a character of letters.h, the colour 0 to 15, and that behind it */
#define TERM_CELL(c, color, back) ((unsigned short)((c) | (color) << 8 | (back) << 12))
#define TERM_EMPTY                TERM_CELL(' ', 7, 0)

typedef struct Term
{
    int w, h, x, y;
    int full;        /* the line is: the next character goes to the next one */
    int top, bottom; /* the lines that move, the last one included */
    int color, back, bold, turned;
    int kept_x, kept_y;
    int hidden, keys; /* no cursor; other codes for the rocker */
    int state, asked, n, value[8];
    unsigned int letter; /* UTF-8, and the bytes that are missing */
    int missing;
    int olds, old_next, other;
    char answer[16]; /* for the program */
    unsigned short c[TERM_H_][TERM_W], under[TERM_H_][TERM_W], old[TERM_OLD][TERM_W];
} Term;

static void term_clear(Term *t, int y, int from, int to)
{
    for (; from < to; from++) {
        t->c[y][from] = TERM_CELL(' ', 7, t->turned ? 0 : t->back);
    }
}

static void term_start(Term *t, int w, int h)
{
    int y;

    memset(t, 0, sizeof *t);
    t->w = w;
    t->h = h;
    t->bottom = h - 1;
    t->color = 7;
    for (y = 0; y < TERM_H_; y++) {
        term_clear(t, y, 0, TERM_W);
    }
}

/* n lines from y to the bottom one of those that move: up, or down if n < 0 */
static void term_move(Term *t, int y, int n)
{
    int lines = t->bottom - y + 1, i;

    if (y > t->bottom) {
        return;
    }
    n = n > lines ? lines : n < -lines ? -lines
                                       : n;
    if (n > 0) {
        for (i = 0; i < n && !y && !t->other; i++) {
            memcpy(t->old[t->old_next], t->c[i], sizeof t->old[0]);
            t->old_next = (t->old_next + 1) % TERM_OLD;
            t->olds += t->olds < TERM_OLD;
        }
        memmove(t->c[y], t->c[y + n], (size_t)(lines - n) * sizeof t->c[0]);
        for (i = 0; i < n; i++) {
            term_clear(t, t->bottom - i, 0, TERM_W);
        }
    } else if (n < 0) {
        memmove(t->c[y - n], t->c[y], (size_t)(lines + n) * sizeof t->c[0]);
        for (i = 0; i < -n; i++) {
            term_clear(t, y + i, 0, TERM_W);
        }
    }
}

static void term_down(Term *t)
{
    if (t->y == t->bottom) {
        term_move(t, t->top, 1);
    } else if (t->y < t->h - 1) {
        t->y++;
    }
}

static void term_size(Term *t, int w, int h)
{
    t->top = 0;
    t->bottom = t->h - 1;
    if (t->y >= h) { /* what is above the cursor stays in sight */
        term_move(t, 0, t->y - h + 1);
        t->y = h - 1;
    }
    t->w = w;
    t->h = h;
    t->bottom = h - 1;
    t->x = t->x < w ? t->x : w - 1;
    t->full = 0;
}

static void term_go(Term *t, int x, int y)
{
    t->x = x < 0 ? 0 : x >= t->w ? t->w - 1
                                 : x;
    t->y = y < 0 ? 0 : y >= t->h ? t->h - 1
                                 : y;
    t->full = 0;
}

static void term_put(Term *t, unsigned int u)
{
    int c = letter_from(u), color = t->color + (t->bold && t->color < 8 ? 8 : 0);

    if (t->full) {
        t->x = 0;
        t->full = 0;
        term_down(t);
    }
    if (c >> 8) { /* it has room for one byte: without the accent */
        c = letter_base((char)c) - (letter_small((char)c) != (char)c ? 32 : 0);
    }
    c = c ? c : '?';
    t->c[t->y][t->x] = t->turned ? TERM_CELL(c, t->back, t->color & 7) : TERM_CELL(c, color, t->back);
    if (t->x == t->w - 1) {
        t->full = 1;
    } else {
        t->x++;
    }
}

static void term_colors(Term *t)
{
    int i;

    for (i = 0; i <= t->n; i++) {
        int v = t->value[i];

        if (!v) {
            t->color = 7;
            t->back = t->bold = t->turned = 0;
        } else if (v == 1 || v == 22) {
            t->bold = v == 1;
        } else if (v == 7 || v == 27) {
            t->turned = v == 7;
        } else if (v >= 30 && v < 38) {
            t->color = v - 30;
        } else if (v == 39) {
            t->color = 7;
        } else if (v >= 40 && v < 48) {
            t->back = v - 40;
        } else if (v == 49) {
            t->back = 0;
        } else if (v >= 90 && v < 98) {
            t->color = v - 90 + 8;
        } else if (v == 38 || v == 48) { /* one of 256 colours, or any: not here */
            break;
        }
    }
}

/* ESC [ ? n h or l */
static void term_mode(Term *t, int on)
{
    int v = t->value[0];

    if (v == 1) {
        t->keys = on;
    } else if (v == 25) {
        t->hidden = !on;
    } else if ((v == 47 || v == 1047 || v == 1049) && on != t->other) { /* a program with the whole screen */
        t->other = on;
        if (on) {
            int y;

            memcpy(t->under, t->c, sizeof t->under);
            t->kept_x = t->x;
            t->kept_y = t->y;
            for (y = 0; y < t->h; y++) {
                term_clear(t, y, 0, TERM_W);
            }
        } else {
            memcpy(t->c, t->under, sizeof t->under);
            t->top = 0;
            t->bottom = t->h - 1;
            term_go(t, t->kept_x, t->kept_y);
        }
    }
}

static void term_number(char **to, int v)
{
    if (v > 9) {
        term_number(to, v / 10);
    }
    *(*to)++ = (char)('0' + v % 10);
}

/* The end of a sequence that began with ESC [ */
static void term_control(Term *t, int c)
{
    int v = t->value[0], n = v ? v : 1, y;
    unsigned short *line = t->c[t->y];

    if (t->asked) {
        if (c == 'h' || c == 'l') {
            term_mode(t, c == 'h');
        }
        return;
    }
    switch (c) {
    case 'A':
        term_go(t, t->x, t->y - n);
        break;
    case 'B':
    case 'e':
        term_go(t, t->x, t->y + n);
        break;
    case 'C':
    case 'a':
        term_go(t, t->x + n, t->y);
        break;
    case 'D':
        term_go(t, t->x - n, t->y);
        break;
    case 'E':
        term_go(t, 0, t->y + n);
        break;
    case 'F':
        term_go(t, 0, t->y - n);
        break;
    case 'G':
    case '`':
        term_go(t, n - 1, t->y);
        break;
    case 'd':
        term_go(t, t->x, n - 1);
        break;
    case 'H':
    case 'f':
        term_go(t, (t->n && t->value[1] ? t->value[1] : 1) - 1, n - 1);
        break;
    case 'J':
        for (y = v ? 0 : t->y + 1; y < (v == 1 ? t->y : t->h); y++) {
            term_clear(t, y, 0, TERM_W);
        }
        if (v > 1) {
            break;
        }
        /* fall through */
    case 'K':
        term_clear(t, t->y, v ? 0 : t->x, v == 1 ? t->x + 1 : TERM_W);
        break;
    case 'L':
    case 'M':
        if (t->y >= t->top) {
            int old = t->other;

            t->other = 1; /* these are deleted, they have not gone up */
            term_move(t, t->y, c == 'M' ? n : -n);
            t->other = old;
        }
        break;
    case 'P':
        n = n > t->w - t->x ? t->w - t->x : n;
        memmove(line + t->x, line + t->x + n, (size_t)(t->w - t->x - n) * sizeof *line);
        term_clear(t, t->y, t->w - n, t->w);
        break;
    case '@':
        n = n > t->w - t->x ? t->w - t->x : n;
        memmove(line + t->x + n, line + t->x, (size_t)(t->w - t->x - n) * sizeof *line);
        term_clear(t, t->y, t->x, t->x + n);
        break;
    case 'X':
        term_clear(t, t->y, t->x, n > t->w - t->x ? t->w : t->x + n);
        break;
    case 'S':
    case 'T':
        term_move(t, t->top, c == 'S' ? n : -n);
        break;
    case 'm':
        term_colors(t);
        break;
    case 'r':
        t->top = n - 1;
        t->bottom = (t->n && t->value[1] ? t->value[1] : t->h) - 1;
        if (t->bottom >= t->h) {
            t->bottom = t->h - 1;
        }
        if (t->top >= t->bottom) {
            t->top = 0;
            t->bottom = t->h - 1;
        }
        term_go(t, 0, 0);
        break;
    case 's':
        t->kept_x = t->x;
        t->kept_y = t->y;
        break;
    case 'u':
        term_go(t, t->kept_x, t->kept_y);
        break;
    case 'n':
        if (v == 6) { /* where is the cursor? */
            char *to = t->answer;

            *to++ = 27;
            *to++ = '[';
            term_number(&to, t->y + 1);
            *to++ = ';';
            term_number(&to, t->x + 1);
            *to++ = 'R';
            *to = 0;
        }
        break;
    default:
        break;
    }
}

enum
{
    TERM_TEXT,
    TERM_ESC,
    TERM_CONTROL,
    TERM_SKIP, /* one more character */
    TERM_TITLE /* up to a bell or ESC \ */
};

static void term_escape(Term *t, int c)
{
    t->state = TERM_TEXT;
    if (c == '[') {
        t->state = TERM_CONTROL;
        t->asked = t->n = 0;
        memset(t->value, 0, sizeof t->value);
    } else if (c == ']') {
        t->state = TERM_TITLE;
    } else if (c == '(' || c == ')' || c == '#' || c == '%') {
        t->state = TERM_SKIP;
    } else if (c == '7') {
        t->kept_x = t->x;
        t->kept_y = t->y;
    } else if (c == '8') {
        term_go(t, t->kept_x, t->kept_y);
    } else if (c == 'D' || c == 'E') {
        t->x = c == 'E' ? 0 : t->x;
        t->full = 0;
        term_down(t);
    } else if (c == 'M') {
        t->full = 0;
        if (t->y == t->top) {
            term_move(t, t->top, -1);
        } else if (t->y) {
            t->y--;
        }
    } else if (c == 'c') {
        term_start(t, t->w, t->h);
    }
}

static void term_write(Term *t, const char *s, int bytes)
{
    while (bytes--) {
        unsigned int c = (unsigned char)*s++;

        if (t->state == TERM_TITLE) {
            t->state = c == 7 ? TERM_TEXT : c == 27 ? TERM_SKIP
                                                    : TERM_TITLE;
        } else if (c == 27) {
            t->state = TERM_ESC;
        } else if (c < ' ') { /* also within a sequence */
            if (c == '\n' || c == 11 || c == 12) {
                t->full = 0;
                term_down(t);
            } else if (c == '\r') {
                t->x = t->full = 0;
            } else if (c == 8) {
                term_go(t, t->x - 1, t->y);
            } else if (c == '\t') {
                term_go(t, (t->x | 7) + 1, t->y);
            } else if (c == 24 || c == 26) {
                t->state = TERM_TEXT;
            }
        } else if (t->state == TERM_ESC) {
            term_escape(t, (int)c);
        } else if (t->state == TERM_SKIP) {
            t->state = TERM_TEXT;
        } else if (t->state == TERM_CONTROL) {
            if (c >= '0' && c <= '9') {
                if (t->value[t->n] < 10000) {
                    t->value[t->n] = t->value[t->n] * 10 + (int)c - '0';
                }
            } else if (c == ';') {
                t->n += t->n < 7;
            } else if (c >= '<' && c <= '?') {
                t->asked = 1;
            } else if (c >= '@') {
                t->state = TERM_TEXT;
                term_control(t, (int)c);
            }
        } else if (c >= 0x80 && c < 0xC0 && t->missing) {
            t->letter = t->letter << 6 | (c & 63);
            if (!--t->missing) {
                term_put(t, t->letter);
            }
        } else if (c >= 0xC0) {
            t->missing = c >= 0xF0 ? 3 : c >= 0xE0 ? 2
                                                   : 1;
            t->letter = c & (0x3Fu >> t->missing);
        } else if (c != 127) {
            t->missing = 0;
            term_put(t, c < 0x80 ? c : 0xFFFD);
        }
    }
}

/* A line as it is seen with back lines scrolled back */
static const unsigned short *term_line(const Term *t, int y, int back)
{
    if (y >= back) {
        return t->c[y - back];
    }
    return t->old[(t->old_next + TERM_OLD - back + y) % TERM_OLD];
}

#endif

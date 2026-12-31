/* The 7-bit alphabet of text messages (3GPP TS 23.038), and the characters of letters.h. */
#ifndef GSM7_H
#define GSM7_H

#include "letters.h"

#define GSM_ESCAPE 0x1B

/* From 0 on, from 0x5B on and from 0x7B on; the others are ASCII's, but for four */
static const unsigned char gsm_low[32] = { '@', 0x12, '$', 0x16, 0xE8, 0xE9, 0xF9, 0xEC, 0xF2, 0xC7, '\n', 0xD8, 0xF8, ' ', 0xC5, 0xE5,
                                           '?', '_', '?', '?', '?', '?', '?', '?', '?', '?', '?', ' ', 0xC6, 0xE6, 0xDF, 0xC9 };
static const unsigned char gsm_other[10] = { 0xC4, 0xD6, 0xD1, 0xDC, 0x13, 0xE4, 0xF6, 0xF1, 0xFC, 0xE0 };
static const unsigned char gsm_escapes[] = { 0x14, '^', 0x28, '{', 0x29, '}', 0x2F, '\\', 0x3C, '[', 0x3D, '~', 0x3E, ']', 0x40, '|', 0x65, 0x14, 0 };

/* A code's character, after an escape if so */
static char gsm_char(int code, int escaped)
{
    int i;

    if (escaped) {
        for (i = 0; gsm_escapes[i]; i += 2) {
            if (gsm_escapes[i] == code) {
                return (char)gsm_escapes[i + 1];
            }
        }
        return '?';
    }
    return (char)(code < 0x20 ? gsm_low[code] : code >= 0x7B               ? gsm_other[code - 0x7B + 5]
                                            : code >= 0x5B && code <= 0x5F ? gsm_other[code - 0x5B]
                                            : code == 0x40                 ? 0x11
                                            : code == 0x60                 ? 0x10
                                            : code == 0x24                 ? '?'
                                                                           : code);
}

/* The codes for a character, 1 or 2; 0 if the alphabet does not have it. */
static int gsm_codes(char c, unsigned char *to)
{
    int i;

    for (i = 0; i < 0x80; i++) {
        if (i != GSM_ESCAPE && gsm_char(i, 0) == c && (c != '?' || i == '?') && (c != ' ' || i == ' ')) {
            to[0] = (unsigned char)i;
            return 1;
        }
    }
    for (i = 0; gsm_escapes[i]; i += 2) {
        if (gsm_escapes[i + 1] == (unsigned char)c) {
            to[0] = GSM_ESCAPE;
            to[1] = gsm_escapes[i];
            return 2;
        }
    }
    return 0;
}

typedef struct GsmText
{
    int wide;                /* two bytes a character, as it has one that the alphabet does not */
    int n, room;             /* how many it takes, and how many more there can be; less than 0: too long */
    unsigned char code[160]; /* if not wide */
} GsmText;

/* How a message can be sent. A long one with accents that the alphabet does not have
 * is sent without those, also in Vietnamese; there is no such way for Cyrillic. */
static void gsm_text(GsmText *t, const char *s)
{
    unsigned char two[2];
    int i, k, length = letter_count(s), missing = 0, cyrillic = 0;

    memset(t, 0, sizeof *t);
    for (i = 0; s[i]; i += 1 + letter_sign(s[i + 1])) {
        int n = letter_sign(s[i + 1]) ? 0 : gsm_codes(s[i], two);

        if (!n) {
            missing = 1;
            cyrillic |= letter_base(s[i]) == 1;
            two[0] = '?';
            if (letter_base(s[i]) > 1) {
                n = gsm_codes((char)(letter_base(s[i]) - (letter_small(s[i]) != s[i] ? 32 : 0)), two);
            }
            n = n ? n : 1;
        }
        for (k = 0; k < n; k++, t->n++) {
            if (t->n < 160) {
                t->code[t->n] = two[k];
            }
        }
    }
    t->room = 160 - t->n;
    if (cyrillic || (missing && length <= 70)) {
        t->wide = 1;
        t->n = length;
        t->room = (cyrillic ? 70 : 160) - length;
    }
}

#endif

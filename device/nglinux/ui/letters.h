/* The characters of the user interface, one byte each: ASCII, the letters of Latin-1 at
 * their places (0xC0 to 0xFF), Cyrillic from 0x80 on (capitals, then small ones; their
 * io is where Latin-1 has the signs for times and divided by), and some marks at 0x10,
 * and at 1 and 0x19 what only Ukrainian and Turkish have; Romanian has the places that
 * were left. For the letters that only Vietnamese has there is no room, so they take two
 * bytes: a Latin letter and one of two signs, which nothing is drawn for (letter_signed).
 * tools/fonts.py has the same list. Files on the memory card are UTF-8. */
#ifndef LETTERS_H
#define LETTERS_H

#include <string.h>

static const unsigned short letter_marks[] = { 0xBF, 0xA1, 0xA3, 0xA7, 0x20AC, 0xB0, 0xA5, 0xAB, 0xBB }; /* from 0x10 on */
#define LETTER_MARKS ((int)(sizeof letter_marks / sizeof letter_marks[0]))

static const unsigned short letter_ukrainian[] = { 0x404, 0x406, 0x407, 0x490, 0x454, 0x456, 0x457, 0x491 }; /* from 1 on */
static const unsigned short letter_turkish[] = { 0x11E, 0x15E, 0x130, 0x11F, 0x15F, 0x131 };                 /* from 0x19 on */
static int letter_dots;                                                                                      /* Turkish is written: i and its capital both have the dot, or both not */

static const unsigned short letter_romanian[] = { 0x102, 0x218, 0x21A, 0x103, 0x219, 0x21B }; /* A, S, T, a, s, t */
static const unsigned char letter_romanian_at[] = { 0x0B, 0x0E, 0x1F, 0x0C, 0x0F, 0x7F };

/* The signs, and Vietnamese: U+1EA1 and every second one up to U+1EF9, then d with a stroke,
 * o and u with a horn, i and u with a tilde. The Latin letter only has to be another one for
 * each, but has the right key and capital. A capital's number is one less than the small one's. */
#define LETTER_SIGNS  50
#define LETTER_BLOCK  45
#define LETTER_SIGN_1 '\t'
#define LETTER_SIGN_2 '\r'
static const char letter_signed[] = "a\ta\r\341\t\340\t\342\r\343\t\342\t\341\r\340\r\14\r\343\r\14\t"
                                    "e\te\r\353\t\351\t\350\t\352\r\353\r\352\t"
                                    "i\ri\t"
                                    "o\to\r\363\t\362\t\364\r\365\t\364\t\363\r\362\r\366\r\365\r\370\t"
                                    "u\tu\r\372\t\371\t\374\r\373\r\373\t"
                                    "\375\ry\ty\r\375\t"
                                    "d\t\366\t\374\t\357\t\372\r";
static const unsigned short letter_signed_last[] = { 0x111, 0x1A1, 0x1B0, 0x129, 0x169 };

static int letter_sign(char ch) { return ch == LETTER_SIGN_1 || ch == LETTER_SIGN_2; }

/* Which of them, or -1 */
static int letter_is_romanian(char ch)
{
    int i;

    for (i = 0; i < 6 && letter_romanian_at[i] != (unsigned char)ch; i++) {
    }
    return i < 6 ? i : -1;
}

static char letter_capital(char ch);
static char letter_small(char ch);

/* The character, and after 8 bits the sign that it needs; 0: none of these */
static int letter_from(unsigned int u)
{
    int i;

    if (u < ' ' && u != '\n') {
        return 0;
    }
    if (u < 0x7F || (u >= 0xC0 && u <= 0xFF && u != 0xD7 && u != 0xF7)) {
        return (int)u;
    }
    if (u >= 0x410 && u <= 0x44F) {
        return (int)(u - 0x410 + 0x80);
    }
    for (i = 0; i < LETTER_MARKS; i++) {
        if (letter_marks[i] == u) {
            return 0x10 + i;
        }
    }
    for (i = 0; i < 8; i++) {
        if (letter_ukrainian[i] == u) {
            return 1 + i;
        }
    }
    for (i = 0; i < 6; i++) {
        if (letter_turkish[i] == u) {
            return 0x19 + i;
        }
    }
    for (i = 0; i < 6; i++) { /* s and t also with a cedilla, as old programs have them */
        if (letter_romanian[i] == u || (u >> 1 == 0x162 >> 1 && i == (u & 1 ? 5 : 2))) {
            return letter_romanian_at[i];
        }
    }
    for (i = 0; i < LETTER_SIGNS; i++) {
        unsigned int small = i < LETTER_BLOCK ? 0x1EA1u + 2 * (unsigned int)i : letter_signed_last[i - LETTER_BLOCK];

        if (u == small || u == small - 1) {
            char base = letter_signed[2 * i];

            return (unsigned char)(u == small ? base : letter_capital(base)) | letter_signed[2 * i + 1] << 8;
        }
    }
    return u == 0x401 ? 0xD7 : u == 0x451                            ? 0xF7
                           : u == 0x2018 || u == 0x2019 || u == 0xB4 ? '\''
                           : u >= 0x201C && u <= 0x201E              ? '"'
                           : u >= 0x2010 && u <= 0x2015              ? '-'
                           : u == 0xA0                               ? ' '
                                                                     : 0;
}

static unsigned int letter_unicode(char ch)
{
    unsigned int c = (unsigned char)ch;

    if (letter_is_romanian(ch) >= 0) {
        return letter_romanian[letter_is_romanian(ch)];
    }
    return c && c <= 8                                           ? letter_ukrainian[c - 1]
           : c >= 0x19 && c <= 0x1E                              ? letter_turkish[c - 0x19]
           : c >= 0x10 && c < 0x10u + (unsigned int)LETTER_MARKS ? letter_marks[c - 0x10]
           : c >= 0x80 && c < 0xC0                               ? c - 0x80 + 0x410
           : c == 0xD7                                           ? 0x401
           : c == 0xF7                                           ? 0x451
                                                                 : c;
}

/* A letter without its accent, as a small one; 1 for a Cyrillic one, 0 if it is none. A sign
 * is none, too: it belongs to the letter before it. */
static int letter_base(char ch)
{
    static const char latin[] = "aaaaaaaceeeeiiiidnooooo\1ouuuuyts"; /* from 0xC0, and the same again from 0xE0 */
    int c = (unsigned char)ch;

    if (c && c <= 8) {
        return 1;
    }
    if (letter_is_romanian(ch) >= 0) {
        return "ast"[letter_is_romanian(ch) % 3];
    }
    if (c >= 0x19 && c <= 0x1E) {
        return "gsigsi"[c - 0x19];
    }
    return c == 0xFF ? 'y' : c >= 0xC0                        ? latin[c & 31]
                         : c >= 0x80                          ? 1
                         : (c | 32) >= 'a' && (c | 32) <= 'z' ? c | 32
                                                              : 0;
}

static char letter_small(char ch)
{
    int c = (unsigned char)ch;

    if (c && c <= 4) {
        return (char)(c + 4);
    }
    if (letter_is_romanian(ch) >= 0) {
        return (char)letter_romanian_at[letter_is_romanian(ch) % 3 + 3];
    }
    if (c == 0x1B || (c == 'I' && letter_dots)) {
        return c == 'I' ? 0x1E : 'i';
    }
    if (c >= 0x19 && c <= 0x1E) {
        return (char)(c < 0x1B ? c + 3 : c);
    }
    return (char)(letter_base(ch) && c > 9 && c != 0xDF && c != 0xFF ? c | 32 : c);
}

static char letter_capital(char ch)
{
    int c = (unsigned char)ch;

    if (c > 4 && c <= 8) {
        return (char)(c - 4);
    }
    if (letter_is_romanian(ch) >= 0) {
        return (char)letter_romanian_at[letter_is_romanian(ch) % 3];
    }
    if (c == 0x1E || (c == 'i' && letter_dots)) {
        return c == 'i' ? 0x1B : 'I';
    }
    if (c >= 0x19 && c <= 0x1E) {
        return (char)(c > 0x1B ? c - 3 : c);
    }
    return (char)(letter_base(ch) && c > 8 && c != 0xDF && c != 0xFF ? c & ~32 : c);
}

/* The key that has a letter; 0 for what needs none, the ' in "don't". */
static int letter_key(char ch)
{
    int base = letter_base(ch), c = (unsigned char)letter_small(ch);

    if (base != 1) {
        return base ? "22233344455566677778889999"[base - 'a'] : 0;
    }
    return c <= 8 ? "3442"[c - 5] : c == 0xF7 ? '3'
                                              : '2' + (c & 31) / 4;
}

/* The letter at *s with its sign, and *s after that */
static unsigned int letter_next(const char **s)
{
    char ch = *(*s)++, small = letter_small(ch);
    int i;

    if (!ch || !letter_sign(**s)) {
        return letter_unicode(ch);
    }
    for (i = 0; i < LETTER_SIGNS && (letter_signed[2 * i] != small || letter_signed[2 * i + 1] != **s); i++) {
    }
    ++*s;
    return i == LETTER_SIGNS ? letter_unicode(ch) : (i < LETTER_BLOCK ? 0x1EA1u + 2 * (unsigned int)i : letter_signed_last[i - LETTER_BLOCK]) - (small != ch);
}

/* The character and its sign to to, which has a 0 after them then. Returns how many bytes. */
static inline int letter_put(char *to, int letter)
{
    to[0] = (char)letter;
    to[1] = (char)(letter >> 8);
    to[2] = 0;
    return to[1] ? 2 : 1;
}

/* How many places a text takes on a line */
static inline int letter_count(const char *s)
{
    int n = 0;

    for (; *s; s++) {
        n += !letter_sign(*s);
    }
    return n;
}

/* So many bytes of a text, or one less if a letter would lose its sign */
static inline int letter_cut(const char *s, int n) { return n && letter_sign(s[n]) ? n - 1 : n; }

/* The next tone for the vowel at s: none, acute, grave, hook, tilde, dot below. 0 if it is no
 * vowel of Vietnamese; else what letter_from() returns. */
static inline int letter_tone(const char *s)
{
    static const unsigned short vowels[12][6] = {
        { 'a', 0xE1, 0xE0, 0x1EA3, 0xE3, 0x1EA1 },
        { 0x103, 0x1EAF, 0x1EB1, 0x1EB3, 0x1EB5, 0x1EB7 },
        { 0xE2, 0x1EA5, 0x1EA7, 0x1EA9, 0x1EAB, 0x1EAD },
        { 'e', 0xE9, 0xE8, 0x1EBB, 0x1EBD, 0x1EB9 },
        { 0xEA, 0x1EBF, 0x1EC1, 0x1EC3, 0x1EC5, 0x1EC7 },
        { 'i', 0xED, 0xEC, 0x1EC9, 0x129, 0x1ECB },
        { 'o', 0xF3, 0xF2, 0x1ECF, 0xF5, 0x1ECD },
        { 0xF4, 0x1ED1, 0x1ED3, 0x1ED5, 0x1ED7, 0x1ED9 },
        { 0x1A1, 0x1EDB, 0x1EDD, 0x1EDF, 0x1EE1, 0x1EE3 },
        { 'u', 0xFA, 0xF9, 0x1EE7, 0x169, 0x1EE5 },
        { 0x1B0, 0x1EE9, 0x1EEB, 0x1EED, 0x1EEF, 0x1EF1 },
        { 'y', 0xFD, 0x1EF3, 0x1EF7, 0x1EF9, 0x1EF5 },
    };
    char small[3] = { letter_small(s[0]), 0, 0 };
    const char *p = small;
    unsigned int u;
    int i, next;

    small[1] = s[0] && letter_sign(s[1]) ? s[1] : 0;
    u = letter_next(&p);
    for (i = 0; i < 72; i++) {
        if (vowels[i / 6][i % 6] == u) {
            next = letter_from(vowels[i / 6][(i + 1) % 6]);
            return small[0] == s[0] ? next : (next & ~0xFF) | (unsigned char)letter_capital((char)next);
        }
    }
    return 0;
}

/* In its place, as it gets no longer. What Latin-1 or UTF-8 has and this has not is a ?. */
static void text_from_utf8(char *s)
{
    const unsigned char *p = (const unsigned char *)s;

    while (*p) {
        int more = *p >= 0xF0 ? 3 : *p >= 0xE0 ? 2
                                : *p >= 0xC2   ? 1
                                               : 0,
            i = 1;
        unsigned int u = *p & (more ? 0x3Fu >> more : 0xFFu);

        while (i <= more && (p[i] & 0xC0) == 0x80) {
            u = u << 6 | (p[i++] & 63);
        }
        if (i <= more) { /* it is Latin-1 */
            u = *p;
            i = 1;
        }
        p += i;
        i = letter_from(u);
        *s++ = (char)(i ? i : '?');
        if (i >> 8) {
            *s++ = (char)(i >> 8);
        }
    }
    *s = 0;
}

/* One character, up to three bytes and a 0. Returns where the next one is. */
static const char *letter_to_utf8(char *to, const char *s)
{
    unsigned int u = letter_next(&s);

    if (u >= 0x800) {
        *to++ = (char)(0xE0 | u >> 12);
    }
    if (u >= 0x80) {
        *to++ = (char)(u >= 0x800 ? 0x80 | (u >> 6 & 63) : 0xC0 | u >> 6);
        u = 0x80 | (u & 63);
    }
    *to++ = (char)u;
    *to = 0;
    return s;
}

/* to has room for three bytes a character and a 0. */
static void text_to_utf8(char *to, const char *s)
{
    *to = 0;
    while (*s) {
        s = letter_to_utf8(to, s);
        to += strlen(to);
    }
}

#endif

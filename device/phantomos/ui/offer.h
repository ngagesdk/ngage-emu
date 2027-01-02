/* What one phone offers another in Arena: an app, or a game for GNUBoy or Java. It is a
 * message like any other, so the server and a PhantomOS that does not know it need nothing
 * for that (they have it as a log):
 *
 *   Log 1/1 #123456 s
 *   g 181204 524288 1a2b3c4d z
 *   Game.gb
 *   Game
 *
 * The kind, the bytes that go over the air and those on the card, the CRC-32 of the latter,
 * z if it is packed (pack.h) or n if not, the file's name, and what to call it. Somebody else
 * has written it, so nothing else than that is taken. */
#ifndef OFFER_H
#define OFFER_H

#include <string.h>

#define OFFER_MOST (16 * 1024 * 1024)

typedef struct Offer
{
    char kind; /* a: an app with its source (nga.h), g: for the Game Boy, j: Java */
    int id, packed, whole, flat;
    unsigned int crc;
    char file[40], title[40];
} Offer;

/* A number up to most, and the character after it has to be end; -1 if it is none */
static int offer_number(const char **p, int most, char end)
{
    int n = 0, digits = 0;

    for (; **p >= '0' && **p <= '9'; (*p)++, digits++) {
        n = n * 10 + **p - '0';
        if (n > most) {
            return -1;
        }
    }
    return digits && *(*p)++ == end ? n : -1;
}

/* A line without its end, or 0 if it is empty or too long */
static int offer_line(const char **p, char *to, int size)
{
    int n = 0;

    for (; **p && **p != '\n'; (*p)++) {
        if (n == size - 1) {
            return 0;
        }
        to[n++] = **p;
    }
    to[n] = 0;
    *p += **p == '\n';
    return n;
}

static int offer_ends(const char *s, const char *with)
{
    int n = (int)strlen(s), k = (int)strlen(with), i;

    for (i = 0; n > k && i < k && (s[n - k + i] | 32) == with[i]; i++) {
    }
    return n > k && i == k;
}

/* Symbian's programs and packages are not for this, whatever they are called: their first
 * 20 bytes say what they are. Of a file with less, n is smaller. */
static int offer_symbian(const unsigned char *b, int n)
{
    static const unsigned char sis[] = { 0x19, 0x04, 0x00, 0x10 }, sis9[] = { 0x7A, 0x1A, 0x20, 0x10 };

    return (n >= 12 && !memcmp(b + 8, sis, 4)) || (n >= 4 && !memcmp(b, sis9, 4)) || (n >= 20 && !memcmp(b + 16, "EPOC", 4));
}

/* A name for a file of this kind, and nothing that is somewhere else or hidden */
static int offer_file(char kind, const char *s)
{
    static const char *const symbian[] = { ".sis", ".sisx", ".app", ".exe", ".dll", ".mdl", ".pkg", ".ngage" };
    int i;

    for (i = 0; i < (int)(sizeof symbian / sizeof symbian[0]); i++) {
        if (offer_ends(s, symbian[i])) {
            return 0;
        }
    }

    for (i = 0; s[i]; i++) {
        if ((unsigned char)s[i] < ' ' || strchr("\\/:*?\"<>|\177", s[i])) {
            return 0;
        }
    }
    if (!i || *s == '.' || *s == ' ' || s[i - 1] == '.' || s[i - 1] == ' ') {
        return 0;
    }
    return kind == 'a' ? offer_ends(s, ".nga") : kind == 'j' ? offer_ends(s, ".jar")
                                                             : offer_ends(s, ".gb") || offer_ends(s, ".gbc");
}

/* 1 if this message is one */
static int offer_read(Offer *o, const char *t)
{
    int i;

    if (strncmp(t, "Log 1/1 #", 9)) {
        return 0;
    }
    t += 9;
    o->id = offer_number(&t, 99999999, ' ');
    if (o->id <= 0 || strncmp(t, "s\n", 2) || !t[2] || !strchr("agj", t[2]) || t[3] != ' ') {
        return 0;
    }
    o->kind = t[2];
    t += 4;
    o->packed = offer_number(&t, OFFER_MOST, ' ');
    o->whole = o->packed > 0 ? offer_number(&t, OFFER_MOST, ' ') : 0;
    if (o->whole <= 0) {
        return 0;
    }
    for (o->crc = 0, i = 0; i < 8; i++, t++) {
        int c = *t >= '0' && *t <= '9' ? *t - '0' : *t >= 'a' && *t <= 'f' ? *t - 'a' + 10
                                                                           : -1;

        if (c < 0) {
            return 0;
        }
        o->crc = o->crc << 4 | (unsigned int)c;
    }
    if (t[0] != ' ' || (t[1] != 'z' && t[1] != 'n') || t[2] != '\n') {
        return 0;
    }
    o->flat = t[1] == 'n';
    t += 3;
    return (!o->flat || o->packed == o->whole) && offer_line(&t, o->file, sizeof o->file) && offer_file(o->kind, o->file) &&
           offer_line(&t, o->title, sizeof o->title);
}

#endif

/* Contacts in a VCF file, as other phones and PCs have them: vCard 2.1, 3.0 and 4.0 are
 * read, as much of them as a contact here has. Written is 2.1, which old phones know, too.
 * This has no files, so that tests/test_words.c can run it on a PC. */
#ifndef VCARD_H
#define VCARD_H

#include "letters.h"

#define VC_NAME    37 /* with the 0 */
#define VC_NUMBER  32
#define VC_NUMBERS 6
#define VC_TEXT    1024 /* the most that vcard_text() writes */

typedef struct VCard
{
    char name[VC_NAME]; /* in the font's characters */
    int n;
    struct
    {
        char number[VC_NUMBER];
        const char *kind; /* "home" and so on, or "" */
    } tel[VC_NUMBERS];
    /* what is being read */
    int inside, formatted /* the name is from FN, which is better than N */;
    int at, ended;
    char line[512]; /* a longer one is cut: pictures are not used */
} VCard;

static char vc_upper(char c) { return (char)(c >= 'a' && c <= 'z' ? c - 32 : c); }

/* Is this one of the words of s, up to its end or a colon? */
static int vc_has(const char *s, const char *word)
{
    int i;

    for (; *s && *s != ':'; s++) {
        for (i = 0; word[i] && vc_upper(s[i]) == word[i]; i++) {
        }
        if (!word[i]) {
            return 1;
        }
    }
    return 0;
}

static int vc_hex(char c)
{
    c = vc_upper(c);
    return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                                                 : -1;
}

/* In its place: =C3=BC is two characters. */
static void vc_quoted(char *s)
{
    char *to = s;

    while (*s) {
        if (*s == '=' && vc_hex(s[1]) >= 0 && vc_hex(s[2]) >= 0) {
            *to = (char)(vc_hex(s[1]) << 4 | vc_hex(s[2]));
            to += *to != 0;
            s += 3;
        } else {
            *to++ = *s++;
        }
    }
    *to = 0;
}

/* The next part of a value, which ends with a semicolon; without what protects characters. */
static char *vc_part(char **value)
{
    char *s = *value, *to = s, *start = s;

    while (*s && *s != ';') {
        if (*s == '\\' && s[1]) {
            s++;
            *to++ = (char)(*s == 'n' || *s == 'N' ? ' ' : *s);
            s++;
        } else {
            *to++ = *s++;
        }
    }
    *value = *s ? s + 1 : s;
    *to = 0;
    return start;
}

/* Adds text to the name, after a space if it is not the first. */
static void vc_name(VCard *v, char *text)
{
    int n = (int)strlen(v->name);

    text_from_utf8(text);
    while (*text == ' ') {
        text++;
    }
    if (n && *text && n < VC_NAME - 1) {
        v->name[n++] = ' ';
    }
    for (; *text && n < VC_NAME - 1; text++) {
        v->name[n++] = (char)(*text == '\n' ? ' ' : *text);
    }
    n -= n && letter_sign(*text); /* no room for the sign */
    while (n && v->name[n - 1] == ' ') {
        n--;
    }
    v->name[n] = 0;
}

static void vc_number(VCard *v, const char *params, const char *s)
{
    char *to = v->tel[v->n].number;
    int n = 0;

    if (v->n == VC_NUMBERS) {
        return;
    }
    if (vc_upper(s[0]) == 'T' && vc_upper(s[1]) == 'E' && vc_upper(s[2]) == 'L' && s[3] == ':') { /* 4.0 */
        s += 4;
    }
    for (; *s && *s != ';' && n < VC_NUMBER - 1; s++) {
        if ((*s >= '0' && *s <= '9') || *s == '*' || *s == '#' || (*s == '+' && !n)) {
            to[n++] = *s;
        } else if (!strchr(" -/().", *s)) {
            break; /* a pause, or something else that is no number */
        }
    }
    to[n] = 0;
    if (!n || (n == 1 && *to == '+')) {
        return;
    }
    v->tel[v->n++].kind = vc_has(params, "FAX") ? "fax" : vc_has(params, "WORK") ? "work"
                                                      : vc_has(params, "HOME")   ? "home"
                                                      : vc_has(params, "CELL")   ? "cell"
                                                                                 : "";
}

/* 1 if this line was the end of a card, which is in v then */
static int vc_line(VCard *v)
{
    char *name = v->line, *value, *p, *family;
    int quoted, in = 0;

    v->line[v->at] = 0;
    v->at = v->ended = 0;
    for (value = name; *value && (*value != ':' || in); value++) {
        in ^= *value == '"';
    }
    if (!*value) {
        return 0;
    }
    quoted = vc_has(name, "QUOTED-PRINTABLE");
    *value++ = 0;
    for (p = name; *p && *p != ';'; p++) { /* "item1.TEL" */
        if (*p == '.') {
            name = p + 1;
        }
    }
    p = name;
    while (*p && *p != ';') {
        *p = vc_upper(*p);
        p++;
    }
    p += *p != 0; /* its parameters */
    if (p != name + strlen(name)) {
        p[-1] = 0;
    }
    if (quoted) {
        vc_quoted(value);
    }
    if (!strcmp(name, "BEGIN") && vc_has(value, "VCARD")) {
        v->inside = 1;
        v->name[0] = 0;
        v->n = v->formatted = 0;
    } else if (!v->inside) {
        return 0;
    } else if (!strcmp(name, "END")) {
        v->inside = 0;
        return 1;
    } else if (!strcmp(name, "FN")) {
        char *text = vc_part(&value);

        if (*text && !v->formatted) {
            v->name[0] = 0;
            vc_name(v, text);
            v->formatted = v->name[0] != 0;
        }
    } else if (!strcmp(name, "N") && !v->formatted) {
        family = vc_part(&value);
        v->name[0] = 0;
        vc_name(v, vc_part(&value));
        vc_name(v, family);
    } else if (!strcmp(name, "TEL")) {
        vc_number(v, p, value);
    }
    return 0;
}

/* The next character of the file, or -1 after its last. 1 if a card is complete, in v. */
static int vc_char(VCard *v, int c)
{
    int done = 0;

    if (c == '\r') {
        return 0;
    }
    if (v->ended) { /* does the line go on in this one? */
        v->ended = 0;
        if (c == ' ' || c == '\t') {
            return 0;
        }
        done = vc_line(v);
    }
    if (c == '\n' || c < 0) {
        if (c == '\n' && v->at && v->line[v->at - 1] == '=') {
            v->line[v->at] = 0;
            if (vc_has(v->line, "QUOTED-PRINTABLE")) {
                v->at--;
                return done;
            }
        }
        v->ended = c == '\n' && v->at;
        return done | (c < 0 && v->at ? vc_line(v) : 0);
    }
    if (v->at < (int)sizeof v->line - 1) {
        v->line[v->at++] = (char)c;
    }
    return done;
}

/* The name for the i-th number: from the second on, with what it is. */
static void vc_name_of(const VCard *v, int i, char *to)
{
    const char *kind = i ? v->tel[i].kind : "";
    char digit[2] = { (char)('1' + i), 0 };
    int n = 0, room;

    kind = i && !*kind ? digit : kind;
    room = VC_NAME - 1 - (*kind ? (int)strlen(kind) + 1 : 0);
    for (; v->name[n] && n < room; n++) {
        to[n] = v->name[n];
    }
    n = letter_cut(v->name, n);
    if (*kind) {
        to[n++] = ' ';
        strcpy(to + n, kind);
    } else {
        to[n] = 0;
    }
}

static char *vc_put(char *to, const char *s)
{
    while (*s) {
        *to++ = *s++;
    }
    return to;
}

static char *vc_put_name(char *to, const char *property, const char *name, const char *end)
{
    char utf[3 * VC_NAME + 1];
    const char *p;
    int plain = 1;

    text_to_utf8(utf, name);
    for (p = utf; *p; p++) {
        plain &= *p >= ' ' && *p < 127 && *p != '=';
    }
    to = vc_put(vc_put(to, property), plain ? ":" : ";CHARSET=UTF-8;ENCODING=QUOTED-PRINTABLE:");
    for (p = utf; *p; p++) {
        if (*p == ';' || *p == '\\') {
            *to++ = '\\';
        }
        if (plain || (*p >= '0' && *p < 127 && *p != '=')) {
            *to++ = *p;
        } else {
            *to++ = '=';
            *to++ = "0123456789ABCDEF"[(unsigned char)*p >> 4];
            *to++ = "0123456789ABCDEF"[*p & 15];
        }
    }
    return vc_put(vc_put(to, end), "\r\n");
}

/* A contact as a card; to has room for VC_TEXT characters. */
static void vcard_text(char *to, const char *name, const char *number)
{
    to = vc_put(to, "BEGIN:VCARD\r\nVERSION:2.1\r\n");
    to = vc_put_name(to, "N", name, ";;;;");
    to = vc_put_name(to, "FN", name, "");
    to = vc_put(vc_put(vc_put(to, "TEL;CELL:"), number), "\r\nEND:VCARD\r\n");
    *to = 0;
}

#endif

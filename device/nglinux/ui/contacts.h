/* The names and numbers of people, in contacts.txt on the memory card: a line
 * for each, the name, a tab and the number. If the file had other lines, or
 * more than fit here, it stays as contacts.old when a new one is written. */
#ifndef CONTACTS_H
#define CONTACTS_H

#include "letters.h"
#include "phone.h"
#include "store.h"

#define CONTACTS     200
#define CONTACT_NAME 36 /* a letter that only Vietnamese has counts twice */

typedef struct Contact
{
    char name[CONTACT_NAME + 1], number[PH_DIGITS + 2];
} Contact;

static struct
{
    int n;
    Contact c[CONTACTS]; /* by name */
    int others;          /* the file has lines that are not here */
} contacts;

static int is_number(const char *s)
{
    int i = *s == '+';

    if (!s[i]) {
        return 0;
    }
    for (; s[i]; i++) {
        if ((s[i] < '0' || s[i] > '9') && s[i] != '*' && s[i] != '#') {
            return 0;
        }
    }
    return i <= PH_DIGITS + (*s == '+');
}

/* Capitals count as small letters, and accents do not count. */
static int name_order(const char *a, const char *b)
{
    for (;; a++, b++) {
        int x, y;

        a += letter_sign(*a);
        b += letter_sign(*b);
        x = letter_base(*a);
        y = letter_base(*b);

        x = x > 1 ? x : (unsigned char)letter_small(*a);
        y = y > 1 ? y : (unsigned char)letter_small(*b);
        if (x != y) {
            return x - y;
        }
        if (!x) {
            return 0;
        }
    }
}

/* Puts one in its place; -1 if there is no room, else where it is. */
static int contact_add(const Contact *c)
{
    int i = contacts.n;

    if (i == CONTACTS) {
        return -1;
    }
    for (; i && name_order(contacts.c[i - 1].name, c->name) > 0; i--) {
        contacts.c[i] = contacts.c[i - 1];
    }
    contacts.c[i] = *c;
    contacts.n++;
    return i;
}

static void contact_delete(int i)
{
    contacts.n--;
    memmove(contacts.c + i, contacts.c + i + 1, (contacts.n - i) * sizeof contacts.c[0]);
}

/* The same number, also if one has the country's code and the other a 0:
 * +49 30 123456 and 030 123456. */
static int same_number(const char *a, const char *b)
{
    int n, k;

    if (!strcmp(a, b)) {
        return 1;
    }
    if (!is_number(a) || !is_number(b)) {
        return 0;
    }
    while (*a == '+' || *a == '0') {
        a++;
    }
    while (*b == '+' || *b == '0') {
        b++;
    }
    n = (int)strlen(a);
    k = (int)strlen(b);
    return n >= 6 && k >= 6 && !strcmp(a + (n > k ? n - k : 0), b + (k > n ? k - n : 0));
}

static const char *contact_name(const char *number)
{
    int i;

    for (i = 0; i < contacts.n; i++) {
        if (same_number(contacts.c[i].number, number)) {
            return contacts.c[i].name;
        }
    }
    return NULL;
}

static void contacts_load(void)
{
    static Store s;
    char line[160];

    if (store_read(&s, STORE "contacts.txt")) {
        return;
    }
    while (store_line(&s, line, sizeof line)) {
        char *p = line + (strncmp(line, "\xEF\xBB\xBF", 3) ? 0 : 3), *q; /* Windows may begin a file so */
        Contact c;
        int k;

        q = store_field(&p);
        text_from_utf8(q);
        strlcpy(c.name, q, sizeof c.name);
        if (strlen(q) >= sizeof c.name) {
            c.name[letter_cut(q, sizeof c.name - 1)] = 0;
        }
        q = store_field(&p);
        for (k = 0; *q && k < (int)sizeof c.number - 1; q++) {
            if (!strchr(" -/().", *q)) { /* as people write them */
                c.number[k++] = *q;
            }
        }
        c.number[k] = 0;
        if (*q || !c.name[0] || !is_number(c.number) || contact_add(&c) < 0) {
            contacts.others |= line[0] != 0;
        }
    }
}

static int contacts_save(void)
{
    static Store s;
    char utf[3 * CONTACT_NAME + 1];
    int i, r;

    if (store_begin(&s)) {
        return -1;
    }
    for (i = 0; i < contacts.n; i++) {
        text_to_utf8(utf, contacts.c[i].name);
        store_text(&s, utf);
        store_char(&s, '\t');
        store_text(&s, contacts.c[i].number);
        store_text(&s, "\r\n");
    }
    r = store_end(&s, STORE "contacts.txt", contacts.others ? STORE "contacts.old" : NULL);
    contacts.others &= r;
    return r;
}

#endif

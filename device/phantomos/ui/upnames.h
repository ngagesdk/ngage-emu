/* Which files an update may bring, by their names on the card. For update.h, and
 * without anything of the phone's, for the tests. */
#ifndef UPNAMES_H
#define UPNAMES_H

#include <ctype.h>
#include <string.h>

#define UPDATE_NAME 80

/* What the user has made: an update leaves it alone */
static int update_owned(const char *name)
{
    static const char *const own[] = { "notes/", "saves/", "games/", "arena/" };
    const char *p = name + 8;
    char start[8];
    unsigned int i, k;

    if (strncmp(name, "nglinux/", 8) || !strcmp(p, "BUILD-INFO.txt")) {
        return 0;
    }
    for (i = 0; i < sizeof start - 1 && p[i]; i++) { /* the card makes no difference between them */
        start[i] = (char)tolower((unsigned char)p[i]);
    }
    start[i] = 0;
    for (k = 0; k < 4 && strncmp(start, own[k], strlen(own[k])); k++) {
    }
    if (k == 4 && (!strchr(p, '/') || !strncmp(start, "link/", 5))) { /* contacts, messages, settings, Bluetooth's keys, the account */
        i = (unsigned int)strlen(p);
        return i > 4 && p[i - 4] == '.' && (p[i - 3] | 32) == 't' && (p[i - 2] | 32) == 'x' && (p[i - 1] | 32) == 't';
    }
    return k < 4;
}

/* Only what nglinux.zip has, wherever the index comes from */
static int update_allowed(const char *name)
{
    static const char *const folders[] = { "System/", "ngboot/", "nglinux/" };
    const char *p;
    unsigned int i;

    for (p = name; *p; p++) {
        if (*p < ' ' || *p > '~' || *p == '\\' || *p == ':' || (*p == '.' && p[1] == '.')) {
            return 0;
        }
    }
    for (i = 0; i < 3; i++) {
        if (!strncmp(name, folders[i], strlen(folders[i]))) {
            return p[-1] != '/' && strlen(name) < UPDATE_NAME - 6;
        }
    }
    return 0;
}

#endif

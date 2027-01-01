/* What a program says about itself: its name, icon and more, in the last 512 bytes of its
 * file, where phantomos.py --app puts them. A program without them is one as well. */
#ifndef APPS_H
#define APPS_H

#include "letters.h"
#include "ng.h"
#include <sys/stat.h>

#define APP_MARK "NGAPP1" /* and two zeros */

typedef struct AppLabel
{
    char mark[8];
    char name[32], version[16], author[32], about[136]; /* UTF-8, each with a 0 */
    unsigned char icon[288];                            /* as in ngicons.h; all 0: none */
} AppLabel;

/* 1 if it has one: the texts are then in the characters of letters.h */
static int app_label(const char *path, AppLabel *l)
{
    int fd = open(path, O_RDONLY), ok;

    ok = fd >= 0 && lseek(fd, -(int)sizeof *l, SEEK_END) > 0 && read(fd, l, sizeof *l) == (int)sizeof *l &&
         !memcmp(l->mark, APP_MARK "\0", sizeof l->mark);
    if (fd >= 0) {
        close(fd);
    }
    if (!ok) {
        memset(l, 0, sizeof *l);
        return 0;
    }
    l->name[sizeof l->name - 1] = l->version[sizeof l->version - 1] = l->author[sizeof l->author - 1] = l->about[sizeof l->about - 1] = 0;
    text_from_utf8(l->name);
    text_from_utf8(l->version);
    text_from_utf8(l->author);
    text_from_utf8(l->about);
    return 1;
}

/* Those that were read already: reading all of them for each picture takes too long. A file
 * that has changed is read again. */
typedef struct AppKnown
{
    struct AppKnown *next;
    int size, has_icon;
    long time;
    AppLabel label;
    char path[]; /* of the file */
} AppKnown;

/* NULL without memory for it, or without the file */
static const AppKnown *app_known(const char *path)
{
    static AppKnown *all;
    AppKnown *k;
    struct stat st;
    int i;

    if (stat(path, &st)) {
        return NULL;
    }
    for (k = all; k && strcmp(k->path, path); k = k->next) {
    }
    if (k && k->size == (int)st.st_size && k->time == (long)st.st_mtime) {
        return k;
    }
    if (!k) {
        k = malloc(sizeof *k + strlen(path) + 1);
        if (!k) {
            return NULL;
        }
        strcpy(k->path, path);
        k->next = all;
        all = k;
    }
    k->size = (int)st.st_size;
    k->time = (long)st.st_mtime;
    app_label(path, &k->label);
    for (i = k->has_icon = 0; i < (int)sizeof k->label.icon; i++) {
        k->has_icon |= k->label.icon[i];
    }
    return k;
}

#endif

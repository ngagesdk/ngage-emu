/* The saved games of the games in nglinux/games: finds them, copies them to
 * nglinux/saves on the card and back, and deletes them. No screen here. The card has to
 * be writable already.
 *
 * Games save on C:, which is the folder nglinux/c in each one's own, so that has their
 * settings too. Pocket Kingdom is the exception: its save is beside its own files. */
#ifndef SAVES_H
#define SAVES_H

#include "files.h"

#define SAVES_C     "/nglinux/c"
#define SAVES_EXTRA "/System/Apps/6RAH/save.dat"

typedef struct Saves
{
    char game[FL_PATH], copy[FL_PATH]; /* the game's folder, and the copy's */
    int files, kb;                     /* what saves_look() has found */
} Saves;

static Saves sv;

static int saves_low(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/* Symbian and N-Gage Arena keep these on C: for themselves, for every game. rel is
 * the path on C:. */
static int saves_system(const char *rel)
{
    static const char *const others[] = { "/system/system.ini", "/system/data/dtstor.ini", "/system/data/cdbv2.dat", "/system/data/gamecomms.ini", "/system/shareddata/10005", "/system/shareddata/101f8a5a.ini", "/system/apps/gamemgr/", "/system/temp/" };
    int i, k, n = (int)(sizeof others / sizeof others[0]);

    for (i = 0; i < n; i++) {
        for (k = 0; others[i][k] && saves_low(rel[k]) == others[i][k]; k++) {
        }
        if (!others[i][k]) {
            return 1;
        }
    }
    return 0;
}

/* Calls each() for the files below path, which it needs as it goes; base is where the
 * part begins that each() gets as the second one. */
static int saves_walk(char *path, int base, int (*each)(const char *path, const char *rel))
{
    struct dirent e, *p;
    struct stat st;
    DIR *d = opendir(path);
    int r = FL_OK;

    if (!d) {
        return FL_OK; /* there is none */
    }
    while (!r && !readdir_r(d, &e, &p) && p) {
        int n;

        if (!strcmp(e.d_name, ".") || !strcmp(e.d_name, "..")) {
            continue;
        }
        n = fl_add(path, e.d_name);
        if (n < 0) {
            r = FL_LONG;
        } else {
            r = stat(path, &st) ? FL_FAILED : S_ISDIR(st.st_mode) ? saves_walk(path, base, each)
                                                                  : each(path, path + base);
            path[n] = 0;
        }
    }
    closedir(d);
    return r;
}

/* Whether there is a file below path that is the game's own. Unlike saves_walk() it
 * reads a folder's names together, asks nothing about each file, and ends with the first
 * one: the list of all games needs no more, and the card is slow. */
static int saves_any(char *path, int base)
{
    char names[1024] __attribute__((aligned(8)));
    int fd = open(path, O_RDONLY), n = 0, at, was, r = 0;

    while (fd >= 0 && !r && (n = sys_getdents64(fd, (struct linux_dirent64 *)names, sizeof names)) > 0) {
        for (at = 0; at < n && !r; at += ((struct linux_dirent64 *)(names + at))->d_reclen) {
            const struct linux_dirent64 *e = (const struct linux_dirent64 *)(names + at);

            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || (was = fl_add(path, e->d_name)) < 0) {
                continue;
            }
            if (e->d_type != DT_DIR) {
                r = !saves_system(path + base);
            } else if (strlen(path) + 1 < FL_PATH) {
                int end = (int)strlen(path);

                path[end] = '/';
                path[end + 1] = 0;
                if (!saves_system(path + base)) {
                    path[end] = 0;
                    r = saves_any(path, base);
                }
            }
            path[was] = 0;
        }
    }
    if (fd >= 0) {
        close(fd);
    }
    return r;
}

/* a and b in one path; 0 if it is too long */
static int saves_path(char *to, const char *a, const char *b)
{
    size_t n = strlen(a), m = strlen(b);

    if (n + m >= FL_PATH) {
        return 0;
    }
    memmove(to, a, n);
    memcpy(to + n, b, m + 1);
    return 1;
}

static int saves_there(const char *path)
{
    struct stat st;

    return !stat(path, &st);
}

static int saves_count(const char *path, const char *rel)
{
    struct stat st;

    if (!saves_system(rel) && !stat(path, &st)) {
        sv.files++;
        sv.kb += ((int)st.st_size + 1023) / 1024;
    }
    return FL_OK;
}

/* The number of files that the game in folder has saved */
static int saves_look(const char *folder)
{
    static char path[FL_PATH];

    saves_path(sv.game, folder, "");
    sv.files = sv.kb = 0;
    if (saves_path(path, sv.game, SAVES_C)) {
        saves_walk(path, (int)strlen(path), saves_count);
    }
    if (saves_path(path, sv.game, SAVES_EXTRA)) {
        saves_count(path, SAVES_EXTRA);
    }
    return sv.files;
}

static int saves_has(const char *folder)
{
    static char path[FL_PATH];

    return (saves_path(path, folder, SAVES_C) && saves_any(path, (int)strlen(path))) || (saves_path(path, folder, SAVES_EXTRA) && saves_there(path));
}

/* A file or a folder from one place to another where nothing is */
static int saves_copy(const char *from, const char *to)
{
    char *p;

    saves_path(fl.from, from, "");
    saves_path(fl.to, to, "");
    for (p = strchr(fl.to + 1, '/'); p; p = strchr(p + 1, '/')) { /* the folders that it is in */
        *p = 0;
        if (!saves_there(fl.to) && mkdir(fl.to, 0755)) {
            return FL_FULL;
        }
        *p = '/';
    }
    return fl_copy_tree();
}

static int saves_clear(const char *path)
{
    int (*step)(void) = fl.step;
    int r = FL_OK;

    fl.step = NULL;
    if (saves_there(path)) {
        saves_path(fl.from, path, "");
        r = fl_delete_tree(fl.from);
    }
    fl.step = step;
    return r;
}

/* Copies the saves of sv.game to sv.copy, which gets its name when all is there */
static int saves_backup(void)
{
    static char from[FL_PATH], to[FL_PATH], part[FL_PATH];
    int r = FL_OK, n = (int)(strrchr(sv.copy, '/') - sv.copy);

    fl.files = 0;
    fl.kb = 0;
    if (saves_there(sv.copy)) {
        return FL_THERE;
    }
    memcpy(part, sv.copy, (size_t)n);
    part[n] = 0;
    if (!saves_path(part, part, "/part") || !saves_path(from, sv.game, SAVES_C) || !saves_path(to, part, "/c")) {
        return FL_LONG;
    }
    r = saves_clear(part);
    if (!r && saves_there(from)) {
        r = saves_copy(from, to);
    }
    if (!r && saves_path(from, sv.game, SAVES_EXTRA) && saves_there(from)) {
        r = saves_path(to, part, "/save.dat") ? saves_copy(from, to) : FL_LONG;
    }
    if (!r) {
        r = fl_rename(part, sv.copy) ? FL_FAILED : FL_OK;
    }
    if (r) {
        saves_clear(part);
    }
    return r;
}

/* The saves of sv.game are again what sv.copy has. What is there now stays until all of
 * the copy is there beside it. */
static int saves_restore(void)
{
    static char c[FL_PATH], c_new[FL_PATH], c_old[FL_PATH], x[FL_PATH], x_new[FL_PATH], from[FL_PATH];
    int r, extra, some;

    fl.files = 0;
    fl.kb = 0;
    if (!saves_path(c, sv.game, SAVES_C) || !saves_path(c_new, c, ".new") || !saves_path(c_old, c, ".old") || !saves_path(x, sv.game, SAVES_EXTRA) || !saves_path(x_new, x, ".new") || !saves_path(from, sv.copy, "/save.dat")) {
        return FL_LONG;
    }
    r = saves_clear(c_new);
    r = r ? r : saves_clear(x_new);
    if (saves_there(c)) { /* else the old one is all there is */
        r = r ? r : saves_clear(c_old);
    }
    extra = saves_there(from);
    if (!r && extra) {
        r = saves_copy(from, x_new);
    }
    saves_path(from, sv.copy, "/c");
    some = saves_there(from); /* the game may have had save.dat only */
    if (!r && some) {
        r = saves_copy(from, c_new);
    }
    if (!r && saves_there(c) && fl_rename(c, c_old)) {
        r = FL_FAILED;
    }
    if (!r && some && fl_rename(c_new, c)) {
        fl_rename(c_old, c);
        r = FL_FAILED;
    }
    if (r) {
        saves_clear(c_new);
        saves_clear(x_new);
        return r;
    }
    if (extra) {
        r = fl_rename(x_new, x) ? FL_FAILED : FL_OK;
    }
    saves_clear(c_old);
    return r;
}

/* If the phone went off between the two names that saves_restore() changes: 1 if there
 * is something to do, which fix does. */
static int saves_broken(const char *folder, int fix)
{
    static char c[FL_PATH], old[FL_PATH];

    if (!saves_path(c, folder, SAVES_C) || !saves_path(old, c, ".old") || saves_there(c) || !saves_there(old)) {
        return 0;
    }
    return !fix || !fl_rename(old, c);
}

static int saves_remove(const char *path, const char *rel)
{
    if (saves_system(rel)) {
        return FL_OK;
    }
    fl.files++;
    return unlink(path) ? FL_FAILED : FL_OK;
}

static int saves_delete(void)
{
    static char path[FL_PATH];
    int r;

    fl.files = 0;
    fl.kb = 0;
    if (!saves_path(path, sv.game, SAVES_C)) {
        return FL_LONG;
    }
    r = saves_walk(path, (int)strlen(path), saves_remove);
    if (!r && saves_path(path, sv.game, SAVES_EXTRA) && saves_there(path)) {
        r = saves_remove(path, SAVES_EXTRA);
    }
    return r;
}

#endif

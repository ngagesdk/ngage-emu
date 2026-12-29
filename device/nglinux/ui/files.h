/* Copies, moves and deletes files and folders with all that is in them, for Files
 * in the user interface. The card has to be writable already. */
#ifndef FILES_H
#define FILES_H

#include <string.h>

#define FL_PATH 512

enum
{
    FL_OK,
    FL_THERE,  /* the new place has something of that name already */
    FL_INSIDE, /* a folder cannot go into itself */
    FL_LONG,   /* the path is */
    FL_CANCEL,
    FL_FULL,
    FL_FAILED
};

typedef struct Files
{
    char from[FL_PATH], to[FL_PATH];
    int files;         /* done so far */
    unsigned int kb;   /* the same */
    int (*step)(void); /* now and then: 1 to stop */
} Files;

static Files fl;

static int fl_rename(const char *from, const char *to)
{
#ifdef __NR_rename
    return syscall(__NR_rename, from, to) ? -1 : 0;
#else
    return rename(from, to);
#endif
}

/* The name number i in the order of the folder, whole. 0 if there is none. */
static int fl_name(const char *path, int i, char *name, int max)
{
    DIR *d = opendir(path);
    struct dirent e, *p;
    int found = 0;

    while (d && !found && !readdir_r(d, &e, &p) && p) {
        if (strcmp(e.d_name, ".") && strcmp(e.d_name, "..") && !i--) {
            found = (int)strlen(e.d_name) < max;
            if (found) {
                strcpy(name, e.d_name);
            }
            break;
        }
    }
    if (d) {
        closedir(d);
    }
    return found;
}

/* Adds "/name". The length before, to cut it again, or -1 without room. */
static int fl_add(char *path, const char *name)
{
    int n = (int)strlen(path);

    if (n + (int)strlen(name) + 2 > FL_PATH) {
        return -1;
    }
    path[n] = '/';
    strcpy(path + n + 1, name);
    return n;
}

/* Deletes what is at path, which it needs as it goes and gives back unchanged. */
static int fl_delete_tree(char *path)
{
    static char name[256]; /* not in use any more when it goes deeper */
    struct stat st;

    if (fl.step && fl.step()) {
        return FL_CANCEL;
    }
    if (stat(path, &st)) {
        return FL_FAILED;
    }
    if (!S_ISDIR(st.st_mode)) {
        fl.files++;
        return unlink(path) ? FL_FAILED : FL_OK;
    }
    while (fl_name(path, 0, name, sizeof name)) { /* always the first, as they go */
        int r, n = fl_add(path, name);

        if (n < 0) {
            return FL_LONG;
        }
        r = fl_delete_tree(path);
        path[n] = 0;
        if (r) {
            return r;
        }
    }
    return rmdir(path) ? FL_FAILED : FL_OK;
}

static int fl_copy_file(void)
{
    static char b[16384];
    int in = open(fl.from, O_RDONLY), out, n = 0, r = FL_OK;

    if (in < 0) {
        return FL_FAILED;
    }
    out = open(fl.to, O_WRONLY | O_CREAT | O_EXCL, 0755);
    if (out < 0) {
        close(in);
        return FL_FAILED;
    }
    while (!r && (n = (int)read(in, b, sizeof b)) > 0) {
        if (write(out, b, (size_t)n) != n) {
            r = FL_FULL;
        } else if (fl.step && fl.step()) {
            r = FL_CANCEL;
        }
        fl.kb += (unsigned int)n / 1024;
    }
    if (!r && (n < 0 || fsync(out))) { /* it is on the card before the next one */
        r = FL_FAILED;
    }
    close(in);
    close(out);
    fl.files++;
    return r;
}

static int fl_copy_tree(void)
{
    struct stat st;
    struct dirent e, *p;
    DIR *d;
    int r = FL_OK;

    if (fl.step && fl.step()) {
        return FL_CANCEL;
    }
    if (stat(fl.from, &st)) {
        return FL_FAILED;
    }
    if (!S_ISDIR(st.st_mode)) {
        return S_ISREG(st.st_mode) ? fl_copy_file() : FL_FAILED;
    }
    if (mkdir(fl.to, 0755)) {
        return FL_FULL;
    }
    d = opendir(fl.from);
    if (!d) {
        return FL_FAILED;
    }
    while (!r && !(r = readdir_r(d, &e, &p) ? FL_FAILED : FL_OK) && p) {
        int from, to;

        if (!strcmp(e.d_name, ".") || !strcmp(e.d_name, "..")) {
            continue;
        }
        from = fl_add(fl.from, e.d_name);
        to = from < 0 ? -1 : fl_add(fl.to, e.d_name);
        r = to < 0 ? FL_LONG : fl_copy_tree();
        if (from >= 0) {
            fl.from[from] = 0;
        }
        if (to >= 0) {
            fl.to[to] = 0;
        }
    }
    closedir(d);
    return r;
}

/* fl.from to fl.to, both without a slash at the end. */
static int fl_paste(int move)
{
    size_t n = strlen(fl.from);
    struct stat st;
    int r;

    fl.files = 0;
    fl.kb = 0;
    if (!strncmp(fl.to, fl.from, n) && fl.to[n] == '/') {
        return FL_INSIDE;
    }
    if (!stat(fl.to, &st)) {
        return FL_THERE;
    }
    if (move) {
        return fl_rename(fl.from, fl.to) ? FL_FAILED : FL_OK;
    }
    r = fl_copy_tree();
    if (r) { /* nothing was there before, so all of it is from here */
        int (*step)(void) = fl.step;

        fl.step = NULL;
        fl_delete_tree(fl.to);
        fl.step = step;
    }
    return r;
}

/* fl.from */
static int fl_delete(void)
{
    fl.files = 0;
    fl.kb = 0;
    return fl_delete_tree(fl.from);
}

#endif

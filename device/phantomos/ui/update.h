/* Brings the system on the card up to date from PhantomLink's server, through its bridge.
 * "update.py --publish" puts the files there, for the server's www_root: an index with the
 * checksum, the length and the name of each file, and the files in pieces that the server
 * takes (it has a limit) and that need not be sent again after a lost connection.
 *
 * As with update.py nothing takes the place of a file before it is there completely and
 * its checksum is right, and the system comes last. ui.c has the pages.
 *
 * The system is nearly all of an update. The server may have patches, from the systems of
 * the builds before to the new one: patches.txt has the checksums of both systems, the
 * patch's checksum and its length in each line. If there is one for the system on the
 * card, only that comes, and patch.c makes the new system. If not, or if that fails, all
 * of it comes. */
#ifndef UPDATE_H
#define UPDATE_H

#include <sys/wait.h>

#include "model.h"
#include "sync.h"

#define UPDATE_INDEX   "/nglinux/index.txt"
#define UPDATE_PATCHES "/nglinux/patches.txt"
#define UPDATE_FIRST   "nglinux 1 " /* and what build it is */
#define UPDATE_PIECE   65536
#define UPDATE_NEW     "/card/ngboot/update.new"
#define UPDATE_FILES   64
#define UPDATE_NAME    80
#define UPDATE_TRIES   5

static struct
{
    char build[48];
    int n;     /* files that differ */
    int bytes; /* of them */
    int done;
    int system; /* the system is one of them: it needs a restart */
    unsigned int patch_crc;
    int patch;  /* its size, 0: there is none */
    int making; /* the size of the system that patch.c makes now, or 0 */
    struct
    {
        unsigned int crc;
        int size;
        char name[UPDATE_NAME]; /* on the card */
    } file[UPDATE_FILES + 1];
    unsigned char *b;
} update;

/* A number in a line, base 10 or 16, and the space after it. 0 if there is none. */
static int update_number(const char **p, unsigned int base, unsigned int *v)
{
    const char *s = *p;

    for (*v = 0;; s++) {
        int c = *s >= '0' && *s <= '9' ? *s - '0' : *s >= 'a' && *s <= 'f' ? *s - 'a' + 10
                                                                           : 99;

        if (c >= (int)base) {
            break;
        }
        *v = *v * base + (unsigned int)c;
    }
    if (s == *p || s - *p > 8 || *s != ' ') {
        return 0;
    }
    *p = s + 1;
    return 1;
}

/* Only what nglinux.zip has, wherever the index comes from */
/* What the user has made: no update has a say in that */
static int update_owned(const char *name)
{
    static const char *const own[] = { "notes/", "saves/", "games/", "arena/" };
    const char *p = name + 8;
    char start[8];
    unsigned int i, k;

    if (strncmp(name, "nglinux/", 8)) {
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
        if (!strncmp(name, folders[i], strlen(folders[i])) && !update_owned(name)) {
            return p[-1] != '/' && strlen(name) < UPDATE_NAME - 6;
        }
    }
    return 0;
}

/* One file from the server, into update.b: its length, or below 0 */
static int update_get(const char *path, const unsigned char **body, int (*step)(void))
{
    char head[160];
    PkAnswer a;
    int n;

    if (tunnel.fd < 0) {
        return TUNNEL_CUT;
    }
    snprintf(head, sizeof head, "GET %s HTTP/1.1\r\nHost: phantomlink\r\nConnection: close\r\n\r\n", path);
    n = tunnel_ask(TUNNEL_PAGES, (unsigned char *)head, (int)strlen(head), update.b, UPDATE_PIECE + 1024, step);
    if (n < 0) {
        return n;
    }
    if (!pk_answer(&a, update.b, n)) {
        return TUNNEL_CUT;
    }
    *body = a.body;
    return a.status == 200 ? a.n : 0;
}

/* The patch for the system on the card, whose number is i. Below 0: stopped, or no connection. */
static int update_patch(int i, int (*step)(void))
{
    const unsigned char *body;
    unsigned int is = 0, old, new, crc, size;
    int fd = open(SYSTEM_NAME, O_RDONLY), n;
    const char *p;
    char *next;

    if (fd < 0) {
        return 0;
    }
    while ((n = (int)read(fd, update.b, 16384)) > 0) {
        is = pk_crc_more(is, update.b, n);
        n = step ? tunnel_turn(step) : 0;
        if (n) {
            close(fd);
            return n;
        }
    }
    close(fd);
    n = update_get(UPDATE_PATCHES, &body, step);
    if (n <= 0) {
        return n;
    }
    memmove(update.b, body, (size_t)n);
    update.b[n] = 0;
    for (p = (char *)update.b; (next = strchr(p, '\n')); p = next + 1) {
        *next = ' ';
        if (!update_number(&p, 16, &old) || !update_number(&p, 16, &new) || !update_number(&p, 16, &crc) || !update_number(&p, 10, &size)) {
            return 0;
        }
        if (old == is && new == update.file[i].crc && size && (int)size < update.file[i].size) {
            update.patch_crc = crc;
            update.patch = (int)size;
            update.bytes += update.patch - update.file[i].size;
            return 0;
        }
    }
    return 0;
}

/* Is it on the card like this? The connection has to live meanwhile. Below 0: stopped. */
static int update_same(const char *path, int size, unsigned int crc, int (*step)(void))
{
    unsigned int is = 0;
    int fd = open(path, O_RDONLY), n = 0, k, r;

    if (fd < 0) {
        return 0;
    }
    if ((int)lseek(fd, 0, SEEK_END) != size) {
        close(fd);
        return 0;
    }
    lseek(fd, 0, SEEK_SET);
    while (n < size && (k = (int)read(fd, update.b, 16384)) > 0) {
        is = pk_crc_more(is, update.b, k);
        n += k;
        r = step ? tunnel_turn(step) : 0;
        if (r) {
            close(fd);
            return r;
        }
    }
    close(fd);
    return n == size && is == crc;
}

/* What is new. NULL, or what is wrong; an empty text when the user stopped it. The
 * connection stays. */
static const char *update_look(int (*step)(void))
{
    const unsigned char *body;
    static char index[UPDATE_FILES * (UPDATE_NAME + 20)];
    const char *p, *wrong;
    char *next;
    int n, r;

    update.n = update.bytes = update.done = update.system = update.patch = update.making = 0;
    wrong = sync_connect(step);
    if (wrong) {
        return wrong;
    }
    n = update_get(UPDATE_INDEX, &body, step);
    if (n < 0) {
        return n == TUNNEL_STOPPED ? "" : "The connection was lost.";
    }
    if (n < 10 || memcmp(body, UPDATE_FIRST, 10)) {
        return "This server has no updates. Its owner can put them there: see \"Updating\" in the README.";
    }
    if (n >= (int)sizeof index) {
        return "The server's list is too long.";
    }
    memcpy(index, body, (size_t)n);
    index[n] = 0;
    for (p = index; *p; p = next) {
        unsigned int crc, size;

        next = strchr(p, '\n');
        if (!next) {
            return "The server's list is damaged.";
        }
        *next++ = 0;
        if (p == index) {
            strlcpy(update.build, p + 10, sizeof update.build);
            continue;
        }
        if (!update_number(&p, 16, &crc) || !update_number(&p, 10, &size) || size > 1 << 24 || !update_allowed(p) || update.n == UPDATE_FILES) {
            return "The server's list is damaged.";
        }
        snprintf(update.file[update.n].name, UPDATE_NAME, "/card/%s", p);
        if (!strcmp(update.file[update.n].name, SYSTEM_OTHER)) {
            continue; /* the other model's, which would double all of it */
        }
        r = update_same(update.file[update.n].name, (int)size, crc, step);
        if (r < 0) {
            return r == TUNNEL_STOPPED ? "" : "The connection was lost.";
        }
        if (!r) {
            update.file[update.n].crc = crc;
            update.file[update.n].size = (int)size;
            update.bytes += (int)size;
            update.n++;
        }
    }
    for (r = 0; r < update.n && strcmp(update.file[r].name, SYSTEM_NAME); r++) {
    }
    if (r < update.n) { /* it comes last */
        update.file[UPDATE_FILES] = update.file[r];
        update.file[r] = update.file[update.n - 1];
        update.file[update.n - 1] = update.file[UPDATE_FILES];
        update.system = 1;
        r = update_patch(update.n - 1, step);
        if (r < 0) {
            return r == TUNNEL_STOPPED ? "" : "The connection was lost.";
        }
    }
    return NULL;
}

/* Something of the server's to UPDATE_NEW */
static const char *update_fetch(unsigned int crc, int size, int (*step)(void))
{
    const unsigned char *body;
    const char *wrong;
    char path[48];
    int at = 0, n, tries = 0, k, fd, ok;

    if (store_writable(1)) { /* a message that came in ended that */
        return "The memory card cannot be written to.";
    }
    mkdir("/card/ngboot", 0755);
    fd = open(UPDATE_NEW, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        return "The memory card cannot be written to.";
    }
    while (at < size) {
        k = size - at < UPDATE_PIECE ? size - at : UPDATE_PIECE;
        snprintf(path, sizeof path, "/nglinux/%x-%d", crc, at / UPDATE_PIECE);
        n = update_get(path, &body, step);
        if (n == k) {
            if (write(fd, body, (size_t)k) != k) {
                close(fd);
                return "The memory card is full.";
            }
            at += k;
            update.done += k;
            tries = 0;
            continue;
        }
        if (n >= 0) {
            close(fd);
            return "The server has another version now. Look again.";
        }
        tunnel_close();
        if (n == TUNNEL_STOPPED || ++tries > UPDATE_TRIES) {
            close(fd);
            return n == TUNNEL_STOPPED ? "" : "The connection was lost. What is complete stays: start again.";
        }
        wrong = sync_connect(step); /* if it fails, the next piece says so */
        if (wrong && !*wrong) {
            close(fd);
            return wrong;
        }
    }
    ok = !fsync(fd);
    close(fd);
    if (!ok || update_same(UPDATE_NEW, size, crc, NULL) != 1) {
        return "A file came damaged. Start again.";
    }
    return NULL;
}

/* The new system from the old one and the patch, by /bin/patch; 0 if it is there */
static int update_make(int (*step)(void))
{
    char *argv[] = { "/bin/patch", NULL }, *envp[] = { NULL };
    int pid, s, fd;

    store_writable(1);
    if (syscall(__NR_rename, UPDATE_NEW, SYSTEM_PATCH)) {
        return -1;
    }
    tunnel_close(); /* it would not live so long without an answer */
    pid = fork();
    if (!pid) {
        for (fd = 3; fd < 32; fd++) {
            close(fd);
        }
        execve(argv[0], argv, envp);
        exit(127);
    }
    update.making = update.file[update.n - 1].size;
    while (pid > 0 && waitpid(pid, &s, WNOHANG) != pid) {
        step(); /* there is no way back now, it is only a minute */
        poll(NULL, 0, 100);
    }
    update.making = 0;
    return pid < 0 || !WIFEXITED(s) || WEXITSTATUS(s);
}

static const char *update_file(int i, int (*step)(void))
{
    const char *wrong;
    char *p;
    int system = !strcmp(update.file[i].name, SYSTEM_NAME);

    if (system && update.patch) {
        wrong = update_fetch(update.patch_crc, update.patch, step);
        if (wrong || !update_make(step)) {
            return wrong;
        }
        update.bytes += update.file[i].size; /* then all of it */
        update.patch = 0;
        wrong = sync_connect(step);
        if (wrong) {
            return wrong;
        }
    }
    wrong = update_fetch(update.file[i].crc, update.file[i].size, step);
    if (wrong) {
        return wrong;
    }
    store_writable(1);
    strlcpy((char *)update.b, update.file[i].name, UPDATE_NAME); /* the folders that it is in */
    for (p = strchr((char *)update.b + 6, '/'); p; p = strchr(p + 1, '/')) {
        *p = 0;
        mkdir((char *)update.b, 0755);
        *p = '/';
    }
    if (system) { /* the one before stays, as update.py keeps it */
        syscall(__NR_rename, SYSTEM_NAME, SYSTEM_OLD);
    }
    if (syscall(__NR_rename, UPDATE_NEW, update.file[i].name)) {
        if (system) {
            syscall(__NR_rename, SYSTEM_OLD, SYSTEM_NAME);
        }
        return "The memory card cannot be written to.";
    }
    return NULL;
}

/* Gets what update_look() found; the same answers */
static const char *update_run(int (*step)(void))
{
    const char *wrong = NULL;
    int i;

    if (!store_mounted || store_broken) {
        return "The memory card cannot be written to.";
    }
    for (i = 0; i < update.n && !wrong; i++) {
        wrong = update_file(i, step);
    }
    if (wrong && !store_writable(1)) {
        unlink(UPDATE_NEW);
    }
    store_writable(0);
    return wrong;
}

#endif

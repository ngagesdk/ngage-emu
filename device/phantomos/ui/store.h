/* What outlasts a restart: messages.txt and contacts.txt in nglinux on the
 * memory card, text that a PC can read and change too. The card is mounted at
 * /card for reading only, and for writing just while a file is written, so
 * that the battery can be taken out at any other time. A file is written whole
 * under another name first and then takes the old one's place. */
#ifndef STORE_H
#define STORE_H

#include "fatcheck.h"
#include "ng.h"

#define STORE     "/card/nglinux/"
#define STORE_NEW STORE "new.tmp"

typedef struct Store
{
    int fd, n, at, bad;
    char b[2048];
} Store;

static int store_mounted;
static int store_broken; /* a file could not be read to its end: do not write a shorter one */

static int store_check;          /* what the check of the card said, if there was one */
static void (*store_wait)(void); /* says that the check takes some time */

static int store_sector(void *with, unsigned int sector, unsigned char *b, int write_it)
{
    static int n;
    int fd = *(int *)with;
    __kernel_loff_t at;

    if (++n == 200 && store_wait) { /* a card without the mark needs two */
        store_wait();
    }
    if (my_syscall5(__NR__llseek, fd, sector >> 23, sector << 9, &at, SEEK_SET) < 0) {
        return 1;
    }
    return (write_it ? write(fd, b, 512) : read(fd, b, 512)) != 512;
}

/* Before the card is mounted: corrects what a hang or an empty battery left. */
static void store_repair(const char *dev, int always)
{
    char b[80];
    int log, fd = open(dev, O_RDWR | O_EXCL); /* not if it is mounted */

    if (fd < 0) {
        return;
    }
    store_check = fat_check_as(store_sector, &fd, always);
    fsync(fd);
    close(fd);
    log = store_check ? open("/dev/kmsg", O_WRONLY) : -1;
    if (log >= 0) {
        snprintf(b, sizeof b, store_check > 0 ? "memory card: corrected (%d)\n" : "memory card: not checked, %d\n", store_check);
        write(log, b, strlen(b));
        close(log);
    }
}

static int store_is_mounted(void)
{
    struct stat card, root;

    return !stat("/card", &card) && !stat("/", &root) && card.st_dev != root.st_dev;
}

/* The card is found some time after the start, so this is to be tried again
 * for a while. 1 once it is there. Only the user interface checks and mounts it,
 * other programs (STORE_WAITS) wait for that. */
static int store_open(void)
{
    static unsigned int seen; /* the card, but no partition so far */
    const char *dev = "/dev/mmcblk0p1";

    /* Mounted, too, from before the user interface was started again */
    store_mounted = store_mounted || store_is_mounted();
#ifdef STORE_WAITS
    return store_mounted;
#endif
    if (store_mounted) {
        return 1;
    }
    mkdir("/card", 0755);
    if (access(dev, F_OK)) {
        /* Without a partition table, or Linux is still reading it. */
        dev = "/dev/mmcblk0";
        if (access(dev, F_OK)) {
            return 0;
        }
        seen = seen ? seen : ng_ms() | 1;
        if ((int)(ng_ms() - seen) < 1000) { /* can be a ms ahead */
            return 0;
        }
    }
    store_repair(dev, 0);
    store_mounted = !mount(dev, "/card", "vfat", MS_RDONLY | MS_NOATIME, NULL);
    return store_mounted;
}

/* Checks a card that is in use, and corrects it: 0, or -1 while a program has files of it
 * open. store_check has what was found. */
__attribute__((unused)) static int store_check_now(void)
{
    const char *dev = access("/dev/mmcblk0p1", F_OK) ? "/dev/mmcblk0" : "/dev/mmcblk0p1";

    if (syscall(__NR_umount2, "/card", 0)) {
        return -1;
    }
    store_mounted = 0;
    store_check = FAT_UNREADABLE;
    store_repair(dev, 1);
    store_mounted = !mount(dev, "/card", "vfat", MS_RDONLY | MS_NOATIME, NULL);
    return 0;
}

static int store_writable(int on)
{
    return mount("none", "/card", NULL, MS_REMOUNT | MS_NOATIME | (on ? 0 : MS_RDONLY), NULL);
}

/* Gives a file its place; 0 if that worked. A game or the Bluetooth link may have ended
 * the writing meanwhile. */
__attribute__((unused)) static int store_rename(const char *from, const char *to)
{
    if (!syscall(__NR_rename, from, to)) {
        return 0;
    }
    return errno != EROFS || store_writable(1) || syscall(__NR_rename, from, to);
}

/* 0, or -1 without the file. */
__attribute__((unused)) static int store_read(Store *s, const char *path)
{
    s->n = s->at = 0;
    s->fd = store_mounted ? open(path, O_RDONLY) : -1;
    store_broken |= store_mounted && s->fd < 0 && errno != ENOENT; /* it is there, so it must not be replaced */
    return s->fd < 0 ? -1 : 0;
}

/* The next line without its end, cut to max - 1 characters; 0 after the last
 * one, which closes the file. */
__attribute__((unused)) static int store_line(Store *s, char *line, int max)
{
    int n = 0, any = 0;

    for (;;) {
        char c;

        if (s->at == s->n) {
            s->at = 0;
            s->n = (int)read(s->fd, s->b, sizeof s->b);
            if (s->n <= 0) {
                store_broken |= s->n < 0;
                s->n = 0;
                if (!any) {
                    close(s->fd);
                    return 0;
                }
                break;
            }
        }
        c = s->b[s->at++];
        any = 1;
        if (c == '\n') {
            break;
        }
        if (c && c != '\r' && n < max - 1) {
            line[n++] = c;
        }
    }
    line[n] = 0;
    return 1;
}

/* Cuts a line at its next tab and returns what is before it. */
__attribute__((unused)) static char *store_field(char **line)
{
    char *s = *line, *tab = strchr(s, '\t');

    if (tab) {
        *tab = 0;
        *line = tab + 1;
    } else {
        *line = s + strlen(s);
    }
    return s;
}

/* Begins a new file; -1 if the card cannot be written. */
__attribute__((unused)) static int store_begin(Store *s)
{
    s->n = s->bad = 0;
    if (!store_mounted || store_broken || store_writable(1)) {
        return -1;
    }
    mkdir("/card/nglinux", 0755);
    s->fd = open(STORE_NEW, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (s->fd < 0 && errno == EROFS && !store_writable(1)) { /* somebody else ended it just then */
        s->fd = open(STORE_NEW, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    }
    if (s->fd < 0) {
        store_writable(0);
        return -1;
    }
    return 0;
}

static void store_flush(Store *s)
{
    s->bad |= write(s->fd, s->b, s->n) != s->n;
    s->n = 0;
}

static void store_char(Store *s, char c)
{
    if (s->n == (int)sizeof s->b) {
        store_flush(s);
    }
    s->b[s->n++] = c;
}

__attribute__((unused)) static void store_text(Store *s, const char *t)
{
    while (*t) {
        store_char(s, *t++);
    }
}

/* Puts the new file in the place of path; -1 if something went wrong, and
 * then the old one is still there. With keep, the old one gets that name. */
__attribute__((unused)) static int store_end(Store *s, const char *path, const char *keep)
{
    if (s->n) {
        store_flush(s);
    }
    s->bad |= fsync(s->fd) != 0;
    close(s->fd);
    if (s->bad) {
        unlink(STORE_NEW);
    } else {
        if (keep) {
            store_rename(path, keep);
        }
        s->bad = store_rename(STORE_NEW, path) != 0;
    }
    store_writable(0); /* writes what is left, too */
    return s->bad ? -1 : 0;
}

#endif

/* The clock: what the kernel found when it started (mach-ngage/uem.c), plus what
 * the owner of the phone changed since, which settings.txt keeps. Symbian's own
 * clock stays as it is. */
#ifndef CLOCK_H
#define CLOCK_H

#include "date.h"
#include "ng.h"

#define CLOCK_START "/sys/module/uem/parameters/start"

static unsigned int clock_change; /* seconds, modulo 2^32 */

/* Without what was changed; 0 if the UEM's clock was never set. */
static unsigned int clock_found(void)
{
    static unsigned int start;
    static int asked;
    struct timespec t;

    if (!asked) {
        char b[16];
        int fd = open(CLOCK_START, O_RDONLY), n = fd < 0 ? 0 : (int)read(fd, b, sizeof b - 1), i;

        for (i = 0; i < n && b[i] >= '0' && b[i] <= '9'; i++) {
            start = start * 10u + (unsigned int)(b[i] - '0');
        }
        if (fd >= 0) {
            close(fd);
        }
        asked = 1;
    }
    clock_gettime(CLOCK_MONOTONIC, &t);
    return start + (unsigned int)t.tv_sec;
}

/* 0 if nobody knows the time. */
static int clock_now(Date *d)
{
    unsigned int s = clock_found() + clock_change;

    *d = date_of(s);
    return s >= 86400u; /* earlier: the time since the start */
}

/* The date is known, too. */
static int clock_dated(const Date *d) { return d->year >= DATE_FIRST; }

/* Also for the files on the card and other programs. */
static void clock_set(unsigned int change)
{
    struct timespec t;

    clock_change = change;
    t.tv_sec = (time_t)(clock_found() + change);
    t.tv_nsec = 0;
    clock_settime(CLOCK_REALTIME, &t);
}

#endif

/* The clock: what the kernel found when it started (mach-ngage/uem.c), plus what
 * the owner of the phone changed since, which settings.txt keeps. Symbian's own
 * clock stays as it is. */
#ifndef CLOCK_H
#define CLOCK_H

#include "date.h"
#include "ng.h"
#include "zone.h"

#define CLOCK_START "/sys/module/uem/parameters/start"

static unsigned int clock_change; /* seconds, modulo 2^32 */
static int clock_zone = -1;       /* of zones[]; -1: nobody but the owner sets the clock */
static int clock_summer;          /* the clock is at summer time */
static unsigned int clock_utc;    /* what the server's clock is ahead of clock_found(), once it is known */
static int clock_told;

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

/* The server's time in the zone chosen: 1 if that moved the clock by more than a moment. */
static int clock_follow(void)
{
    unsigned int utc = clock_found() + clock_utc, change;
    int off;

    if (clock_zone < 0 || !clock_told) {
        return 0;
    }
    clock_summer = zone_summer(clock_zone, utc);
    change = clock_utc + (unsigned int)(zones[clock_zone].minutes * 60 + clock_summer * 3600);
    off = (int)(change - clock_change);
    if (off >= -2 && off <= 2) {
        return 0;
    }
    clock_set(change);
    return 1;
}

/* The server has said what time it is, in UTC. */
static int clock_hear(unsigned int utc)
{
    clock_utc = utc - clock_found();
    clock_told = 1;
    return clock_follow();
}

/* The owner has set the clock or chosen a zone: is that summer time? */
static void clock_guess(void)
{
    unsigned int s = clock_found() + clock_change;

    if (clock_zone >= 0) {
        s -= (unsigned int)(zones[clock_zone].minutes * 60);
        clock_summer = zone_summer(clock_zone, s - 3600u);
    }
}

/* Summer time begins or ends, also without a server: 1 if it did just now. */
static int clock_season(void)
{
    unsigned int s = clock_found() + clock_change;
    int summer;
    Date d;

    if (clock_zone < 0 || !clock_now(&d) || !clock_dated(&d)) {
        return 0;
    }
    summer = zone_summer(clock_zone, s - (unsigned int)(zones[clock_zone].minutes * 60 + clock_summer * 3600));
    if (summer == clock_summer) {
        return 0;
    }
    clock_set(clock_change + (unsigned int)((summer - clock_summer) * 3600));
    clock_summer = summer;
    return 1;
}

#endif

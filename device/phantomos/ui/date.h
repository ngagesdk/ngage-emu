/* Dates and seconds since 1970, without a time zone, and the page that types
 * them. No screen here, so tests/test_date.c can check it on a PC. */
#ifndef DATE_H
#define DATE_H

#include <string.h>

#define DATE_TEXT  17 /* "28.12.2026 15:20" and its end */
#define DATE_FIRST 2000
#define DATE_LAST  2037

typedef struct Date
{
    int year, month, day, hour, minute, second;
} Date;

static int date_leap(int y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); }

static int date_days(int year, int month)
{
    static const signed char days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

    return days[month - 1] + (month == 2 && date_leap(year));
}

static Date date_of(unsigned int s)
{
    Date d = { 1970, 1, 1, 0, 0, 0 };
    int days = (int)(s / 86400u);

    s %= 86400u;
    d.hour = (int)(s / 3600u);
    d.minute = (int)(s / 60u % 60u);
    d.second = (int)(s % 60u);
    while (days >= 365 + date_leap(d.year)) {
        days -= 365 + date_leap(d.year++);
    }
    while (days >= date_days(d.year, d.month)) {
        days -= date_days(d.year, d.month++);
    }
    d.day += days;
    return d;
}

static unsigned int date_seconds(const Date *d)
{
    int days = d->day - 1, i;

    for (i = 1970; i < d->year; i++) {
        days += 365 + date_leap(i);
    }
    for (i = 1; i < d->month; i++) {
        days += date_days(d->year, i);
    }
    return (unsigned int)days * 86400u + (unsigned int)(d->hour * 3600 + d->minute * 60 + d->second);
}

static void date_put(char *to, int n, int digits)
{
    while (digits--) {
        to[digits] = (char)('0' + n % 10);
        n /= 10;
    }
}

static void date_text(const Date *d, char *b)
{
    memcpy(b, "00.00.0000 00:00", DATE_TEXT);
    date_put(b, d->day, 2);
    date_put(b + 3, d->month, 2);
    date_put(b + 6, d->year, 4);
    date_put(b + 11, d->hour, 2);
    date_put(b + 14, d->minute, 2);
}

static int date_get(const char *b, int digits)
{
    int n = 0;

    while (digits--) {
        n = n * 10 + *b++ - '0';
    }
    return n;
}

/* A text as date_text() makes it; 0 if there is no such day or time. */
static int date_read(const char *b, Date *d)
{
    d->day = date_get(b, 2);
    d->month = date_get(b + 3, 2);
    d->year = date_get(b + 6, 4);
    d->hour = date_get(b + 11, 2);
    d->minute = date_get(b + 14, 2);
    d->second = 0;
    return d->year >= DATE_FIRST && d->year <= DATE_LAST && d->month >= 1 && d->month <= 12 && d->day >= 1 && d->day <= date_days(d->year, d->month) && d->hour < 24 && d->minute < 60;
}

/* The next digit's place from at on, by step, or at if there is none. */
static int date_step(int at, int step)
{
    int to = at + step;

    if (to == 2 || to == 5 || to == 10 || to == 13) {
        to += step;
    }
    return to < 0 || to > DATE_TEXT - 2 ? at : to;
}

#endif

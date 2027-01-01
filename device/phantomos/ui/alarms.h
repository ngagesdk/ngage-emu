/* The Clock app's part without a screen: alarms, timers, the calendar, and what of them
 * rings next. tests/test_alarms.c checks it on a PC.
 *
 * Two clocks: "now" is the phone's time of day in seconds since 1970, which its owner and
 * summer time can move. Timers go by "found", which only counts (clock.h: clock_found). */
#ifndef ALARMS_H
#define ALARMS_H

#include "date.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ALARMS     20
#define TIMERS     8
#define CITIES     12
#define EVENTS     300
#define EVENT_TEXT 80
#define SNOOZES    4
#define SNOOZE     600   /* seconds */
#define CLOCK_JUMP 10800 /* seconds: more than summer time moves the clock: what was due in between does not ring */

typedef struct Alarm
{
    unsigned char hour, minute, days, on; /* days: bit 0 is Monday; 0: once */
    unsigned int from;                    /* it has rung up to this time */
} Alarm;

typedef struct Timer
{
    unsigned int length, left, end; /* seconds; end: as of "found", 0 while it stands */
} Timer;

typedef struct Event
{
    unsigned int when;
    unsigned char rings, rung;
    char text[EVENT_TEXT + 1];
} Event;

static struct
{
    Alarm alarm[ALARMS];
    Timer timer[TIMERS];
    Event event[EVENTS]; /* by time */
    signed char city[CITIES];
    struct
    {
        unsigned int end; /* as of "found"; 0: none */
        char title[16], line[EVENT_TEXT + 1];
    } snooze[SNOOZES];
    int alarms, timers, cities, events;
    unsigned int last; /* when alarms_ring() looked */
    int begun;
} cl;

/* 0 is Monday */
static int alarm_weekday(unsigned int s) { return (int)((s / 86400u + 3) % 7); }

/* When it rings next after this time */
static unsigned int alarm_next(const Alarm *a, unsigned int after)
{
    unsigned int t = after - after % 86400u + a->hour * 3600u + a->minute * 60u;

    while (t <= after || (a->days && !(a->days >> alarm_weekday(t) & 1))) {
        t += 86400u;
    }
    return t;
}

/* "Mon Wed Fri" */
static void alarm_days(char *to, int days)
{
    static const char names[7][4] = { "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun" };
    int i, n = 0;

    if (!days || days == 127 || days == 31 || days == 96) {
        strcpy(to, !days ? "once" : days == 127 ? "every day"
                                : days == 31    ? "Mon to Fri"
                                                : "Sat and Sun");
        return;
    }
    for (i = 0; i < 7; i++) {
        if (days >> i & 1) {
            if (n) {
                to[n++] = ' ';
            }
            memcpy(to + n, names[i], 3);
            n += 3;
        }
    }
    to[n] = 0;
}

/* "1:02:03", "2:03"; no more than 99 hours */
static void alarm_length(char *to, unsigned int s)
{
    int n = 0;

    if (s >= 36000u) {
        to[n++] = (char)('0' + s / 36000u % 10);
    }
    if (s >= 3600u) {
        to[n++] = (char)('0' + s / 3600u % 10);
        to[n++] = ':';
    }
    if (s >= 600u) {
        to[n++] = (char)('0' + s / 600u % 6);
    }
    to[n++] = (char)('0' + s / 60u % 10);
    to[n++] = ':';
    date_put(to + n, (int)(s % 60u), 2);
    to[n + 2] = 0;
}

static unsigned int timer_left(const Timer *t, unsigned int found)
{
    return !t->end ? t->left : t->end > found ? t->end - found
                                              : 0;
}

/* Puts it in its place; 0 if there is no room. */
static Event *event_add(unsigned int when, int rings, const char *text)
{
    int i;

    if (cl.events == EVENTS) {
        return NULL;
    }
    for (i = cl.events++; i && cl.event[i - 1].when > when; i--) {
        cl.event[i] = cl.event[i - 1];
    }
    memset(&cl.event[i], 0, sizeof cl.event[i]);
    cl.event[i].when = when;
    cl.event[i].rings = (unsigned char)rings;
    cl.event[i].rung = when <= cl.last;
    strncpy(cl.event[i].text, text, EVENT_TEXT);
    return &cl.event[i];
}

static void event_remove(int i)
{
    cl.events--;
    memmove(cl.event + i, cl.event + i + 1, (size_t)(cl.events - i) * sizeof cl.event[0]);
}

/* The first one of this day or later, or cl.events */
static int event_first(unsigned int day)
{
    int i;

    for (i = 0; i < cl.events && cl.event[i].when < day; i++) {
    }
    return i;
}

/* Nothing from before this time rings. */
static void alarms_begin(unsigned int now)
{
    int i;

    for (i = 0; i < cl.alarms; i++) {
        cl.alarm[i].from = now;
    }
    for (i = 0; i < cl.events; i++) {
        cl.event[i].rung = cl.event[i].when <= now;
    }
    cl.last = now;
    cl.begun = 1;
}

/* One thing that is due, with a word for what it is and its text: 0 if there is none, 2 if
 * something has changed that the file keeps. Ask again for the next one. */
static int alarms_ring(unsigned int now, unsigned int found, char title[16], char line[EVENT_TEXT + 1])
{
    int i;

    if (!cl.begun || now > cl.last + CLOCK_JUMP || now + CLOCK_JUMP < cl.last) {
        alarms_begin(now);
    }
    cl.last = now;
    *line = 0;
    for (i = 0; i < SNOOZES; i++) {
        if (cl.snooze[i].end && found >= cl.snooze[i].end) {
            cl.snooze[i].end = 0;
            strcpy(title, cl.snooze[i].title);
            strcpy(line, cl.snooze[i].line);
            return 1;
        }
    }
    for (i = 0; i < cl.timers; i++) {
        Timer *t = &cl.timer[i];

        if (t->end && found >= t->end) {
            t->end = 0;
            t->left = t->length;
            strcpy(title, "Timer");
            alarm_length(line, t->length);
            strcpy(line + strlen(line), " is over");
            return 2;
        }
    }
    for (i = 0; i < cl.alarms; i++) {
        Alarm *a = &cl.alarm[i];

        if (a->on && a->from <= now && alarm_next(a, a->from) <= now) {
            a->from = now;
            a->on = a->days != 0;
            strcpy(title, "Alarm");
            return a->on ? 1 : 2;
        }
    }
    for (i = 0; i < cl.events; i++) {
        Event *e = &cl.event[i];

        if (e->when <= now && !e->rung) {
            e->rung = 1;
            if (e->rings) {
                strcpy(title, "Calendar");
                strcpy(line, e->text);
                return 1;
            }
        }
    }
    return 0;
}

static int alarm_sooner(int at, unsigned int s) { return s < (unsigned int)at ? (int)s : at; }

/* The seconds until something rings, an hour at most */
static int alarms_rest(unsigned int now, unsigned int found)
{
    int i, left = 3600;

    for (i = 0; i < SNOOZES; i++) {
        left = cl.snooze[i].end ? alarm_sooner(left, cl.snooze[i].end > found ? cl.snooze[i].end - found : 0) : left;
    }
    for (i = 0; i < cl.timers; i++) {
        left = cl.timer[i].end ? alarm_sooner(left, timer_left(&cl.timer[i], found)) : left;
    }
    for (i = 0; i < cl.alarms; i++) {
        left = cl.alarm[i].on ? alarm_sooner(left, alarm_next(&cl.alarm[i], now) - now) : left;
    }
    for (i = 0; i < cl.events; i++) {
        if (!cl.event[i].rung) {
            left = cl.event[i].rings ? alarm_sooner(left, cl.event[i].when > now ? cl.event[i].when - now : 0) : left;
        }
    }
    return left;
}

/* Again in ten minutes; 0 if there are too many already. */
static int alarm_snooze(unsigned int found, const char *title, const char *line)
{
    int i;

    for (i = 0; i < SNOOZES; i++) {
        if (!cl.snooze[i].end) {
            cl.snooze[i].end = found + SNOOZE;
            strcpy(cl.snooze[i].title, title);
            strcpy(cl.snooze[i].line, line);
            return 1;
        }
    }
    return 0;
}

/* --- the files: clock.txt and calendar.txt, a line for each, with tabs --- */

/* "07:00": the minutes of the day, or -1 */
static int alarm_time(const char *s)
{
    int i, t;

    for (i = 0; i < 5; i++) {
        if (i == 2 ? s[i] != ':' : s[i] < '0' || s[i] > '9') {
            return -1;
        }
    }
    t = date_get(s, 2) * 60 + date_get(s + 3, 2);
    return date_get(s, 2) < 24 && date_get(s + 3, 2) < 60 ? t : -1;
}

/* After the n-th tab, or an empty text */
static const char *alarm_field(const char *s, int n)
{
    while (*s && n) {
        n -= *s++ == '\t';
    }
    return s;
}

/* But for a city, whose name the caller looks up */
static void alarms_line(const char *s, unsigned int found)
{
    const char *one = alarm_field(s, 1);

    if (!strncmp(s, "alarm\t", 6) && alarm_time(one) >= 0 && cl.alarms < ALARMS) {
        Alarm *a = &cl.alarm[cl.alarms++];

        a->hour = (unsigned char)(alarm_time(one) / 60);
        a->minute = (unsigned char)(alarm_time(one) % 60);
        a->days = (unsigned char)(atoi(alarm_field(s, 2)) & 127);
        a->on = !strncmp(alarm_field(s, 3), "on", 2);
        a->from = cl.last;
    } else if (!strncmp(s, "timer\t", 6) && cl.timers < TIMERS && atoi(one) > 0 && atoi(one) < 360000) {
        Timer *t = &cl.timer[cl.timers++];

        t->length = (unsigned int)atoi(one);
        t->left = (unsigned int)atoi(alarm_field(s, 2));
        t->left = t->left > t->length ? t->length : t->left;
        t->end = (unsigned int)strtoul(alarm_field(s, 3), NULL, 10);
        if (t->end > found + t->length) { /* the phone had no battery: its clock began again */
            t->end = 0;
        }
    }
}

static void alarm_text(char *to, int size, const Alarm *a)
{
    char time[6] = "00:00";

    date_put(time, a->hour, 2);
    date_put(time + 3, a->minute, 2);
    snprintf(to, (size_t)size, "alarm\t%s\t%d\t%s\r\n", time, a->days, a->on ? "on" : "off");
}

static void timer_text(char *to, int size, const Timer *t)
{
    snprintf(to, (size_t)size, "timer\t%u\t%u\t%u\r\n", t->length, t->left, t->end);
}

static void event_line(const char *s)
{
    char when[DATE_TEXT];
    const char *one = alarm_field(s, 1), *text = alarm_field(s, 2);
    Date d;
    int i;

    for (i = 0; i < DATE_TEXT - 1 && s[i]; i++) {
        char want = "00.00.0000 00:00"[i];

        if (want == '0' ? s[i] < '0' || s[i] > '9' : s[i] != want) {
            return;
        }
        when[i] = s[i];
    }
    when[i] = 0;
    if (i == DATE_TEXT - 1 && *text && date_read(when, &d)) {
        event_add(date_seconds(&d), !strncmp(one, "rings", 5), text);
    }
}

/* Its text follows in the file's own letters. */
static void event_head(char *to, int size, const Event *e)
{
    char when[DATE_TEXT];
    Date d = date_of(e->when);

    date_text(&d, when);
    snprintf(to, (size_t)size, "%s\t%s\t", when, e->rings ? "rings" : "quiet");
}

#endif

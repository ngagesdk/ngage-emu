/* The last calls, in calls.txt on the memory card: a line for each with "in",
 * "out" or "missed", the time and the number, the latest one first. */
#ifndef CALLS_H
#define CALLS_H

#include "clock.h"
#include "contacts.h"

#define CALLS 50

typedef enum CallKind
{
    CALL_IN,
    CALL_OUT,
    CALL_MISSED
} CallKind;

typedef struct Call
{
    CallKind kind;
    char time[DATE_TEXT]; /* as date_text, or empty */
    char number[PH_DIGITS + 2];
} Call;

static struct
{
    int n, all; /* so many were ever put there: tells how far the others moved */
    Call c[CALLS];
} calls;

static const char *const call_kinds[] = { "in", "out", "missed" };

static void calls_load(void)
{
    static Store s;
    char line[80];

    if (store_read(&s, STORE "calls.txt")) {
        return;
    }
    while (store_line(&s, line, sizeof line)) {
        char *p = line, *kind = store_field(&p), *time = store_field(&p);
        Call *c = &calls.c[calls.n]; /* after those that came before the card was there */
        int k;

        for (k = 0; k < 3 && strcmp(kind, call_kinds[k]); k++) {
        }
        if (k == 3 || calls.n == CALLS || (*p && !is_number(p)) || (*time && strlen(time) != DATE_TEXT - 1)) {
            continue;
        }
        c->kind = (CallKind)k;
        strlcpy(c->time, time, sizeof c->time);
        strlcpy(c->number, p, sizeof c->number);
        calls.n++;
    }
}

static int calls_save(void)
{
    static Store s;
    int i;

    if (store_begin(&s)) {
        return -1;
    }
    for (i = 0; i < calls.n; i++) {
        store_text(&s, call_kinds[calls.c[i].kind]);
        store_char(&s, '\t');
        store_text(&s, calls.c[i].time);
        store_char(&s, '\t');
        store_text(&s, calls.c[i].number);
        store_text(&s, "\r\n");
    }
    return store_end(&s, STORE "calls.txt", NULL);
}

static void call_add(CallKind kind, const char *number)
{
    Date d;

    calls.n -= calls.n == CALLS;
    memmove(calls.c + 1, calls.c, (size_t)calls.n * sizeof calls.c[0]);
    calls.n++;
    calls.all++;
    calls.c[0].kind = kind;
    calls.c[0].time[0] = 0;
    if (clock_now(&d) && clock_dated(&d)) {
        date_text(&d, calls.c[0].time);
    }
    strlcpy(calls.c[0].number, number, sizeof calls.c[0].number);
    calls_save();
}

/* A line of the list, 26 characters: < in, > out, ! missed, who, and the time if
 * it was today, else the day. */
static void call_line(const Call *c, char *to, int max)
{
    const char *name = contact_name(c->number), *when = c->time;
    char today[DATE_TEXT] = "", at[6] = "";
    Date d;
    int n;

    if (clock_now(&d)) {
        date_text(&d, today);
    }
    if (*when) {
        strlcpy(at, strncmp(when, today, 10) ? when : when + 11, sizeof at);
    }
    snprintf(to, (size_t)max, "%c %s", "<>!"[c->kind], name ? name : c->number[0] ? c->number
                                                                                  : "No number");
    for (n = (int)strlen(to); n < 21; n++) {
        to[n] = ' ';
    }
    to[20] = ' ';
    to[21] = 0;
    strlcat(to, at, (size_t)max);
}

#endif

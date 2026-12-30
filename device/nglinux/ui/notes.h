/* Notes and lists of things to do: the text of one, as in its file. A list has a line for
 * each thing, "[ ] milk", or "[x] milk" once it is done; the first line of both is the
 * title. This has no screen and no files, for tests/test_notes.c; ui.c has those. */
#ifndef NOTES_H
#define NOTES_H

#include <string.h>

#define NOTE_MAX  4000
#define NOTE_ITEM 100 /* characters in one thing to do */

/* 1: to do, 2: done, 0: another line */
static int note_box(const char *line)
{
    return line[0] != '[' || !line[1] || line[2] != ']' || line[3] != ' ' ? 0 : line[1] == ' '                 ? 1
                                                                            : line[1] == 'x' || line[1] == 'X' ? 2
                                                                                                               : 0;
}

static char *note_next(char *line)
{
    while (*line && *line != '\n') {
        line++;
    }
    return *line ? line + 1 : line;
}

/* The line of the i-th thing, or NULL */
static char *note_item(char *s, int i)
{
    for (; *s; s = note_next(s)) {
        if (note_box(s) && !i--) {
            return s;
        }
    }
    return NULL;
}

/* How many there are; done: how many of them are */
static int note_count(char *s, int *done)
{
    int n = 0;

    for (*done = 0; *s; s = note_next(s)) {
        n += note_box(s) != 0;
        *done += note_box(s) == 2;
    }
    return n;
}

/* A line without its end and its box */
static void note_line(char *to, int max, const char *line)
{
    int n = 0;

    for (line += note_box(line) ? 4 : 0; *line && *line != '\n' && n < max - 1; line++) {
        to[n++] = *line;
    }
    to[n] = 0;
}

static void note_toggle(char *line) { line[1] = note_box(line) == 1 ? 'x' : ' '; }

static void note_remove(char *line)
{
    char *next = note_next(line);

    memmove(line, next, strlen(next) + 1);
}

static void note_remove_done(char *s)
{
    while (*s) {
        if (note_box(s) == 2) {
            note_remove(s);
        } else {
            s = note_next(s);
        }
    }
}

/* Puts text (no new lines) before at, as a line. 0 if there is no room. */
static int note_insert(char *s, char *at, const char *text)
{
    int n = (int)strlen(text), all = (int)strlen(s), end = at > s && at[-1] != '\n';

    if (all + n + end + 1 > NOTE_MAX) {
        return 0;
    }
    memmove(at + n + end + 1, at, strlen(at) + 1);
    if (end) { /* the last line had none */
        *at++ = '\n';
    }
    memcpy(at, text, (size_t)n);
    at[n] = '\n';
    return 1;
}

/* One more thing to do, at the end. 0 if there is no room. */
static int note_add(char *s, const char *what)
{
    char line[NOTE_ITEM + 5] = "[ ] ";

    if (strlen(what) > NOTE_ITEM) {
        return 0;
    }
    strcpy(line + 4, what);
    return note_insert(s, s + strlen(s), line);
}

/* A box before each line but the title, or before that if there is no other. 0, and nothing
 * changed, if a line is too long for that or there is no room. */
static int note_to_list(char *s)
{
    char *line, *first = *note_next(s) ? note_next(s) : s;
    int more = 0;

    for (line = first; *line; line = note_next(line)) {
        int n = 0;

        while (line[n] && line[n] != '\n') {
            n++;
        }
        if (n > NOTE_ITEM) {
            return 0;
        }
        more += *line != '\n' && !note_box(line) ? 4 : 0;
    }
    if ((int)strlen(s) + more > NOTE_MAX) {
        return 0;
    }
    for (line = first; *line; line = note_next(line)) {
        if (*line != '\n' && !note_box(line)) {
            memmove(line + 4, line, strlen(line) + 1);
            memcpy(line, "[ ] ", 4);
        }
    }
    return more > 0;
}

/* Another text for a line, whose box stays. 0 if there is no room. */
static int note_change(char *s, char *line, const char *what)
{
    int from = note_box(line) ? 4 : 0, old = 0, n = (int)strlen(what);

    while (line[from + old] && line[from + old] != '\n') {
        old++;
    }
    if ((int)strlen(s) - old + n > NOTE_MAX) {
        return 0;
    }
    memmove(line + from + n, line + from + old, strlen(line + from + old) + 1);
    memcpy(line + from, what, (size_t)n);
    return 1;
}

/* The i-th thing changes places with the one before it, or after it if by is 1. Returns
 * where it is then. */
static int note_move(char *s, int i, int by)
{
    char a[NOTE_ITEM + 5], b[NOTE_ITEM + 5], *first = note_item(s, by > 0 ? i : i - 1), *second;
    int n, k;

    if (i + by < 0 || !first || !(second = note_item(first, 1))) {
        return i;
    }
    n = (int)(note_next(first) - first);
    k = (int)(note_next(second) - second);
    if (n >= (int)sizeof a || k >= (int)sizeof b || first + n != second) {
        return i; /* other text is between them, or too much for here */
    }
    memcpy(a, first, (size_t)n);
    memcpy(b, second, (size_t)k);
    if (b[k - 1] != '\n') { /* the file's last line */
        b[k++] = '\n';
        n--;
    }
    memcpy(first, b, (size_t)k);
    memcpy(first + k, a, (size_t)n);
    return i + by;
}

#endif

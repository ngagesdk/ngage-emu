/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The Game Boy's link cable, to the gnuboy of somebody in Arena. A byte goes to the other
 * one and its answer comes back before the transfer is over: the game that has the clock
 * stands still for that long, the other one runs on.
 */
#define _GNU_SOURCE
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "defs.h"

#include "cable.h"
#include "cpu.h"
#include "hw.h"
#include "loader.h"
#include "mem.h"
#include "regs.h"

#define BYTE  2048        /* cycles of gnuboy's for 8 bits at 8192 Hz; 35112 are a picture */
#define FAST  64          /* the Game Boy Color's */
#define EVERY 912         /* how often it looks for what has come */
#define HELD  (3 * 35112) /* so long a byte waits for a game that is not ready yet */

static int linked, number;
static int sends, left;                  /* a byte of this one's is on its way; cycles until it is due */
static int answered, answer;             /* -1: no cable any more */
static int held, held_number, held_byte; /* cycles that the other one's byte still waits */
static int since;
static char other[40], other_name[40];

static int can(void)
{
    static int known = -1;
    struct pollfd p = { CABLE_IN, POLLIN, 0 };

    if (known < 0) {
        known = poll(&p, 1, 0) >= 0 && !(p.revents & POLLNVAL);
    }
    return known;
}

/* The next record, after up to ms */
static int hear(CableNote *c, int ms)
{
    struct pollfd p = { CABLE_IN, POLLIN, 0 };

    return can() && poll(&p, 1, ms) > 0 && read(CABLE_IN, c, sizeof *c) == (ssize_t)sizeof *c;
}

static void tell(int what, const char *name, const char *text, int n, int value)
{
    CableNote c;

    if (!can()) {
        return;
    }
    memset(&c, 0, sizeof c);
    c.what = (char)what;
    c.number = (unsigned char)n;
    c.byte = (unsigned char)value;
    snprintf(c.name, sizeof c.name, "%s", name);
    snprintf(c.text, sizeof c.text, "%s", text);
    if (write(CABLE_OUT, &c, sizeof c) != (ssize_t)sizeof c) {
        linked = 0;
    }
}

int cable_linked(void)
{
    return linked;
}

const char *cable_name(void)
{
    return !can() ? NULL : linked ? other
                                  : "";
}

static void plug(const CableNote *c)
{
    linked = 1;
    number = sends = held = since = 0;
    snprintf(other, sizeof other, "%s", c->shown);
    snprintf(other_name, sizeof other_name, "%s", c->name);
}

/* The transfer is over, on this side */
static void done(int value)
{
    R_SB = (byte)value;
    R_SC &= 0x7f;
    hw_interrupt(IF_SERIAL, IF_SERIAL);
    hw_interrupt(0, IF_SERIAL);
}

static void swap(void)
{
    int mine = R_SB;

    held = 0;
    done(held_byte);
    tell('a', "", "", held_number, mine);
}

void cable_control(int value)
{
    R_SC = (byte)value;
    if ((value & 0x81) != 0x81) {
        return;
    }
    if (!linked) { /* nobody is there */
        done(0xff);
        R_SC = (byte)value; /* gnuboy has always left the bit for the next look at it */
        return;
    }
    if (!sends) {
        sends = 1;
        answered = 0;
        number = (number + 1) & 255;
        tell('b', "", "", number, R_SB);
    }
    left = hw.cgb && value & 2 ? FAST : BYTE;
}

static void take(const CableNote *c)
{
    if (c->what == 'e') {
        const char *line[2] = { c->text, "" };

        if (linked) {
            linked = held = 0;
            answered = 1;
            answer = -1;
            cable_page("Link cable", line, 1, -1, "", "Back", -1);
            cable_page(NULL, NULL, 0, 0, NULL, NULL, 0);
        }
    } else if (c->what == 'a' && sends && c->number == number) {
        answered = 1;
        answer = c->byte;
    } else if (c->what == 'b' && linked) {
        if (sends) { /* both have the clock: neither hears the other */
            tell('a', "", "", c->number, 0xff);
            return;
        }
        held = HELD;
        held_number = c->number;
        held_byte = c->byte;
    }
}

/* Stands still until the answer is there */
static void wait_for_it(void)
{
    CableNote c;
    char line[60];
    const char *lines[1] = { line };
    int ms = 0, shown = 0;

    while (linked && !answered) {
        if (hear(&c, 50)) {
            take(&c);
            continue;
        }
        ms += 50;
        if (ms >= 3000 && !shown) {
            snprintf(line, sizeof line, "Waiting for %.28s", other);
            cable_page("Link cable", lines, 1, -1, "", "Pull it out", 0);
            shown = 1;
        }
        if (cable_key(0) == 2 && shown) {
            tell('x', "", "", 0, 0);
            linked = 0;
        }
    }
    if (shown) {
        cable_page(NULL, NULL, 0, 0, NULL, NULL, 0);
    }
}

void cable_run(int cycles)
{
    CableNote c;

    since += cycles;
    if (since >= EVERY) {
        since = 0;
        while (linked && hear(&c, 0)) {
            take(&c);
        }
    }
    if (sends) {
        left -= cycles;
        if (left <= 0) {
            wait_for_it();
            sends = 0;
            done(answered && answer >= 0 ? answer : 0xff);
        }
    } else if (held) {
        if ((R_SC & 0x81) == 0x80) {
            swap();
        } else {
            held -= cycles;
            if (held <= 0) { /* the game does not listen */
                held = 0;
                tell('a', "", "", held_number, 0xff);
            }
        }
    }
}

void cable_wait(int us)
{
    struct pollfd p = { CABLE_IN, POLLIN, 0 };
    struct timespec t = { 0, us * 1000 };
    CableNote c;

    if (us > 0 && ppoll(&p, 1, &t, NULL) > 0 && hear(&c, 0)) {
        take(&c);
        if (held && (R_SC & 0x81) == 0x80) {
            swap();
        }
    }
}

/* An invitation while the game runs */
void cable_look(void)
{
    CableNote c;
    char line[2][48];
    const char *lines[2] = { line[0], line[1] };

    if (linked || !hear(&c, 0) || c.what != '?') {
        return;
    }
    snprintf(line[0], sizeof line[0], "%.26s", c.shown);
    snprintf(line[1], sizeof line[1], "plays %.20s", c.text);
    if (cable_page("Plug the cable in?", lines, 2, -1, "Yes", "No", -1) == 1) {
        snprintf(other, sizeof other, "%s", c.shown);
        tell('i', c.name, rom.name, 0, 0);
        while (hear(&c, 5000) && c.what != 'c' && c.what != 'e') {
        }
        if (c.what == 'c') {
            plug(&c);
        } else {
            snprintf(line[0], sizeof line[0], "%.40s", c.what == 'e' && c.text[0] ? c.text : "They are gone.");
            cable_page("Link cable", lines, 1, -1, "", "Back", -1);
        }
    } else {
        tell('n', c.name, "", 0, 0);
    }
    cable_page(NULL, NULL, 0, 0, NULL, NULL, 0);
}

/* Asks somebody, and waits for the answer: 1 if the cable is in */
static int invite(const CableNote *to)
{
    CableNote c;
    char line[48];
    const char *lines[1] = { line };

    tell('i', to->name, rom.name, 0, 0);
    snprintf(line, sizeof line, "Waiting for %.16s", to->shown);
    cable_page("Link cable", lines, 1, -1, "", "Cancel", 0);
    for (;;) {
        if (hear(&c, 50)) {
            if (c.what == 'c') {
                plug(&c);
                return 1;
            }
            if (c.what == 'e' && c.text[0]) {
                snprintf(line, sizeof line, "%.40s", c.text);
                cable_page("Link cable", lines, 1, -1, "", "Back", -1);
                return 0;
            }
        }
        if (cable_key(0) == 2) {
            tell('x', "", "", 0, 0);
            return 0;
        }
    }
}

#define USERS 200

void cable_menu(void)
{
    static CableNote user[USERS];
    static char text[USERS][48];
    static const char *lines[USERS];
    CableNote c;
    char why[48];
    int n, at = 0, key;

    if (linked) {
        tell('x', "", "", 0, 0);
        linked = held = 0;
        if (sends) {
            answered = 1;
            answer = -1;
        }
        return;
    }
    for (;;) {
        while (hear(&c, 0)) {
        }
        tell('l', "", "", 0, 0);
        n = 0;
        strcpy(why, "The phone does not answer.");
        while (hear(&c, 2000)) {
            if (c.what == '.') {
                snprintf(why, sizeof why, "%s", c.text);
                break;
            }
            if (c.what == 'u' && n < USERS) {
                user[n] = c;
                snprintf(text[n], sizeof text[n], c.text[0] ? "%.16s asks you" : "%.26s", c.shown);
                lines[n] = text[n];
                n++;
            }
        }
        if (!n) {
            lines[0] = why;
            cable_page("Link cable", lines, 1, -1, "", "Back", -1);
            return;
        }
        at = at < n ? at : n - 1;
        key = cable_page("Link cable: with whom?", lines, n, at, "Select", "Back", 3000);
        if (key == 2) {
            return;
        }
        if (key == 1 && invite(&user[at])) {
            return;
        }
        at = key == 3 ? (at + n - 1) % n : key == 4 ? (at + 1) % n
                                                    : at;
    }
}

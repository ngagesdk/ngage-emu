/* The link cable of GNUBoy: this phone's end of it. What goes through it are short messages
 * to the other one in Arena, "Cable #session x ...", which are not shown or kept:
 *   i GAME    would you like to?      y         yes, it is in
 *   n         no, or it is out again; n busy: somebody else has it
 *   b N BYTE  from the Game Boy that has the clock, and a N BYTE the other one's answer
 * gnuboy/cable.h has the records for the program. */
#ifndef UI_CABLE_H
#define UI_CABLE_H

#define CABLE_NOTE_ONLY
#include "../gnuboy/cable.h"
#include "arena.h"

#define CABLE_ID   5      /* of its requests; those of messages begin at 10 */
#define CABLE_LAST 600000 /* ms that an invitation is good for */

static struct
{
    int in, out, keep; /* pipes; keep is the other end of out, so that a write cannot end the menu */
    int linked, calls; /* or an invitation is on its way */
    int id;
    char who[ARENA_NAME + 1];
    CableNote note; /* from gnuboy, not sent yet */
    int waits;
    int from_id; /* an invitation from somebody, or 0 */
    char from[ARENA_NAME + 1], game[44];
    unsigned int since;
    int owed; /* a session whose end this one has to be told when Arena is back */
    char owed_to[ARENA_NAME + 1];
    int news; /* the invitation has to be shown */
} cable = { .in = -1, .out = -1, .keep = -1 };

static void cable_tell(int what, const char *name, const char *text, int number, int byte)
{
    CableNote c;

    if (cable.out < 0) {
        return;
    }
    memset(&c, 0, sizeof c);
    c.what = (char)what;
    c.number = (unsigned char)number;
    c.byte = (unsigned char)byte;
    strlcpy(c.name, name, sizeof c.name);
    strlcpy(c.shown, name, sizeof c.shown);
    text_from_utf8(c.shown);
    strlcpy(c.text, text, sizeof c.text);
    write(cable.out, &c, sizeof c);
}

/* To the other one: 0 if it does not fit now */
static int cable_send(const char *who, int id, const char *rest)
{
    char b[6 * ARENA_NAME + 400], t[80];

    snprintf(t, sizeof t, "Cable #%d %s", id, rest);
    snprintf(b, sizeof b, "<iq type='set' id='%d' to='", CABLE_ID);
    arena_put(b, sizeof b, who);
    strlcat(b, "@ngage-auth'><message xmlns='phantomlink:message'><body>", sizeof b);
    arena_put(b, sizeof b, t);
    strlcat(b, "</body></message></iq>", sizeof b);
    return arena_send(b);
}

/* why: for the player here; NULL if it was them */
static void cable_out(const char *why)
{
    if (!cable.linked && !cable.calls) {
        return;
    }
    if (arena.state != ARENA_ONLINE || !cable_send(cable.who, cable.id, "n")) {
        cable.owed = cable.id;
        strcpy(cable.owed_to, cable.who);
    }
    cable.linked = cable.calls = cable.waits = 0;
    if (why) {
        cable_tell('e', cable.who, why, 0, 0);
    }
}

static void cable_in(const char *who, int id)
{
    cable.linked = 1;
    cable.calls = cable.from_id = cable.news = 0;
    cable.id = id;
    strlcpy(cable.who, who, sizeof cable.who);
    cable_tell('c', who, "", 0, 0);
}

/* Is it one of the cable's messages? */
static int cable_heard(const char *who, const char *t)
{
    int id, mine, number, byte;
    char what;

    if (strncmp(t, "Cable #", 7)) {
        return 0;
    }
    t += 7;
    id = atoi(t);
    while (*t >= '0' && *t <= '9') {
        t++;
    }
    if (*t != ' ' || !t[1] || (t[2] && t[2] != ' ') || id <= 0) {
        return 0;
    }
    what = t[1];
    t += t[2] ? 3 : 2;
    mine = !arena_compare(who, cable.who) && id == cable.id;
    if (what == 'i') {
        if (arena.stamp) { /* it waited at the server: too old */
            return 1;
        }
        if (cable.calls && !arena_compare(who, cable.who)) { /* both at once: the lower number counts */
            if (id < cable.id && cable_send(who, id, "y")) {
                cable_in(who, id);
            }
            return 1;
        }
        if (cable.linked || cable.calls) {
            cable_send(who, id, "n busy");
            return 1;
        }
        cable.from_id = id;
        cable.since = ng_ms();
        strlcpy(cable.from, who, sizeof cable.from);
        strlcpy(cable.game, t, sizeof cable.game);
        cable.news = cable.out < 0;
        arena.version += cable.news;
        cable_tell('?', who, cable.game, 0, 0);
    } else if (what == 'y' && mine && cable.calls) {
        cable_in(who, id);
    } else if (what == 'n') {
        if (mine && (cable.linked || cable.calls)) {
            cable_tell('e', who, cable.linked ? "The cable is out." : *t ? "They are busy."
                                                                         : "They declined.",
                       0, 0);
            cable.linked = cable.calls = cable.waits = 0;
        } else if (id == cable.from_id && !arena_compare(who, cable.from)) {
            cable.from_id = cable.news = 0;
            cable_tell('e', who, "", 0, 0);
        }
    } else if ((what == 'b' || what == 'a') && mine && cable.linked) {
        number = atoi(t);
        t = strchr(t, ' ');
        byte = t ? atoi(t + 1) : -1;
        if (number >= 0 && number < 256 && byte >= 0 && byte < 256) {
            cable_tell(what, "", "", number, byte);
        }
    }
    return 1;
}

/* The server's answer to one of them */
static void cable_receipt(const char *state)
{
    if (strcmp(state, "delivered") && (cable.linked || cable.calls)) {
        cable_out("They went offline.");
    }
}

static void cable_list(void)
{
    const char *why = arena.state != ARENA_ONLINE ? "You are not online in Arena." : "Nobody else is online.";
    int i, n = 0;

    for (i = 0; arena.state == ARENA_ONLINE && i < arena.n && n < 200; i++) {
        const Member *m = &arena.member[arena.order[i]];

        if (m->online && arena_compare(m->name, arena.name)) {
            cable_tell('u', m->name, cable.from_id && !arena_compare(m->name, cable.from) ? cable.game : "", 0, 0);
            n++;
        }
    }
    cable_tell('.', "", n ? "" : why, 0, 0);
}

/* 0 if that has to wait, as Arena's connection takes no more now */
static int cable_does(const CableNote *c)
{
    char t[64];

    if (c->what == 'l') {
        cable_list();
    } else if (c->what == 'i') {
        cable_out(NULL);
        if (arena.state != ARENA_ONLINE || !arena_is_online(c->name)) {
            cable_tell('e', c->name, "They went offline.", 0, 0);
        } else if (cable.from_id && !arena_compare(c->name, cable.from)) {
            if (!cable_send(c->name, cable.from_id, "y")) {
                return 0;
            }
            cable_in(c->name, cable.from_id);
        } else {
            cable.id = (int)(tunnel_random() % 999999u) + 1;
            snprintf(t, sizeof t, "i %s", c->text);
            if (!cable_send(c->name, cable.id, t)) {
                return 0;
            }
            strlcpy(cable.who, c->name, sizeof cable.who);
            cable.calls = 1;
        }
    } else if (c->what == 'n') {
        if (cable.from_id) {
            cable_send(cable.from, cable.from_id, "n");
            cable.from_id = cable.news = 0;
        }
    } else if (c->what == 'x') {
        cable_out(NULL);
    } else if ((c->what == 'b' || c->what == 'a') && cable.linked) {
        snprintf(t, sizeof t, "%c %d %d", c->what, c->number, c->byte);
        return cable_send(cable.who, cable.id, t);
    }
    return 1;
}

static void cable_close(void)
{
    cable_out(NULL);
    if (cable.in >= 0) {
        close(cable.in);
        close(cable.out);
        close(cable.keep);
    }
    cable.in = cable.out = cable.keep = -1;
    cable.waits = 0;
}

/* Two pipes for a gnuboy that is about to start; there[] is its side. 0: it gets none. */
static int cable_open(int *there)
{
    int a[2], b[2];

    if (cable.in >= 0 || pipe2(a, O_NONBLOCK)) {
        return 0; /* another one has it */
    }
    if (pipe2(b, O_NONBLOCK)) {
        close(a[0]);
        close(a[1]);
        return 0;
    }
    there[0] = a[0];
    there[1] = b[1];
    cable.out = a[1];
    cable.keep = a[0];
    cable.in = b[0];
    cable.waits = 0;
    return 1;
}

/* What there is to do for it, without waiting */
static void cable_work(void)
{
    int n;

    if (cable.owed && arena.state == ARENA_ONLINE && (!arena_is_online(cable.owed_to) || cable_send(cable.owed_to, cable.owed, "n"))) {
        cable.owed = !arena.listed && !arena_is_online(cable.owed_to) ? cable.owed : 0;
    }

    if (cable.from_id && (arena.state != ARENA_ONLINE || !arena_is_online(cable.from) || ng_ms() - cable.since > CABLE_LAST)) {
        cable.from_id = cable.news = 0;
        cable_tell('e', cable.from, "", 0, 0);
    }
    if (cable.linked || cable.calls) {
        if (arena.state != ARENA_ONLINE) {
            cable_out("The connection was lost.");
        } else if (!arena_is_online(cable.who)) {
            cable_out("They went offline.");
        }
    }
    while (cable.in >= 0) {
        if (!cable.waits) {
            n = (int)read(cable.in, &cable.note, sizeof cable.note);
            if (!n) { /* gnuboy has ended */
                cable_close();
                return;
            }
            if (n != sizeof cable.note) {
                return;
            }
            cable.note.name[ARENA_NAME] = cable.note.text[sizeof cable.note.text - 1] = 0;
        }
        cable.waits = !cable_does(&cable.note);
        if (cable.waits) {
            return;
        }
    }
}

#endif

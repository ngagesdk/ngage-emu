/* The user interface: a launcher in the place of Symbian's menu. It has the
 * things every phone needs (files, tasks, log, power) and starts whatever
 * program is in /apps. The End key ends a running program. Where ENOS runs
 * too it is also the telephone: the Send key and the digits dial, and a call
 * comes in over whatever is on the screen. */
#include "alarms.h"
#include "apps.h"
#include "arena.h"
#include "cable.h"
#include "calc.h"
#include "calls.h"
#include "contacts.h"
#include "files.h"
#include "image.h"
#include "keyboard.h"
#include "link.h"
#include "model.h"
#include "music.h"
#include "nga.h"
#include "ngversion.h"
#include "notes.h"
#include "pad.h"
#include "phone.h"
#include "ring.h"
#include "saves.h"
#include "share.h"
#include "shot.h"
#include "sis.h"
#include "sync.h"
#include "term.h"
#include "update.h"
#include "vcard.h"
#include <ctype.h>
#include <linux/reboot.h>
#include <sys/utsname.h>

#ifndef POSIX_FADV_DONTNEED
#define POSIX_FADV_DONTNEED 4
#endif
#ifndef EVIOCGRAB
#define EVIOCGRAB _IOW('E', 0x90, int) /* linux/input.h */
#endif

#define TOP    16 /* status bar */
#define BOTTOM 16 /* softkeys */
#define AREA   (NG_H_PX - TOP - BOTTOM)
#define ROW    14 /* list */
#define ROWS   (AREA / ROW)
#define LINE   10 /* text */
#define LINES  (AREA / LINE)
#define CHARS  (NG_W / 6)

#define ITEMS    1000 /* what a list does not use takes no memory */
#define NAME     40
#define GAME     200 /* of a game's folder */
#define TEXT_MAX 32768

/* --- small helpers --- */

static int read_file(const char *path, char *b, int max)
{
    int fd = open(path, O_RDONLY), n = 0, k;

    if (fd < 0) {
        b[0] = 0;
        return -1;
    }
    while (n < max - 1 && (k = read(fd, b + n, max - 1 - n)) > 0) {
        n += k;
    }
    close(fd);
    b[n] = 0;
    return n;
}

/* The number after a name in /proc/meminfo, in KB. */
static int meminfo(const char *b, const char *name)
{
    const char *p = strstr(b, name);

    if (!p) {
        return 0;
    }
    for (p += strlen(name); *p == ' ' || *p == ':'; p++) {
    }
    return atoi(p);
}

static void uptime(char *b, int max)
{
    char t[32];
    unsigned int s;

    read_file("/proc/uptime", t, sizeof t);
    s = (unsigned int)atoi(t);
    snprintf(b, max, "%u:%u%u:%u%u", s / 3600, s / 600 % 6, s / 60 % 10, s / 10 % 6, s % 10);
}

/* --- what is kept on the memory card --- */

static void frame(const char *title, const char *left, const char *right);
static void message(const char *title, const char *s);

static void card_wait(void)
{
    frame("Memory card", "", "");
    ng_text(&ng_small, 8, 24, NG_W, NG_TEXT, "PhantomOS was not shut down.");
    ng_text(&ng_small, 8, 38, NG_W, NG_TEXT, "Checking the card...");
    ng_show();
}

/* The Arena app's connection, with the account and the messages on the card */
static void arena_begin(void)
{
    char name[3 * SYNC_NAME + 1];

    text_to_utf8(name, sync_.name);
    if (arena_compare(name, arena.name)) {
        arena_account(name);
    }
    arena_start(0);
}

/* Looks for the card, some times after the start, and reads what is on it. */
static int card_tries = 20; /* that are left */

static void card_look(void)
{
    int came = sms.n, added = contacts.n; /* before the card was there */

    if (!card_tries) {
        return;
    }
    card_tries--;
    store_wait = card_wait;
    if (store_open()) {
        card_tries = 0;
        if (store_check == FAT_BROKEN) {
            message("Memory card", "The card has errors. Check it on a PC.");
        }
        set_load();
        contacts_load();
        calls_load();
        sms_load();
        if (came) {
            sms_save();
        }
        if (added) {
            contacts_save();
        }
        sync_account_load();
        if (sync_.name[0] && !access(ARENA_DIR "online", F_OK)) {
            arena_begin();
        }
    }
}

/* --- keys, and calls that come in while waiting for one --- */

#define UI_REDRAW (-1) /* no key, but something on the screen may be different */

static void take_call(void);
static void not_kept(void);
static int calling; /* the call's own screen is up */
static void tasks(void);
static void power(void);
static int no_tasks; /* they are on the screen, or the keys are locked */
static int no_power;
static int leaving; /* to the menu: so many pages may go back by themselves yet */
static int ringing; /* an alarm is on the screen */
static int busy;    /* a long job shows how far it is: nothing else gets the screen */
static int program; /* the one that runs in front */

/* Programs that have been started. All but the one in front stand still, until
 * they are chosen in the list that the menu key opens. */
typedef struct Program
{
    int pid;                         /* 0: free */
    char name[NAME];                 /* for the list */
    char what[GAME + 2 * NAME + 50]; /* its file */
    unsigned short *picture;         /* what it had on the screen */
} Program;

static Program programs[8];
static Program *chosen;     /* the one to go to */
#define MENU (programs + 8) /* none, but the menu */

static int follow(Program *p);

#define CARD_APPS STORE "apps"    /* what people have put there */
#define GAMES     STORE "games"   /* a folder for each, with what its own card had */
#define GAMES_TOO STORE "symbian" /* here, too; of two with the same name the one in GAMES counts */

/* Is what runs from there? */
static int in_games(const char *what) { return strstr(what, GAMES "/") || strstr(what, GAMES_TOO "/"); }

/* Where a folder is, or would be made */
static void game_path(char *to, int size, const char *folder)
{
    snprintf(to, (size_t)size, GAMES "/%s", folder);
    if (access(to, F_OK)) {
        snprintf(to, (size_t)size, GAMES_TOO "/%s", folder);
        if (access(to, F_OK)) {
            snprintf(to, (size_t)size, GAMES "/%s", folder);
        }
    }
}

/* It has ended. */
static void gone(Program *p)
{
    char b[24];

    snprintf(b, sizeof b, "/tmp/clock.%d", (int)p->pid);
    unlink(b);
    if (in_games(p->what)) {
        unlink(LINK_GAME); /* it may have asked for the bridge just then */
    }
    store_writable(0); /* it may have ended in the middle of a save */
    p->pid = 0;
    free(p->picture);
    p->picture = NULL;
}

static void screen_read(unsigned short *to)
{
    lseek(ng_fb, 0, SEEK_SET);
    read(ng_fb, to, NG_W * NG_H_PX * 2);
}

/* A program stands still, its picture is kept and it gets no keys; and back again. */
static void put_away(Program *p)
{
    kill(p->pid, SIGSTOP);
    ioctl(ng_keys, EVIOCGRAB, 1);
    if (!p->picture) {
        p->picture = malloc(NG_W * NG_H_PX * 2);
    }
    if (p->picture) {
        screen_read(p->picture);
    }
}

static void bring_back(Program *p)
{
    if (p->picture) {
        lseek(ng_fb, 0, SEEK_SET);
        write(ng_fb, p->picture, NG_W * NG_H_PX * 2);
        free(p->picture);
        p->picture = NULL;
    }
    ioctl(ng_keys, EVIOCGRAB, 0);
    kill(p->pid, SIGCONT);
}

/* Without regard to capitals */
static int ends_in(const char *name, const char *end)
{
    int n = (int)strlen(name), m = (int)strlen(end), k;

    for (k = 0; k < m && n > m && tolower((unsigned char)name[n - m + k]) == end[k]; k++) {
    }
    return k == m;
}

/* An N-Gage game, or one of the Game Boy's, or in Java */
static int is_game(const Program *p)
{
    return in_games(p->what) || ends_in(p->what, ".gb") || ends_in(p->what, ".gbc") || ends_in(p->what, ".jar");
}

static Program *in_front(void)
{
    int i;

    for (i = 0; i < 8 && programs[i].pid != program; i++) {
    }
    return program && i < 8 ? &programs[i] : NULL;
}

/* While a program runs the menu is not woken for keys that only the program wants:
 * each time costs it the caches. */
static void hear_all(int all)
{
    static int is = 1;
    static unsigned char bits[0x300 / 8]; /* for all of Linux's keys */
    const Program *p = in_front();
    int game = !all && p && is_game(p);
    unsigned int repeat[2] = { 250, game ? 250 : 33 }; /* a game repeats them itself */
    struct
    {
        unsigned int type, size;
        unsigned long long bits;
    } mask = { EV_KEY, sizeof bits, (unsigned int)bits }; /* input_mask, for EVIOCSMASK */

    if (is == all + 2 * game) {
        return;
    }
    is = all + 2 * game;
    memset(bits, all ? 0xff : 0, sizeof bits);
    bits[KEY_MENU / 8] |= 1 << KEY_MENU % 8;
    bits[KEY_END / 8] |= 1 << KEY_END % 8;
    bits[KEY_POWER / 8] |= 1 << KEY_POWER % 8;
    ioctl(ng_keys, 0x40104593, &mask);
    ioctl(ng_keys, 0x40084503, repeat); /* EVIOCSREP */
}

/* The network has sent something: 1 if the page is to be drawn again */
static int phone_says(void)
{
    if (!ph_read()) {
        return 0;
    }
    if (music) {
        music->owner = ph.music_owner;
        music->khz = ph.khz ? ph.khz : music->khz;
        music->starts = ph.radio;
    }
    if (sms.came) {
        static int told;

        sms.came = 0;
        if (sms_save() && !told && !program && !calling && !busy) {
            told = 1; /* once is enough */
            not_kept();
        }
        if (ph.call == PH_NONE) {
            ring_message(RING_SMS);
        }
    }
    if (ph.call == PH_INCOMING && !calling) {
        ring_stop();
        take_call();
    }
    return 1;
}

static int locked; /* the keypad is */

/* --- news from the Arena app, over whatever is on the screen --- */

#define NEWS_MS 4000
#define NEWS_H  28

static struct
{
    char line[2][64];
    int waits, drawn; /* to be seen; it is on the screen */
    unsigned int until;
} news;
static const char *chatting; /* the one whose messages are on the screen */

static const char *shown_name(const char *utf)
{
    static char s[ARENA_NAME + 1];

    strlcpy(s, utf, sizeof s);
    text_from_utf8(s);
    return s;
}

static int pairs;       /* the Bluetooth page is open */
static int arena_shown; /* Arena's pages are */

/* A computer does not find the phone, and does not get through, while that calls the bridge
 * or has it. So the bridge has to wait for one that pairs or is connected. */
static int computer_comes(void)
{
    static unsigned int when;
    static int is;
    char s[32];

    if (ng_ms() - when > 1000) {
        when = ng_ms();
        is = read_file(LINK_STATUS, s, sizeof s) > 0 && (!strcmp(s, "pairing") || !strcmp(s, "connected") || !strncmp(s, "pin ", 4));
    }
    return pairs || is;
}

/* Is one paired? A bridge's PIN is shorter; 0 is from before that was noted. */
static int computer_known(void)
{
    static char b[8 * 52 + 1];
    const char *p;

    if (read_file(STORE "bt.txt", b, sizeof b) <= 0) {
        return 0;
    }
    for (p = b; strlen(p) >= 17; p++) { /* address, blank, key type and PIN length */
        if (p[15] == '0' && (p[16] == '0' || p[16] >= '0' + LINK_PIN)) {
            return 1;
        }
        p = strchr(p, '\n');
        if (!p) {
            break;
        }
    }
    return 0;
}

/* Leaves the bridge for a moment now and then, in which a computer can get through. Not
 * while somebody would miss it. */
#define GAP_EVERY 60000
#define GAP       8000 /* the phone listens every 1.28 s, and a call takes about 5 s */

static void arena_gap(void)
{
    static unsigned int calm;
    int i, busy_now = arena.state != ARENA_ONLINE || arena.came || arena.went || cable.linked || cable.calls || pic_changed || share_busy() ||
                      (arena_shown && !locked && !program);

    for (i = 0; i < arena.mails && !busy_now; i++) {
        busy_now = arena.mail[i].state == MAIL_WAITS || arena.mail[i].state == MAIL_SENT;
    }
    if (busy_now) {
        calm = ng_ms();
    } else if (ng_ms() - calm >= GAP_EVERY) {
        calm = ng_ms();
        if (computer_known()) {
            arena_end(0);
            arena.tries = 0;
            arena.again = ng_ms() + GAP;
        }
    }
}

/* Does what the connection wants: 1 if the page is to be drawn again. A game of the
 * N-Gage has the bridge for itself, as that takes one connection. */
static int arena_look(void)
{
    static int held;
    static unsigned int season;
    int i, game = computer_comes(), seen, of, id, moved = 0;

    for (i = 0; i < 8; i++) {
        game |= programs[i].pid && in_games(programs[i].what);
    }
    if (game != held) {
        held = game;
        arena_hold(game);
    }
    if (ng_ms() - season > 20000) {
        season = ng_ms();
        moved = clock_season();
    }
    cable_work();
    i = arena_work();
    cable_work(); /* and again: what came may have an answer already */
    arena_gap();
    if (cable.news && ph.call == PH_NONE) {
        cable.news = 0;
        snprintf(news.line[0], sizeof news.line[0], "%s: link cable?", shown_name(cable.from));
        snprintf(news.line[1], sizeof news.line[1], "GNUBoy, C, Link cable");
        news.waits = 1;
        news.until = 0;
        news.drawn = 0;
        ring_message(RING_ARENA);
        moved = 1;
    }
    if (moved || arena.clock) {
        arena.clock = 0;
        set_save(); /* without a card it comes from the server again */
    }
    if (!i) {
        return moved;
    }
    seen = chatting && !locked && !program && !arena_compare(chatting, arena.from);
    if (arena.came) {
        const Mail *m = &arena.mail[arena.mails - 1];
        Offer offered;

        if (!seen) {
            i = arena_unread(NULL);
            if (i > 1) {
                snprintf(news.line[0], sizeof news.line[0], "%d new messages", i);
                snprintf(news.line[1], sizeof news.line[1], "The last from %s", shown_name(arena.from));
            } else {
                snprintf(news.line[0], sizeof news.line[0], "Message from %s", shown_name(arena.from));
                strlcpy(news.line[1], locked ? "" : arena_picture(m->text, &of, &id) ? "A picture"
                                                : offer_read(&offered, m->text)      ? "Offers an app or a game"
                                                : arena_part(m->text, &of, &id)      ? "A log"
                                                                                     : m->text,
                        sizeof news.line[1]);
            }
            news.waits = 1;
        }
        if (ph.call == PH_NONE) {
            ring_message(RING_ARENA);
        }
    } else if (arena.went) {
        snprintf(news.line[0], sizeof news.line[0], arena.became == MAIL_FAILED ? "Not sent to %s" : "Sent to %s", shown_name(arena.from));
        strlcpy(news.line[1], arena.became == MAIL_DELIVERED ? "Delivered" : arena.became == MAIL_KEPT ? "Waits until they are online"
                                                                                                       : "The server did not take it",
                sizeof news.line[1]);
        news.waits = 1;
    }
    if (arena.came || arena.went) {
        news.until = 0;
        news.drawn = 0;
        for (i = 0; news.line[1][i]; i++) {
            news.line[1][i] = news.line[1][i] == '\n' ? ' ' : news.line[1][i];
        }
    }
    arena.came = arena.went = 0;
    if (arena.unsaved) {
        arena_save();
    }
    return 1;
}

/* Draws them if they are not on the screen yet. How long they stay, in ms; 0 if they have
 * to go now, -1 for as long as nothing else happens. */
static int news_show(void)
{
    int left;

    if (!news.waits || program || calling) {
        return -1;
    }
    if (!news.drawn) {
        news.drawn = 1;
        ng_rect(0, TOP, NG_W, NEWS_H, NG_ACCENT);
        ng_rect(1, TOP + 1, NG_W - 2, NEWS_H - 2, NG_PANEL);
        ng_text(&ng_small, 5, TOP + 4, NG_W - 8, NG_ACCENT, news.line[0]);
        ng_text(&ng_small, 5, TOP + 15, NG_W - 8, NG_TEXT, news.line[1]);
        ng_show();
    }
    if (locked) { /* whoever comes back sees it */
        return -1;
    }
    if (!news.until) {
        news.until = (ng_ms() + NEWS_MS) | 1;
    }
    left = (int)(news.until - ng_ms());
    if (left <= 0) {
        news.waits = 0;
        return 0;
    }
    return left;
}

static int alarm_look(void);
static int alarm_rest(void);

static int sooner(int a, int b) { return a < 0 || (b >= 0 && b < a) ? b : a; }

/* The charger, as uem.c numbers it. */
enum
{
    NO_CHARGER,
    CHARGING,
    CHARGED,
    NOT_CHARGING
};
static int charger;
static unsigned int key_time; /* when a key was pressed last */

static int battery(int *mv);

#define MOVES 5000 /* ms from which on a page counts as idle; see list_run() */

/* Whether somebody may be looking: soon after a key, or while it is charged */
static int lit(void) { return charger != NO_CHARGER || ng_ms() - key_time < (unsigned int)set.light * 1000 + 3000; }

/* 1 if the bar at the top has something new: the minute, the battery or its charger */
static int bar_changed(void)
{
    static int minute, had, bars;
    int now = (int)(time(NULL) / 60), is = battery(NULL), changed;

    changed = now != minute || charger != had || is != bars;
    minute = now;
    bars = is;
    had = charger;
    return changed;
}

/* As ng_key. An idle page only waits: it is drawn again when the bar changes, and in the
 * dark that is looked at less often. */
static int wait_key(int ms, int idle)
{
    unsigned int start = ng_ms();

    screen_for(locked ? 0 : program || calling ? -1
                                               : set.screen);
    hear_all(!program || calling);
    for (;;) {
        struct pollfd p[4] = { { ng_keys, POLLIN, 0 }, { ph.fd, POLLIN, 0 }, { -1, POLLIN, 0 }, { cable.waits ? -1 : cable.in, POLLIN, 0 } }; /* below 0 there is none */
        int past, left, news_left;

        if (alarm_look() || arena_look()) {
            return UI_REDRAW;
        }
        news_left = news_show();
        if (!news_left || (idle && bar_changed())) {
            return UI_REDRAW;
        }
        if (arena.state != ARENA_OFF && tunnel.up) {
            p[2].fd = tunnel.fd;
        }
        past = (int)(ng_ms() - start);
        left = ms < 0 ? -1 : past < ms ? ms - past
                                       : 0;
        if (idle) {
            left = sooner(left, lit() ? 1000 : 5000);
        }
        if (poll(p, 4, sooner(left, sooner(news_left, sooner(alarm_rest(), arena_rests())))) <= 0) {
            if (ms >= 0 && (int)(ng_ms() - start) >= ms) {
                return 0;
            }
            continue;
        }
        if (p[0].revents) { /* first: a network can have a lot to say */
            int key = ng_key(0);

            if (key) {
                return key;
            }
        }
        if (p[1].revents && phone_says()) {
            return UI_REDRAW;
        }
    }
}

/* What the page on the screen has set for its list. Another page that comes over it
 * begins without that, and gives it back. */
static struct
{
    int clear_ends;             /* C does not leave the list, which gives -3 */
    int calls;                  /* the green key gives -5 */
    const char *left;           /* what the left softkey does instead of opening: -4 */
    const unsigned char *stars; /* those that are not 0 have one; * gives -6 and # -7 */
    const char *what;           /* the title over a text that is written */
} way;

static unsigned short *shown; /* what was on the screen as the power key was pressed, or NULL */

static int listening; /* the music or the radio is on the screen, which see to their keys themselves */

/* The same, and some keys work anywhere. The music and the radio key open theirs, but
 * not over a program. The menu key goes back to the menu, where a program stands still and
 * music goes on; held it opens the tasks, as in Nokia's software, and the power key its menu. A program stands still for that
 * time, or until it is chosen again. */
static void lock(void);
static void listen_to(int key);
static void battery_look(void);
static int log_keep(int now);

static int ui_key(int ms)
{
    int key, left = 0x7fffffff;
    void (*page)(void);
    Program *p;

    battery_look();
    log_keep(0);
    if (leaving && ms && !busy && !calling && !ringing && !locked) {
        leaving--;
        return NG_HOME;
    }
    if (program || calling || busy || !key_time) {
        key_time = ng_ms() | 1; /* the keys go elsewhere: what comes after counts from its end */
    } else if (set.lock && !locked) {
        left = set.lock * 60000 - (int)(ng_ms() - key_time);
    }
    if (left > 0) {
        key = wait_key(left < ms || (ms < 0 && left != 0x7fffffff) ? left : ms, (ms < 0 || ms >= MOVES) && !program);
    } else {
        key = UI_REDRAW;
        lock();
    }
    if (left <= 0 || (key && key != UI_REDRAW)) {
        key_time = ng_ms() | 1;
    } else if (!key && (ms < 0 || left < ms)) {
        key = UI_REDRAW; /* it is time to lock */
    }
    if ((key == KEY_MP3 || key == KEY_RADIO) && !listening) {
        if (!busy && !calling && !program && !no_tasks) {
            typeof(way) was = way;

            memset(&way, 0, sizeof way);
            listen_to(key);
            way = was;
        }
        return UI_REDRAW;
    }
    page = key == NG_TASKS ? tasks : power;
    p = in_front();

    if (key == NG_HOME) {
        if (busy || calling || ringing || locked) {
            return UI_REDRAW;
        }
        leaving = 50; /* more than there can be; one that does not go ends it there */
        if (!p) {
            return NG_HOME;
        }
        put_away(p);
        program = 0;
        chosen = MENU; /* for follow() */
        return UI_REDRAW;
    }
    if (key != NG_TASKS && key != KEY_POWER) {
        return key;
    }
    if (!busy && (key == NG_TASKS ? !no_tasks : !no_power)) {
        typeof(way) was = way;

        if (p) {
            put_away(p);
        }
        program = 0; /* else a call would let it go on */
        if (page == power) {
            shown = malloc(NG_W * NG_H_PX * 2); /* not p's: Tasks, over it, can end p */
            if (shown) {
                screen_read(shown);
            }
        }
        memset(&way, 0, sizeof way);
        page();
        if (page == power) {
            free(shown);
            shown = NULL;
        }
        if (leaving && p && !chosen) {
            chosen = MENU;
        }
        if (p) {
            program = p->pid;
            if (!program && !chosen) {
                chosen = MENU; /* it was ended there */
            }
            if (!chosen || chosen == p) {
                chosen = NULL;
                bring_back(p);
            } /* else follow() goes to the other one */
        } else if (chosen == MENU) {
            chosen = NULL; /* that is where it is */
        } else if (chosen) {
            follow(chosen);
        }
        way = was;
    }
    return UI_REDRAW;
}

/* For a page that shows something that changes by itself */
static int ui_tick(void) { return ui_key(lit() ? 1000 : 10000); }

/* --- frame: status bar, softkeys --- */

static int registered(void)
{
    return ph.status == 0 || ph.status == 1;
}

/* Four bars, dim without a network. */
static void signal_bars(int x, int y)
{
    int i;

    for (i = 0; i < 4; i++) {
        int on = registered() && ph.signal > i * 25;

        ng_rect(x + i * 3, y + 6 - i * 2, 2, 4 + i * 2, on ? NG_ACCENT : 0x666);
    }
}

/* Bars, 0 to 7, and mV or 0; looked at every 10 s, and the charger every second. */
static int battery(int *mv)
{
    static int bars = -1, volts;
    static time_t next, last;
    char b[16];
    time_t now = time(NULL);

    if (now >= next || next > now + 10) {
        next = now + 10;
        b[0] = 0;
        read_file("/sys/module/uem/parameters/battery", b, sizeof b);
        bars = b[0] >= '0' && b[0] <= '7' ? b[0] - '0' : -1;
        volts = b[0] && b[1] ? atoi(b + 2) : 0;
    }
    if (now != last) {
        last = now;
        b[0] = 0;
        read_file("/sys/module/uem/parameters/charger", b, sizeof b);
        charger = atoi(b);
    }
    if (mv) {
        *mv = volts;
    }
    return bars;
}

/* A battery on its side, red when it is nearly empty, and a bolt before it while
 * it is charged. */
static void battery_sign(int x, int y)
{
    static const unsigned char bolt[8] = { 2, 2, 4, 15, 15, 2, 4, 4 }; /* 4 pixels each, the left one is 8 */
    int bars = battery(NULL), i;

    for (i = 0; i < 32 && charger == CHARGING; i++) {
        if (bolt[i / 4] >> (3 - i % 4) & 1) {
            ng_rect(x - 5 + i % 4, y + i / 4, 1, 1, NG_TEXT);
        }
    }

    if (bars < 0) {
        return;
    }
    ng_rect(x, y, 11, 8, NG_DIM);
    ng_rect(x + 1, y + 1, 9, 6, NG_PANEL);
    ng_rect(x + 11, y + 2, 1, 4, NG_DIM);
    ng_rect(x + 2, y + 2, bars, 4, bars > 1 ? NG_ACCENT : NG_RED);
}

/* A computer's screen, while one is connected by ngage-link. */
static void computer_sign(int x, int y)
{
    ng_rect(x, y, 11, 7, NG_ACCENT);
    ng_rect(x + 1, y + 1, 9, 5, NG_PANEL);
    ng_rect(x + 3, y + 8, 5, 1, NG_ACCENT);
}

/* The moon, while nothing is to disturb */
static void quiet_sign(int x, int y)
{
    static const unsigned char moon[9] = { 0x1c, 0x30, 0x60, 0x60, 0x60, 0x71, 0x3f, 0x1e, 0 }; /* 7 pixels each, the left one is 0x40 */
    int i;

    for (i = 0; i < 63; i++) {
        if (moon[i / 7] >> (6 - i % 7) & 1) {
            ng_rect(x + i % 7, y + i / 7, 1, 1, NG_ACCENT);
        }
    }
}

static int computer_connected(void)
{
    char s[16];

    return read_file(LINK_STATUS, s, sizeof s) > 0 && !strcmp(s, "connected");
}

static void frame(const char *title, const char *left, const char *right)
{
    char t[24];
    Date d;
    int i, known, end = NG_W - 58; /* of the title */

    news.drawn = 0;
    ng_rect(0, 0, NG_W, NG_H_PX, NG_BACK);
    ng_bar(0, TOP);
    ng_rect(0, TOP - 1, NG_W, 1, NG_ACCENT);
    if (sms_unread() || arena_unread(NULL)) { /* an envelope */
        end = NG_W - 70;
        ng_rect(NG_W - 66, 4, 11, 8, NG_ACCENT);
        for (i = 0; i < 5; i++) {
            ng_rect(NG_W - 66 + i, 5 + i * 4 / 5, 1, 1, NG_PANEL);
            ng_rect(NG_W - 56 - i, 5 + i * 4 / 5, 1, 1, NG_PANEL);
        }
        ng_rect(NG_W - 61, 9, 1, 1, NG_PANEL);
    }
    if (computer_connected()) {
        computer_sign(end - 10, 4);
        end -= 14;
    }
    if (set.quiet) {
        quiet_sign(end - 6, 4);
        end -= 10;
    }
    if (ph.fd >= 0) {
        signal_bars(3, 2);
    }
    i = ph.fd >= 0 ? 19 : 4;
    ng_text(&ng_small, i, 3, end - i, NG_TEXT, title);
    battery_sign(NG_W - 49, 4);
    known = clock_now(&d);
    date_text(&d, t);
    memmove(t, known ? t + 11 : "", known ? 6 : 1);
    ng_text(&ng_small, NG_W - 4 - (int)strlen(t) * 6, 3, 60, NG_DIM, t);
    ng_bar(NG_H_PX - BOTTOM, BOTTOM);
    ng_text(&ng_small, 4, NG_H_PX - 13, 84, NG_TEXT, left);
    ng_text(&ng_small, NG_W - 4 - (int)strlen(right) * 6, NG_H_PX - 13, 84, NG_TEXT, right);
}

static int is_back(int key)
{
    return key == NG_RSOFT || key == NG_CLEAR || key == KEY_END || key == NG_HOME;
}

/* Where digits are typed C only deletes them, also when it is held for too long. */
static int leaves_number(int key) { return is_back(key) && key != NG_CLEAR; }

static int is_ok(int key)
{
    return key == NG_LSOFT || key == NG_OK || key == KEY_5;
}

/* --- list: returns the item chosen, or -1 --- */

typedef struct List
{
    int n;
    int is; /* one more than the item that has a tick, 0 for none */
    char name[ITEMS][NAME];
} List;

static void list_add(List *l, const char *s)
{
    if (l->n < ITEMS) {
        strlcpy(l->name[l->n++], s, NAME);
    }
}

static int asking; /* no notes on top of a question */

/* A setting's list: a tick for what it is now */
static void tick(int x, int y, int color)
{
    int i;

    for (i = 0; i < 5; i++) {
        ng_rect(x + i, y + (i < 2 ? 2 + i : 5 - i), 1, 2, color);
    }
}

/* A favourite */
static void star_draw(int x, int y, int color)
{
    static const unsigned char rows[] = { 0x08, 0x08, 0x7F, 0x3E, 0x1C, 0x36, 0x22 };
    int i, k;

    for (i = 0; i < 7; i++) {
        for (k = 0; k < 7; k++) {
            if (rows[i] & 0x40 >> k) {
                ng_rect(x + k, y + i, 1, 1, color);
            }
        }
    }
}

static void notes_key(void);

/* With ms the list comes back with -2 after that time, to be filled anew, and with
 * MOVES also when another item is chosen. */

static int list_run(const char *title, const List *l, int *at, const char *ok, int ms)
{
    for (;;) {
        int first, i, key;

        if (*at >= l->n) {
            *at = l->n ? l->n - 1 : 0;
        }
        first = *at - *at % ROWS;
        frame(title, way.left ? way.left : l->n ? ok
                                                : "",
              "Back");
        if (!l->n) {
            ng_text_mid(&ng_small, 0, 96, NG_W, NG_DIM, "Nothing here");
        }
        for (i = first; i < l->n && i < first + ROWS; i++) {
            int y = TOP + (i - first) * ROW;

            if (i == *at) {
                ng_rect(0, y, NG_W - 3, ROW, NG_SELECT);
                ng_rect(0, y, 3, ROW, NG_ACCENT);
            }
            ng_text(&ng_small, 8, y + 2, NG_W - 14 - (i + 1 == l->is || (way.stars && way.stars[i]) ? 12 : 0), NG_TEXT, l->name[i]);
            if (way.stars && way.stars[i]) {
                star_draw(NG_W - 14, y + 4, NG_ACCENT);
            }
            if (i + 1 == l->is) {
                tick(NG_W - 16, y + 3, NG_ACCENT);
            }
        }
        if (l->n > ROWS) {
            ng_rect(NG_W - 2, TOP + AREA * first / l->n, 2, AREA * ROWS / l->n, NG_DIM);
        }
        ng_show();
        i = *at;
        key = ui_key(ms ? ms : -1);
        if (!key || (ms && key == UI_REDRAW)) {
            return -2;
        } else if (key == KEY_UP) {
            *at = *at ? *at - 1 : l->n - 1;
        } else if (key == KEY_DOWN) {
            *at = *at + 1 < l->n ? *at + 1 : 0;
        } else if (key == KEY_LEFT) { /* a page */
            *at = *at > ROWS ? *at - ROWS : 0;
        } else if (key == KEY_RIGHT) {
            *at = *at + ROWS < l->n ? *at + ROWS : l->n ? l->n - 1
                                                        : 0;
        } else if (key == NG_CLEAR && way.clear_ends) {
            return -3;
        } else if (key == KEY_SEND && way.calls && l->n) {
            return -5;
        } else if (key == KEY_NUMERIC_STAR && way.stars && l->n) {
            return -6;
        } else if (key == KEY_NUMERIC_POUND && way.stars && l->n) {
            return -7;
        } else if (key == NG_PENCIL && !asking) {
            notes_key();
        } else if (is_back(key)) {
            return -1;
        } else if (key == NG_LSOFT && way.left) {
            if (*way.left) {
                return -4;
            }
        } else if (is_ok(key) && l->n) {
            return *at;
        }
        if (ms == MOVES && *at != i) {
            return -2;
        }
    }
}

/* Asks before something is lost: 1 for yes. No is chosen until the user moves to the other. */
static int sure(const char *title, const char *no, const char *yes)
{
    static List l;
    typeof(way) was = way;
    int at = 0, r, left = leaving;

    leaving = 0; /* this has to be answered first */
    l.n = 0;
    list_add(&l, no);
    list_add(&l, yes);
    memset(&way, 0, sizeof way);
    asking++;
    r = list_run(title, &l, &at, "Choose", 0) == 1;
    asking--;
    way = was;
    leaving = r && left ? left : leaving;
    return r;
}

static int sure_delete(const char *title) { return sure(title, "No, keep it", "Yes, delete it"); }

/* As list_run, but C asks for what is chosen to be deleted: -3 */
static int list_run_clear(const char *title, const List *l, int *at, const char *ok, int ms)
{
    int r;

    way.clear_ends = 1;
    r = list_run(title, l, at, ok, ms);
    way.clear_ends = 0;
    return r;
}

/* --- text viewer --- */

static char text[TEXT_MAX];

/* The start of the next line on the screen. */
static const char *next_line(const char *p)
{
    int i;

    for (i = 0; (i < CHARS || letter_sign(*p)) && *p; p++) {
        if (*p == '\n') {
            return p + 1;
        }
        i += !letter_sign(*p);
    }
    return *p == '\n' ? p + 1 : p;
}

static void view(const char *title)
{
    int total = 0, top, i, j;
    const char *p;
    char *c;

    for (c = text; *c; c++) { /* a file as it is: only ASCII */
        *c = *c == '\n' || (*c >= ' ' && *c < 127) ? *c : *c == '\t' ? ' '
                                                                     : '.';
    }
    for (p = text; *p; p = next_line(p)) {
        total++;
    }
    top = 0;
    for (;;) {
        int key;

        frame(title, "", "Back");
        for (p = text, i = 0; *p && i < top; i++) {
            p = next_line(p);
        }
        for (i = 0; *p && i < LINES; i++) {
            const char *n = next_line(p);
            char b[CHARS + 1];

            for (j = 0; j < CHARS && p + j < n && p[j] != '\n'; j++) {
                b[j] = p[j];
            }
            b[j] = 0;
            ng_text(&ng_small, 1, TOP + 1 + i * LINE, NG_W, NG_TEXT, b);
            p = n;
        }
        ng_show();
        key = ui_key(-1);
        if (key == KEY_UP || key == KEY_LEFT) {
            top -= key == KEY_UP ? 1 : LINES - 1;
        } else if (key == KEY_DOWN || key == KEY_RIGHT) {
            top += key == KEY_DOWN ? 1 : LINES - 1;
        } else if (is_back(key)) {
            return;
        }
        if (top > total - LINES) {
            top = total - LINES;
        }
        if (top < 0) {
            top = 0;
        }
    }
}

/* How many places n bytes of a text take */
static int text_cells(const char *s, int n)
{
    int cells = 0;

    while (n--) {
        cells += !letter_sign(*s++);
    }
    return cells;
}

/* A line of a text that is broken between words: where the next one is, and in n how
 * many bytes this one has. */
static const char *text_line(const char *s, int *n)
{
    const char *next = next_line(s);

    if (*next && next[-1] != '\n' && *next != ' ') { /* back to the start of the word, if it fits a line */
        const char *w = next;

        while (w > s && w[-1] != ' ') {
            w--;
        }
        next = w > s ? w : next;
    }
    *n = (int)(next - s) - (next[-1] == '\n');
    return next + (*next == ' ' && text_cells(s, *n) == CHARS); /* the end of the line is space enough */
}

static void text_draw(int y, int color, const char *s, int n)
{
    char line[2 * CHARS + 1];

    memcpy(line, s, n);
    line[n] = 0;
    ng_text(&ng_small, 2, y, NG_W, color, line);
}

/* Text from y on; returns the y after it. */
static int text_box(int y, int color, const char *s)
{
    for (; *s && y + LINE <= NG_H_PX - BOTTOM; y += LINE) {
        const char *next;
        int n;

        next = text_line(s, &n);
        text_draw(y, color, s, n);
        s = next;
    }
    return y;
}

/* The line and column of a place in the text */
static int text_place(const char *s, int at, int *column)
{
    const char *p = s, *next;
    int line = 0, n;

    for (; *p; p = next, line++) {
        next = text_line(p, &n);
        if (s + at < next || (!*next && next[-1] != '\n')) {
            break;
        }
    }
    *column = text_cells(p, (int)(s + at - p));
    *column = *column > CHARS ? CHARS : *column;
    return line;
}

/* And back */
static int text_at(const char *s, int line, int column)
{
    const char *p = s, *next = s;
    int n = 0;

    for (; *p; p = next, line--) {
        next = text_line(p, &n);
        if (line <= 0 || !*next) {
            if (line > 0 && next[-1] == '\n') {
                return (int)(next - s);
            }
            for (line = 0; line < n && (column || letter_sign(p[line])); line++) {
                column -= !letter_sign(p[line]);
            }
            return (int)(p - s) + line;
        }
    }
    return 0;
}

/* Text from y to end with a cursor, which is always to be seen */
static void text_edit(int y, int end, const char *s, int at, int cursor)
{
    int column, line = text_place(s, at, &column), rows = (end - y) / LINE, top = line < rows ? 0 : line - rows + 1, i, n;

    for (i = 0; *s && i < top + rows; i++) {
        const char *next = text_line(s, &n);

        if (i >= top) {
            text_draw(y + (i - top) * LINE, NG_TEXT, s, n);
        }
        s = next;
    }
    if (cursor) {
        ng_rect(1 + column * 6, y + (line - top) * LINE, 1, LINE, NG_ACCENT);
    }
}

static void message(const char *title, const char *s)
{
    int left = leaving;

    leaving = 0;
    do {
        frame(title, "", "Back");
        text_box(TOP + 6, NG_TEXT, s);
        ng_show();
    } while (!is_back(ui_key(-1)));
    leaving = left ? left : leaving;
}

/* --- apps with their source code: nga.h --- */

#define NGA_BAD "This .nga file is damaged, or its source code is not in it."

static int is_nga(const char *name) { return ends_in(name, ".nga"); }

/* What its end says about it, without looking at the sources; 0 if that cannot be */
static int nga_of(const char *path, NgaEnd *e)
{
    unsigned char b[NGA_END];
    int fd = open(path, O_RDONLY), ok;

    ok = fd >= 0 && read(fd, b, 4) == 4 && !memcmp(b, "\177ELF", 4) && lseek(fd, -(NGA_END + NGA_LABEL), SEEK_END) > 0 &&
         read(fd, b, NGA_END) == NGA_END && nga_end(e, b, (unsigned int)share_size(path));
    if (fd >= 0) {
        close(fd);
    }
    return ok;
}

/* All of its sources, to be freed: NULL if they are not as they have to be */
static char *nga_sources(const char *path, int *n)
{
    NgaEnd e;
    unsigned char *in;
    char *out = NULL;
    int fd, ok;

    if (!nga_of(path, &e)) {
        return NULL;
    }
    in = malloc(e.packed);
    out = malloc(e.whole);
    fd = open(path, O_RDONLY);
    ok = in && out && fd >= 0 && lseek(fd, (off_t)e.program, SEEK_SET) > 0 && read(fd, in, e.packed) == (int)e.packed &&
         pk_inflate(in, (int)e.packed, (unsigned char *)out, (int)e.whole) && pk_crc((unsigned char *)out, (int)e.whole) == e.crc &&
         nga_count(out, (int)e.whole);
    if (fd >= 0) {
        close(fd);
    }
    free(in);
    if (!ok) {
        free(out);
        return NULL;
    }
    *n = (int)e.whole;
    return out;
}

static int nga_good(const char *path)
{
    int n;
    char *all = nga_sources(path, &n);

    free(all);
    return all != NULL;
}

/* To read on the phone: a list of the files, and then one of them */
static void nga_page(const char *path, const char *title)
{
    static List l;
    int n, at = 0, i, k, name_n, file_n;
    const char *name, *file;
    char *all = nga_sources(path, &n), t[NAME];

    if (!all) {
        message(title, NGA_BAD);
        return;
    }
    l.n = 0;
    for (i = 0; i < n && nga_next(all, n, &i, &name, &name_n, &file, &file_n);) {
        k = name_n < NAME - 1 ? name_n : NAME - 1;
        memcpy(t, name, (size_t)k);
        t[k] = 0;
        list_add(&l, t);
    }
    while ((k = list_run("Source code", &l, &at, "Read", 0)) >= 0) {
        for (i = 0; k >= 0 && nga_next(all, n, &i, &name, &name_n, &file, &file_n); k--) {
        }
        file_n = file_n < TEXT_MAX - 1 ? file_n : TEXT_MAX - 1;
        memcpy(text, file, (size_t)file_n);
        text[file_n] = 0;
        view(l.name[at]);
    }
    free(all);
}

/* --- starting programs --- */

#define GNUBOY STORE "bin/gnuboy"

/* Runs a program, with one argument if arg is not NULL; returns its exit code
 * if that is NOT_YET, which the caller explains, and 0 after any other end. */
#define NOT_YET 3

static int run_with(const char *name, const char *path, const char *arg)
{
    char *argv[3], *envp[1] = { NULL };
    Program *p, *place = NULL;
    int pid, pipes[2], plugged;
    NgaEnd nga;

    if (is_nga(path) && !nga_of(path, &nga)) {
        message(name, NGA_BAD);
        return 0;
    }
    for (p = programs; p < programs + 8; p++) {
        if (p->pid && !strcmp(p->what, arg ? arg : path)) {
            chosen = p; /* it runs already */
            return follow(p);
        }
        place = p->pid ? place : p;
    }
    if (!place) {
        message("Error", "Too many programs. End one of them first: hold the menu key.");
        return 0;
    }

    music_end(); /* it has the sound and the card for itself */
    argv[0] = (char *)path;
    argv[1] = (char *)arg;
    argv[2] = NULL;
    ioctl(ng_keys, EVIOCGRAB, 0);
    plugged = !strcmp(path, GNUBOY) && cable_open(pipes);
    pid = fork();
    if (!pid) {
        if (plugged) {
            dup2(pipes[0], CABLE_IN);
            dup2(pipes[1], CABLE_OUT);
        }
        for (pid = 3; pid < (plugged ? CABLE_IN : 32); pid++) { /* the connections are the menu's */
            close(pid);
        }
        execve(path, argv, envp);
        exit(127);
    }
    if (plugged) {
        close(pipes[1]);
    }
    if (pid < 0) {
        cable_close();
        ioctl(ng_keys, EVIOCGRAB, 1);
        message("Error", "Not enough memory for another program.");
        return 0;
    }
    place->pid = pid;
    strlcpy(place->name, name, sizeof place->name);
    strlcpy(place->what, arg ? arg : path, sizeof place->what);
    program = pid;
    return follow(place);
}

/* A game's own choice (see symbian/clock.h) comes before the setting */
static int speed_of(const Program *p)
{
    char b[24];
    int fd, n = 0;

    snprintf(b, sizeof b, "/tmp/clock.%d", (int)p->pid);
    fd = open(b, O_RDONLY);
    if (fd >= 0) {
        n = (int)read(fd, b, sizeof b - 1);
        close(fd);
    }
    b[n > 0 ? n : 0] = 0;
    return n > 0 ? atoi(b) : is_game(p) ? set.mhz
                                        : 104;
}

/* Until the program ends, or the menu is wanted instead. With another one chosen
 * goes on with that. */
static int follow(Program *p)
{
    char b[64];
    int status = 0;

    if (p == chosen) {
        chosen = NULL;
        bring_back(p);
    }
    program = p->pid;
    set_speed(speed_of(p));
    while (waitpid(p->pid, &status, WNOHANG) != p->pid) {
        if (ui_key(200) == KEY_END) {
            kill(p->pid, SIGKILL);
        }
        if (chosen) { /* and this one stands still already */
            Program *next = chosen;

            program = 0;
            chosen = NULL;
            set_speed(104);
            if (next == MENU) { /* still without keys for those that stand still */
                return 0;
            }
            p = next;
            bring_back(p);
            program = p->pid;
            set_speed(speed_of(p));
        }
    }
    program = 0;
    set_speed(104);
    gone(p);
    ioctl(ng_keys, EVIOCGRAB, 1);
    while (ui_key(0)) { /* keys that were the program's */
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == NOT_YET && strstr(p->what, "/system/")) {
        return NOT_YET;
    }
    if (WIFEXITED(status) && WEXITSTATUS(status)) {
        snprintf(b, sizeof b, WEXITSTATUS(status) == 127 ? "This file cannot be started." : "The program ended with error %d.", WEXITSTATUS(status));
        message("Error", b);
    } else if (WIFSIGNALED(status) && WTERMSIG(status) != SIGKILL) {
        snprintf(b, sizeof b, "The program crashed (signal %d).", WTERMSIG(status));
        message("Error", b);
    }
    return 0;
}

/* --- telephone --- */

static void call_screen(void)
{
    static int volume[] = { 3, 4 }; /* of the earpiece and the loudspeaker, as Symbian starts */
    int came = ph.call == PH_INCOMING, taken = !came, loud = 0, voice = 0;
    char t[40];

    calling = 1;
    music_wish('h', 1);
    while (ph.call != PH_NONE) {
        int in = ph.call == PH_INCOMING, on = ph.call == PH_ACTIVE, key;
        unsigned int s = (ng_ms() - ph.since) / 1000;
        const char *name = contact_name(ph.number);

        taken |= on;
        if (on && !voice) {
            if (ph.owner) {
                voice = 2;
                ph_volume(volume[0]);
            } else {
                voice = 1;
                ph_voice();
            }
        } else if (voice == 1 && ph.owner) {
            voice = 2;
            ph_volume(volume[0]);
        }
        frame(in ? "Incoming call" : "Call", in ? "Answer" : voice < 2 ? ""
                                                         : loud        ? "Handset"
                                                                       : "Loudspeaker",
              in ? "Reject" : "End");
        ng_text_mid(&ng_large, 0, 70, NG_W, NG_TEXT, name ? name : ph.number[0] ? ph.number
                                                                                : "No number");
        if (name) {
            ng_text_mid(&ng_small, 0, 54, NG_W, NG_DIM, ph.number);
        }
        if (ph.call == PH_ACTIVE) {
            snprintf(t, sizeof t, "%u:%u%u", s / 60, s / 10 % 6, s % 10);
        } else {
            strlcpy(t, in ? "is calling" : ph.call == PH_RINGING ? "Ringing..."
                                                                 : "Calling...",
                    sizeof t);
        }
        ng_text_mid(&ng_small, 0, 96, NG_W, NG_ACCENT, t);
        if (voice == 2) {
            snprintf(t, sizeof t, "%s, volume %d", loud ? "Loudspeaker" : "Handset", volume[loud] + 1);
            ng_text_mid(&ng_small, 0, 130, NG_W, NG_DIM, t);
        }
        ng_show();
        if (in) {
            ring_start(RING_CALL);
        } else {
            ring_stop();
        }
        key = ui_key(1000);
        if (in && (key == KEY_SEND || is_ok(key))) {
            ph_answer();
        } else if (voice == 2 && key == NG_LSOFT) {
            loud = !loud;
            ph_loud(loud, volume[loud]);
        } else if (voice == 2 && ((key == KEY_LEFT && volume[loud]) || (key == KEY_RIGHT && volume[loud] < PH_LOUDEST))) {
            volume[loud] += key == KEY_RIGHT ? 1 : -1;
            ph_volume(volume[loud]);
        } else if (key == KEY_END || key == NG_RSOFT) {
            taken = 1; /* not missed */
            ph_hang_up();
        }
    }
    ring_stop();
    if (loud) {
        ph_loud(0, volume[0]); /* not for the next call */
    }
    call_add(came ? taken ? CALL_IN : CALL_MISSED : CALL_OUT, ph.number);
    frame("Call", "", "");
    ng_text_mid(&ng_large, 0, 70, NG_W, NG_TEXT, contact_name(ph.number) ? contact_name(ph.number) : ph.number);
    ng_text_mid(&ng_small, 0, 96, NG_W, NG_DIM, "Call ended");
    ng_show();
    ui_key(1500);
    music_wish('h', 0);
    calling = 0;
}

/* A call comes in. A program that runs stands still meanwhile, does not see
 * the keys, and gets its picture back. */
static void take_call(void)
{
    Program *p = in_front();

    program = 0;
    if (p) {
        put_away(p);
    }
    no_tasks++;
    call_screen();
    no_tasks--;
    if (p) {
        bring_back(p);
        program = p->pid;
    }
}

/* --- alarms, timers and the calendar: alarms.h knows when they ring --- */

#define CLOCK_FILE    STORE "clock.txt"
#define CALENDAR_FILE STORE "calendar.txt"
#define ALARM_MS      180000 /* then it goes quiet, but stays on the screen */

static int alarms_loaded;
static Store clock_store;

static unsigned int clock_local(void) { return clock_found() + clock_change; }

static void alarms_load(void)
{
    char line[EVENT_TEXT * 3 + 40];

    alarms_loaded = 1;
    alarms_begin(clock_local());
    if (!store_read(&clock_store, CLOCK_FILE)) {
        while (store_line(&clock_store, line, sizeof line)) {
            int zone = strncmp(line, "city\t", 5) ? -1 : zone_find(line + 5);

            if (zone >= 0 && cl.cities < CITIES) {
                cl.city[cl.cities++] = (signed char)zone;
            } else {
                alarms_line(line, clock_found());
            }
        }
    }
    if (!store_read(&clock_store, CALENDAR_FILE)) {
        while (store_line(&clock_store, line, sizeof line)) {
            text_from_utf8(line + (alarm_field(line, 2) - line));
            event_line(line);
        }
    }
}

static int clock_save(void)
{
    char line[64], name[NAME];
    int i;

    if (store_begin(&clock_store)) {
        return -1;
    }
    for (i = 0; i < cl.alarms; i++) {
        alarm_text(line, sizeof line, &cl.alarm[i]);
        store_text(&clock_store, line);
    }
    for (i = 0; i < cl.timers; i++) {
        timer_text(line, sizeof line, &cl.timer[i]);
        store_text(&clock_store, line);
    }
    for (i = 0; i < cl.cities; i++) {
        zone_name(name, cl.city[i]);
        snprintf(line, sizeof line, "city\t%s\r\n", name);
        store_text(&clock_store, line);
    }
    clock_store.bad |= store_broken; /* not all that was there */
    return store_end(&clock_store, CLOCK_FILE, NULL);
}

static int calendar_save(void)
{
    char line[EVENT_TEXT * 3 + 1];
    int i;

    if (store_begin(&clock_store)) {
        return -1;
    }
    for (i = 0; i < cl.events; i++) {
        event_head(line, sizeof line, &cl.event[i]);
        store_text(&clock_store, line);
        text_to_utf8(line, cl.event[i].text);
        store_text(&clock_store, line);
        store_text(&clock_store, "\r\n");
    }
    clock_store.bad |= store_broken;
    return store_end(&clock_store, CALENDAR_FILE, NULL);
}

static void alarm_page(const char *title, const char *line)
{
    unsigned int start = ng_ms();
    int quiet = 0;

    ringing = 1;
    music_wish('h', 1);
    for (;;) {
        char t[DATE_TEXT];
        Date d;
        int key;

        if (!quiet && ng_ms() - start > ALARM_MS) {
            quiet = 1;
            ring_stop();
        }
        clock_now(&d);
        date_text(&d, t);
        frame(title, "Snooze", "Stop");
        ng_icon((NG_W - 24) / 2, 44, ng_icon_calendar_clock, NG_ACCENT);
        ng_text_mid(&ng_large, 0, 80, NG_W, NG_TEXT, t + 11);
        text_box(108, NG_TEXT, line);
        ng_show();
        if (!quiet && ph.call == PH_NONE) {
            ring_start(RING_ALARM);
        }
        key_time = ng_ms() | 1; /* the keypad does not lock over it */
        key = ui_key(quiet ? 10000 : 1000);
        if (key == NG_RSOFT || key == KEY_END || (key == NG_LSOFT && alarm_snooze(clock_found(), title, line))) {
            break;
        }
    }
    ring_stop();
    music_wish('h', 0);
    ringing = 0;
}

/* If something is due it comes over what is on the screen, as a call does: then 1. */
static int alarm_look(void)
{
    static unsigned int looked;
    char title[16], line[EVENT_TEXT + 1];
    Program *p;
    int what, any = 0;

    if (busy || calling || ringing || ph.call != PH_NONE || ng_ms() - looked < 500) {
        return 0;
    }
    looked = ng_ms();
    if (!alarms_loaded && store_mounted) { /* what was made without the card stays, too */
        alarms_load();
    }
    while ((what = alarms_ring(clock_local(), clock_found(), title, line))) {
        if (what == 2) {
            clock_save(); /* if that fails it rings once more after a restart */
        }
        p = in_front();
        program = 0;
        if (p) {
            put_away(p);
        }
        no_tasks++;
        alarm_page(title, line);
        no_tasks--;
        if (p) {
            bring_back(p);
            program = p->pid;
        }
        any = 1;
    }
    return any;
}

/* ms until it is to be asked again, -1 for never */
static int alarm_rest(void)
{
    int s = !ringing && !calling && !busy ? alarms_rest(clock_local(), clock_found()) : -1;

    return s < 0 ? -1 : s ? s * 1000
                          : 500;
}

static char digit(int key)
{
    static const char digits[] = "1234567890"; /* KEY_1 to KEY_0 */

    return key >= KEY_1 && key <= KEY_0 ? digits[key - KEY_1] : key == KEY_NUMERIC_STAR ? '*'
                                                            : key == KEY_NUMERIC_POUND  ? '#'
                                                                                        : 0;
}

/* 0 if there was none. */
static int place_call(const char *number)
{
    if (!registered() || ph_dial(number)) {
        message("Phone", registered() ? "This number cannot be called now." : "No call is possible now: there is no network.");
        return 0;
    }
    call_screen();
    return 1;
}

/* Lets one be chosen from the contacts; NULL if none was. */
static const Contact *pick_contact(void)
{
    static List l;
    int at = 0, i;

    l.n = 0;
    for (i = 0; i < contacts.n; i++) {
        list_add(&l, contacts.c[i].name);
    }
    i = list_run("Contacts", &l, &at, "Choose", 0);
    return i < 0 ? NULL : &contacts.c[i];
}

static void call_list(void);

/* What Nokia's phones show for these numbers, too. 1 if it was one. */
static int phone_code(const char *number)
{
    struct utsname u;
    char b[80];

    if (!strcmp(number, "*#06#")) {
        read_file("/sys/module/uem/parameters/imei", b, sizeof b);
        b[strlen(b) - (b[0] && b[strlen(b) - 1] == '\n')] = 0;
        message("Serial number", b[0] ? b : "It cannot be read.");
    } else if (!strcmp(number, "*#0000#")) {
        uname(&u);
        snprintf(b, sizeof b, "PhantomOS %s\n%s\n%s %s", PHANTOMOS_VERSION, PHANTOMOS_DATE, u.sysname, u.release);
        message("Version", b);
    } else {
        return 0;
    }
    return 1;
}

static void dial(char first)
{
    char number[PH_DIGITS + 2] = { first, 0 }, t[40];

    for (;;) {
        int n = (int)strlen(number), key;

        frame("Phone", n ? "Call" : "Calls", "Back");
        ng_text_mid(&ng_small, 0, 28, NG_W, NG_DIM, registered() ? (ph.network[0] ? ph.network : "Network") : "No network yet");
        if (registered() && ph.signal >= 0) {
            snprintf(t, sizeof t, "Signal %d %% (%d dBm)", ph.signal, ph.dbm);
            ng_text_mid(&ng_small, 0, 42, NG_W, NG_DIM, t);
        }
        ng_rect(6, 84, NG_W - 12, 24, NG_PANEL);
        ng_text_mid(&ng_large, 8, 88, NG_W - 16, NG_TEXT, number);
        ng_text_mid(&ng_small, 0, 130, NG_W, NG_DIM, n ? "Send key: call" : "Type a number, ** for +");
        if (contacts.n) {
            ng_text_mid(&ng_small, 0, 144, NG_W, NG_DIM, "Up or down: contacts");
        }
        ng_show();
        key = ui_key(-1);
        if (key == KEY_NUMERIC_STAR && n == 1 && *number == '*') {
            *number = '+';
        } else if (digit(key) && n < PH_DIGITS) {
            number[n] = digit(key);
            number[n + 1] = 0;
            if (phone_code(number)) {
                number[0] = 0;
            }
        } else if ((key == KEY_SEND || key == NG_LSOFT || key == NG_OK) && !n) {
            call_list();
        } else if ((key == KEY_SEND || key == NG_LSOFT || key == NG_OK) && n) {
            if (place_call(number)) {
                number[0] = 0;
            }
        } else if ((key == KEY_UP || key == KEY_DOWN) && contacts.n) {
            const Contact *c = pick_contact();

            if (c) {
                strlcpy(number, c->number, sizeof number);
            }
        } else if (n && key == NG_CLEAR) {
            number[n - 1] = 0;
        } else if (leaves_number(key)) {
            return;
        }
    }
}

/* --- PIN --- */

/* Asks for a code of min to 8 digits, not shown; 0 if it was given up. */
static int ask_code(const char *title, const char *line, char *code, int min)
{
    char stars[9];
    int n = 0;

    for (;;) {
        int key;

        memset(stars, '*', sizeof stars);
        stars[n] = 0;
        frame(title, n >= min ? "OK" : "", "Later");
        ng_icon((NG_W - 24) / 2, 34, ng_icon_lock, NG_ACCENT);
        ng_rect(6, 84, NG_W - 12, 24, NG_PANEL);
        ng_text_mid(&ng_large, 8, 88, NG_W - 16, NG_TEXT, stars);
        ng_text_mid(&ng_small, 0, 130, NG_W, NG_DIM, line);
        ng_show();
        key = ui_key(-1);
        if (key >= KEY_1 && key <= KEY_0 && n < 8) {
            code[n++] = digit(key);
        } else if ((key == NG_LSOFT || key == NG_OK) && n >= min) {
            code[n] = 0;
            return 1;
        } else if (n && key == NG_CLEAR) {
            n--;
        } else if (leaves_number(key)) {
            return 0;
        }
    }
}

/* The SIM card's PIN, or its PUK and a new PIN; until it is right or given up. */
static void sim_code(void)
{
    while (ph.code != PH_NO_CODE) {
        PhCode what = ph.code;
        char code[9], pin[9] = "", again[9];
        unsigned int start;

        if (what == PH_PUK) {
            if (!ask_code("SIM card blocked", "Type the PUK", code, 8) || !ask_code("New PIN", "4 to 8 digits", pin, 4) || !ask_code("New PIN", "Type it again", again, 4)) {
                return;
            }
            if (strcmp(pin, again)) {
                message("New PIN", "These were two different PINs. Nothing was changed.");
                continue;
            }
        } else if (!ask_code("SIM card", "Type the PIN", code, 4)) {
            return;
        }
        if (ph_code(what, code, pin)) {
            return;
        }
        frame("SIM card", "", "");
        ng_text_mid(&ng_small, 0, 96, NG_W, NG_DIM, "One moment...");
        ng_show();
        for (start = ng_ms(); !ph.code_answer && ng_ms() - start < 15000;) {
            ui_key(500);
        }
        if (ph.code_answer <= 0) {
            message("SIM card", !ph.code_answer                       ? "The SIM card does not answer."
                                : ph.code == PH_PUK && what == PH_PIN ? "Wrong PIN, for the third time. The SIM card now wants its PUK."
                                : what == PH_PUK                      ? "Wrong PUK. After ten wrong ones the SIM card is lost."
                                                                      : "Wrong PIN. After three wrong ones the SIM card is blocked.");
        }
    }
}

static void phone(void)
{
    sim_code();
    if (ph.code == PH_NO_CODE) {
        dial(0);
    }
}

/* --- text messages --- */

/* Writing with the number keys. With a language's words (words.h) one press is enough for
 * each letter; the suggestions are above the softkeys, in T9 without longer words. Else each press of the same key
 * takes the next of its characters, until another key or a second. # changes between
 * words, T9, small letters, capitals and digits. At most max characters. Returns 1 for the
 * left softkey, 0 if it was given up, which it asks about if something would be lost. */
enum
{
    TEXT_LINES = 1, /* it can have more than one */
    TEXT_WORDS = 2, /* begins with words, not letters */
    TEXT_PLAIN = 4, /* a name or a password for a server: no words at all */
    TEXT_SMS = 8,
    TEXT_KEPT = 16, /* what is there at the start is kept somewhere */
    TEXT_FILE = 32  /* a file's name: begins before its ending */
};

/* The suggestions, so that the chosen one can be seen. */
static void show_hits(const Writer *w)
{
    static const char *const spell = "abc...";
    int y = NG_H_PX - BOTTOM - 14, x = 3, all = w->n + (w->keys[0] != 0), first = 0, i, width;

    ng_rect(0, y, NG_W, 14, NG_PANEL);
    for (i = w->at, width = 0; i >= 0 && i < all; i--) {
        width += ng_cells(i < w->n ? w->hits[i].word : spell) * 6 + 8;
        if (width > NG_W && i < w->at) {
            break;
        }
        first = i;
    }
    for (i = first; i < all && x < NG_W; i++) {
        const char *s = i < w->n ? w->hits[i].word : spell;
        char word[WORD_MAX];

        if (w->n && i == w->at && i < w->n) {
            writer_word(w, word, 1);
            s = word;
        }
        width = ng_cells(s) * 6;
        if (i == w->at) {
            ng_rect(x - 2, y + 1, width + 4, 12, NG_SELECT);
        }
        ng_text(&ng_small, x, y + 2, NG_W - x, i == w->at ? NG_TEXT : NG_DIM, s);
        x += width + 8;
    }
}

static unsigned int text_sum(const char *s, unsigned int sum)
{
    while (*s) {
        sum = sum * 31 + (unsigned char)*s++;
    }
    return sum;
}

static int discard(void) { return sure("Discard it?", "No, go on writing", "Yes, discard it"); }

static int write_text(char *s, const char *ok, int max, int kind)
{
    static const char *const modes[] = { "Words", "T9", "abc", "ABC", "123" };
    Keyboard *k = kb_open(s, max, kind & TEXT_PLAIN, kind & TEXT_WORDS);
    unsigned int since = 0, sum = text_sum(s, 0);
    int result = -1;
    Writer *w;

    if (!k) {
        return 0;
    }
    w = &k->w;
    w->lines = kind & TEXT_LINES;
    if (kind & TEXT_FILE && strrchr(s, '.') > s) {
        kb_cursor(k, (int)(strrchr(s, '.') - s));
    }
    while (result < 0) {
        int n = (int)strlen(s), all = n + (int)strlen(k->tail), room = max - all, key;
        char t[24], word[WORD_MAX];

        if (kind & TEXT_SMS) { /* fewer with Cyrillic letters */
            GsmText gsm;

            strcpy(text, s);
            strlcat(text, k->tail, sizeof text);
            gsm_text(&gsm, text);
            room = gsm.room < room ? gsm.room : room;
        }
        w->max = n + (room > 0 ? room : 0);
        if (w->last >= 0 && ng_ms() - since >= 1000) {
            writer_rest(w);
        }
        writer_shown(w, word);
        snprintf(t, sizeof t, "%s %d", w->mode == WRITE_SMALL && !w->plain && writer_starts(w) ? "Abc" : modes[w->mode], room - (int)strlen(word));
        all += w->keys[0] != 0;
        frame(t, all && room >= 0 ? ok : "", "Back");
        strcpy(text, s);
        strlcat(text, word, sizeof text);
        n = (int)strlen(text);
        strlcat(text, k->tail, sizeof text);
        text_edit(TOP + 4, NG_H_PX - BOTTOM - 14, text, n, w->last < 0);
        if (w->n || w->keys[0]) {
            show_hits(w);
        } else if (way.what) {
            ng_text_mid(&ng_small, 0, NG_H_PX - BOTTOM - 14, NG_W, NG_DIM, way.what);
        }
        ng_show();
        key = ui_key(w->last < 0 ? -1 : 100);
        if (digit(key)) { /* with * and # */
            writer_key(w, digit(key));
            since = ng_ms();
        } else if ((key == KEY_LEFT || key == KEY_RIGHT) && w->n && (w->keys[0] || w->chosen || (key == KEY_RIGHT && !k->tail[0]))) {
            writer_key(w, key == KEY_LEFT ? WRITE_LEFT : WRITE_RIGHT);
        } else if (key == KEY_LEFT || key == KEY_RIGHT || key == KEY_UP || key == KEY_DOWN) {
            writer_key(w, WRITE_END);
            if (!w->spelling) {
                int column, line, at = (int)strlen(s);

                strcpy(text, s);
                strlcat(text, k->tail, sizeof text);
                line = text_place(text, at, &column);
                if (key == KEY_UP) {
                    at = line ? text_at(text, line - 1, column) : 0;
                } else {
                    at = key == KEY_DOWN ? text_at(text, line + 1, column) : at + (key == KEY_RIGHT ? 1 : -1);
                }
                kb_cursor(k, at);
            }
        } else if (key == NG_OK && by_words(w->mode)) {
            writer_key(w, WRITE_OK);
            n = (int)strlen(s);
            if (w->space && k->tail[0] == ' ') { /* there is one already */
                s[n - 1] = 0;
                kb_cursor(k, n);
            }
        } else if ((key == NG_LSOFT || key == NG_OK) && all) {
            writer_key(w, WRITE_END);
            result = w->spelling || room < 0 ? -1 : 1;
        } else if (key == NG_CLEAR) { /* never leaves, as it may be held for too long */
            writer_key(w, WRITE_CLEAR);
        } else if (is_back(key)) {
            int lost = kind & TEXT_KEPT ? w->keys[0] || text_sum(k->tail, text_sum(s, 0)) != sum : all;

            result = lost && !discard() ? -1 : 0;
        }
    }
    kb_cursor(k, max);
    kb_close(k);
    return result;
}

/* A number into to, which may have one already; ** makes a +. */
static int ask_number(char *to, const char *title, const char *ok, int from_contacts)
{
    for (;;) {
        int n = (int)strlen(to), key;

        frame(title, n ? ok : "", "Back");
        ng_rect(6, 84, NG_W - 12, 24, NG_PANEL);
        ng_text_mid(&ng_large, 8, 88, NG_W - 16, NG_TEXT, to);
        ng_text_mid(&ng_small, 0, 130, NG_W, NG_DIM, "** for +");
        if (from_contacts) {
            const char *name = n ? contact_name(to) : NULL;

            ng_text_mid(&ng_small, 0, 112, NG_W, NG_ACCENT, name ? name : "");
            ng_text_mid(&ng_small, 0, 144, NG_W, NG_DIM, "Up or down: contacts");
        }
        ng_show();
        key = ui_key(-1);
        if (key == KEY_NUMERIC_STAR && n == 1 && *to == '*') {
            *to = '+';
        } else if ((key == KEY_UP || key == KEY_DOWN) && from_contacts) {
            const Contact *c = pick_contact();

            if (c) {
                strlcpy(to, c->number, PH_DIGITS + 2);
            }
        } else if (digit(key) && n < PH_DIGITS) {
            to[n] = digit(key);
            to[n + 1] = 0;
        } else if ((key == NG_LSOFT || key == NG_OK || key == KEY_SEND) && n) {
            return 1;
        } else if (n && key == NG_CLEAR) {
            to[n - 1] = 0;
        } else if (leaves_number(key)) {
            return 0;
        }
    }
}

/* The card did not take it. */
static void not_kept(void)
{
    message("Memory card", store_mounted ? "The memory card cannot be written to. This is lost when the phone is switched off."
                                         : "There is no memory card. This is lost when the phone is switched off.");
}

/* After something was saved that the user has just changed */
static void kept(int r)
{
    if (r) {
        not_kept();
    }
}

/* The phone goes off or starts again: with all that is written on the card. */
static void (*before_off)(void); /* what a page still has to write */

static void go_down(int how)
{
    if (before_off) {
        before_off();
    }
    music_end();
    log_keep(1);
    store_writable(0);
    syscall(__NR_sync);
    reboot(how);
}

/*
 * Goes off before the battery is empty. Under Symbian Nokia's phone software does that, near
 * 3.4 V, by no longer feeding the watchdog, which Linux feeds itself here. Without this the
 * phone ran on to the 2.8 V of its hardware, and then did not start again, even with a charger,
 * until it had been on that for a while (issue #16). A moment below the limit is only a load.
 */
#define BATTERY_LEAST 2800  /* mV; less is no measurement: the phone would be off */
#define BATTERY_EMPTY 3400  /* mV */
#define BATTERY_FOR   25000 /* ms */

static void battery_look(void)
{
    static unsigned int since; /* 0: it is not below */
    Program *p;
    int mv;

    battery(&mv);
    if (mv < BATTERY_LEAST || mv >= BATTERY_EMPTY || charger == CHARGING) {
        since = 0;
        return;
    }
    if (!since) {
        since = ng_ms() | 1;
    }
    if (busy || ng_ms() - since < BATTERY_FOR) {
        return;
    }
    p = in_front();
    if (p) {
        put_away(p);
    }
    light_for(set.light);
    frame("Battery", "", "");
    text_box(TOP + 6, NG_TEXT, "The battery is empty. The phone switches off now.");
    ng_show();
    poll(NULL, 0, 5000);
    go_down(LINUX_REBOOT_CMD_POWER_OFF);
}

/* Asks for what c does not have yet, and adds it. */
static void new_contact(Contact *c)
{
    while (write_text(c->name, "Next", CONTACT_NAME, 0)) {
        if (ask_number(c->number, c->name, "Save", 0) && is_number(c->number)) {
            if (contact_add(c) < 0) {
                message("Contacts", "There is no room for another one.");
            } else if (contacts_save()) {
                not_kept();
            }
            return;
        }
    }
}

/* Writes a message and sends it; to: the number, or empty to ask for it. The text can be
 * one that was sent before. */
static void new_message(const char *to, const char *text_so_far)
{
    char s[SMS_TEXT + 1], number[PH_DIGITS + 2];
    char t[DATE_TEXT];
    unsigned int start;
    Date d;
    Sms *m;
    int i;

    if (*to && !is_number(to)) {
        message("Messages", "This sender has a name and no number: it cannot be answered.");
        return;
    }
    strlcpy(number, to, sizeof number);
    strlcpy(s, text_so_far, sizeof s);
    for (;;) {
        if (!write_text(s, *to ? "Send" : "Next", SMS_TEXT, TEXT_LINES | TEXT_WORDS | TEXT_SMS)) {
            return;
        }
        if (!*to && !ask_number(number, "To", "Send", contacts.n)) {
            continue; /* back to the text */
        }
        if (!registered()) {
            message("Not sent", "There is no network now.");
            continue;
        }
        if (sms_send(number, s)) {
            message("Not sent", sms.centre[0] ? "This cannot be sent." : "The SIM card has no number of a message centre.");
            continue;
        }
        frame("Messages", "", "");
        ng_icon((NG_W - 24) / 2, 60, ng_icon_mail, NG_ACCENT);
        ng_text_mid(&ng_small, 0, 96, NG_W, NG_TEXT, "Sending...");
        ng_show();
        for (start = ng_ms(); sms.state == SMS_SENDING && ng_ms() - start < 60000;) {
            ui_key(500);
        }
        if (sms.state == SMS_SENT) {
            break;
        }
        sms.state = SMS_IDLE;
        message("Not sent", "The network did not take the message.");
    }
    sms.state = SMS_IDLE;
    m = sms_new();
    strlcpy(m->number, number, sizeof m->number);
    strlcpy(m->text, s, sizeof m->text);
    m->sent = 1;
    if (clock_now(&d) && clock_dated(&d)) { /* "28.12. 15:20", as in those that come */
        date_text(&d, t);
        memcpy(m->time, t, 6);
        strlcpy(m->time + 6, t + 10, sizeof m->time - 6);
    }
    i = sms_save();
    frame("Messages", "", "");
    ng_icon((NG_W - 24) / 2, 60, ng_icon_mail, NG_ACCENT);
    ng_text_mid(&ng_small, 0, 96, NG_W, NG_TEXT, "Sent");
    ng_show();
    ui_key(1500);
    kept(i);
}

static void call_number(const char *number);

/* m is a copy: another message may have come in and moved them. */
static void message_delete(const Sms *m)
{
    int i;

    for (i = 0; i < sms.n && memcmp(&m->number, &sms.box[i].number, sizeof *m - 2); i++) {
    }
    if (i < sms.n) {
        sms_delete(i);
        kept(sms_save());
    }
}

/* One message. It is copied: another may come in and move them. */
static void show_message(int i)
{
    Sms m = sms.box[i];
    int top = 0, writes = is_number(m.number);

    if (sms.box[i].unread) {
        sms.box[i].unread = 0;
        sms_save();
    }
    for (;;) {
        const char *name = contact_name(m.number), *p = m.text;
        int key, lines = 0, rows, y = TOP + 37, n, adds = !name && writes;

        frame(m.sent ? "Sent message" : "Message", !writes ? "" : m.sent ? "Again"
                                                                         : "Reply",
              "Back");
        ng_text(&ng_large, 2, TOP + 4, NG_W - 4, NG_TEXT, name ? name : m.number);
        ng_text(&ng_small, 2, TOP + 21, 80, NG_DIM, m.sent && !m.time[0] ? "sent" : m.time);
        if (name) {
            ng_text(&ng_small, NG_W - 2 - (int)strlen(m.number) * 6, TOP + 21, NG_W, NG_DIM, m.number);
        }
        ng_rect(0, TOP + 33, NG_W, 1, NG_SELECT);
        rows = (NG_H_PX - BOTTOM - (adds ? 16 : 0) - y) / LINE;
        for (; *p; lines++) {
            const char *next = text_line(p, &n);

            if (lines >= top && lines < top + rows) {
                text_draw(y + (lines - top) * LINE, NG_TEXT, p, n);
            }
            p = next;
        }
        if (lines > rows) {
            ng_rect(NG_W - 2, y + rows * LINE * top / lines, 2, rows * LINE * rows / lines, NG_DIM);
        }
        if (adds) {
            ng_text_mid(&ng_small, 0, NG_H_PX - BOTTOM - 14, NG_W, NG_DIM, "*: add to contacts");
        }
        ng_show();
        key = ui_key(-1);
        if (key == KEY_UP || key == KEY_LEFT) {
            top -= key == KEY_UP ? 1 : rows - 1;
        } else if (key == KEY_DOWN || key == KEY_RIGHT) {
            top += key == KEY_DOWN ? 1 : rows - 1;
        } else if (is_ok(key) && writes) {
            new_message(m.number, m.sent ? m.text : "");
            return;
        } else if (key == KEY_SEND && writes) {
            call_number(m.number);
        } else if (key == KEY_NUMERIC_STAR && adds) {
            Contact c = { "", "" };

            strlcpy(c.number, m.number, sizeof c.number);
            new_contact(&c);
        } else if (key == NG_CLEAR) {
            if (sure_delete("Delete?")) {
                message_delete(&m);
                return;
            }
        } else if (is_back(key)) {
            return;
        }
        top = top > lines - rows ? lines - rows : top;
        top = top < 0 ? 0 : top;
    }
}

static void messages(void)
{
    static List l;
    int at = sms.n ? 1 : 0, i, k;

    sim_code();
    if (ph.code != PH_NO_CODE) {
        return;
    }
    for (;;) {
        int all = sms.all, came;

        l.n = 0;
        list_add(&l, "Write a message");
        for (i = 0; i < sms.n; i++) {
            const char *name = contact_name(sms.box[i].number);
            char t[NAME];

            k = snprintf(t, sizeof t, "%s%s ", sms.box[i].unread ? "* " : sms.box[i].sent ? "> "
                                                                                          : "  ",
                         name ? name : sms.box[i].number);
            if (k < (int)sizeof t) {
                strlcat(t, sms.box[i].text, sizeof t);
            }
            for (k = 0; t[k]; k++) {
                t[k] = t[k] == '\n' ? ' ' : t[k];
            }
            list_add(&l, t);
        }
        i = list_run_clear("Messages", &l, &at, "Open", 60000);
        came = sms.all - all;
        if (at && came) { /* stay on the same one */
            at += came;
            i = i > 0 ? i + came : i;
            if (at > sms.n) { /* it had to go, as there is room for so many */
                at = sms.n;
                continue;
            }
        }
        if (i == -1) {
            return;
        } else if (i == -3 && at) {
            Sms m = sms.box[at - 1];

            if (sure_delete("Delete?")) {
                message_delete(&m);
            }
        } else if (!i) {
            new_message("", "");
        } else if (i > 0) {
            show_message(i - 1);
        }
    }
}

/* --- contacts --- */

/* From a list, where there may be no telephone. */
static void call_number(const char *number)
{
    if (ph.fd < 0) {
        message("Phone", "There is no telephone here: the phone's own software does not run.");
        return;
    }
    sim_code();
    if (ph.code == PH_NO_CODE) {
        place_call(number);
    }
}

static void write_to(const char *number)
{
    if (ph.fd < 0) {
        message("Messages", "There is no telephone here: the phone's own software does not run.");
        return;
    }
    sim_code();
    if (ph.code == PH_NO_CODE) {
        new_message(number, "");
    }
}

/* 1 if it is gone */
static int contact_ask_delete(int i)
{
    if (!sure_delete("Delete?")) {
        return 0;
    }
    contact_delete(i);
    if (contacts_save()) {
        not_kept();
    }
    return 1;
}

static void show_contact(int i)
{
    static List l;
    int at = 0, k;

    for (;;) {
        Contact c = contacts.c[i];
        char t[NAME];

        l.n = 0;
        snprintf(t, sizeof t, "Call %s", c.number);
        list_add(&l, t);
        list_add(&l, "Write a message");
        list_add(&l, "Change the name");
        list_add(&l, "Change the number");
        list_add(&l, "Delete");
        way.calls = 1;
        k = list_run_clear(c.name, &l, &at, "Choose", 0);
        way.calls = 0;
        switch (k) {
        case -5:
        case 0:
            call_number(c.number);
            break;
        case 1:
            write_to(c.number);
            break;
        case 2:
            if (!write_text(c.name, "Save", CONTACT_NAME, TEXT_KEPT)) {
                break;
            }
            contact_delete(i);
            i = contact_add(&c); /* where its new name belongs */
            if (contacts_save()) {
                not_kept();
            }
            break;
        case 3:
            while (!(k = ask_number(c.number, c.name, "Save", 0)) && strcmp(c.number, contacts.c[i].number) && !discard()) {
            }
            if (!k || !is_number(c.number)) {
                break;
            }
            contacts.c[i] = c;
            if (contacts_save()) {
                not_kept();
            }
            break;
        case -3:
        case 4:
            if (contact_ask_delete(i)) {
                return;
            }
            break;
        default:
            return;
        }
    }
}

/* Puts a card's numbers among the contacts; counts them in n: new ones, those that were
 * there, and those without room. */
static void contact_card(const VCard *v, int *n)
{
    int i, k;

    for (i = 0; i < v->n; i++) {
        Contact c;

        vc_name_of(v, i, c.name);
        strlcpy(c.number, v->tel[i].number, sizeof c.number);
        if (!v->name[0]) {
            strlcpy(c.name, c.number, sizeof c.name);
        }
        if (!is_number(v->tel[i].number)) {
            continue;
        }
        for (k = 0; k < contacts.n && !(same_number(contacts.c[k].number, c.number) && !name_order(contacts.c[k].name, c.name)); k++) {
        }
        n[k < contacts.n ? 1 : contact_add(&c) < 0 ? 2
                                                   : 0]++;
    }
}

static void contacts_import(const char *path)
{
    static VCard v;
    char b[512], t[160], more[40] = "";
    int fd = open(path, O_RDONLY), n[3] = { 0, 0, 0 }, size, i;

    memset(&v, 0, sizeof v);
    while (fd >= 0 && (size = (int)read(fd, b, sizeof b)) > 0) {
        for (i = 0; i < size; i++) {
            if (vc_char(&v, (unsigned char)b[i])) {
                contact_card(&v, n);
            }
        }
    }
    if (vc_char(&v, -1)) {
        contact_card(&v, n);
    }
    if (fd >= 0) {
        close(fd);
    }
    if (n[0] && contacts_save()) {
        not_kept();
        return;
    }
    if (n[2]) {
        snprintf(more, sizeof more, " There is no room for %d.", n[2]);
    }
    snprintf(t, sizeof t, fd < 0 ? "This file cannot be read." : n[0] + n[1] + n[2] ? "Added: %d. Already there: %d.%s"
                                                                                    : "There is no telephone number in this file.",
             n[0], n[1], more);
    message("Contacts", t);
}

#define CONTACTS_VCF "/card/contacts.vcf"

static void contacts_export(void)
{
    static Store s;
    char t[VC_TEXT];
    int i;

    if (!access(CONTACTS_VCF, F_OK) && !sure("Replace file?", "No, keep it", "Yes, replace it")) {
        return;
    }
    if (store_begin(&s)) {
        message("Contacts", "The memory card cannot be written to.");
        return;
    }
    for (i = 0; i < contacts.n; i++) {
        vcard_text(t, contacts.c[i].name, contacts.c[i].number);
        store_text(&s, t);
    }
    if (store_end(&s, CONTACTS_VCF, NULL)) {
        message("Contacts", "The memory card is full or cannot be written to.");
        return;
    }
    snprintf(t, sizeof t, contacts.n == 1 ? "%d contact is in contacts.vcf now, on the memory card outside of all folders." : "%d contacts are in contacts.vcf now, on the memory card outside of all folders.", contacts.n);
    message("Contacts", t);
}

static int is_vcf(const char *name)
{
    int n = (int)strlen(name);

    return n > 4 && name[n - 4] == '.' && tolower((unsigned char)name[n - 3]) == 'v' && tolower((unsigned char)name[n - 2]) == 'c' && tolower((unsigned char)name[n - 1]) == 'f';
}

/* Import and export: the files are where they are easy to find from a PC */
static void contacts_files(void)
{
    static List l;
    DIR *d;
    struct dirent e, *p;
    int at = 0, i;

    for (;;) {
        l.n = 0;
        list_add(&l, "Save as contacts.vcf");
        d = opendir("/card");
        while (d && !readdir_r(d, &e, &p) && p) {
            if (is_vcf(e.d_name) && strlen(e.d_name) < NAME) {
                list_add(&l, e.d_name);
            }
        }
        if (d) {
            closedir(d);
        }
        if (l.n == 1) {
            list_add(&l, "(no .vcf file to add)");
        }
        i = list_run("Contacts", &l, &at, "Choose", 0);
        if (i < 0) {
            return;
        } else if (!i) {
            contacts_export();
        } else if (is_vcf(l.name[i])) {
            char path[8 + NAME];

            snprintf(path, sizeof path, "/card/%s", l.name[i]);
            if (sure(l.name[i], "No, do not add", "Yes, add its contacts")) {
                contacts_import(path);
            }
        }
    }
}

static void contact_list(void)
{
    static List l;
    int at = contacts.n ? 2 : 0, i;

    for (;;) {
        l.n = 0;
        list_add(&l, "Add a contact");
        list_add(&l, "VCF files");
        for (i = 0; i < contacts.n; i++) {
            list_add(&l, contacts.c[i].name);
        }
        way.calls = 1;
        i = list_run_clear("Contacts", &l, &at, "Open", 0);
        way.calls = 0;
        if (i == -5) {
            if (at > 1) {
                call_number(contacts.c[at - 2].number);
            }
        } else if (i == -3) {
            if (at > 1) {
                contact_ask_delete(at - 2);
            }
        } else if (i < 0) {
            return;
        } else if (i > 1) {
            show_contact(i - 2);
        } else if (i) {
            contacts_files();
        } else {
            Contact c = { "", "" };

            new_contact(&c);
        }
    }
}

/* --- the last calls --- */

/* c is a copy, as another call may have come in. 1 if it is gone. */
static int call_ask_delete(const Call *c)
{
    int i;

    if (!sure_delete("Delete?")) {
        return 0;
    }
    for (i = 0; i < calls.n && (c->kind != calls.c[i].kind || strcmp(c->time, calls.c[i].time) || strcmp(c->number, calls.c[i].number)); i++) {
    }
    if (i < calls.n) {
        memmove(calls.c + i, calls.c + i + 1, (size_t)(--calls.n - i) * sizeof calls.c[0]);
        kept(calls_save());
    }
    return 1;
}

/* What can be done with the one at i; 1 if the list is empty now. */
static int show_call(int i)
{
    enum
    {
        CALL,
        WRITE,
        ADD,
        DELETE,
        DELETE_ALL,
        NOTHING
    } what[NOTHING + 1];
    static List l;
    Call c = calls.c[i];
    int at = 0, k, some = c.number[0] != 0;
    char t[NAME], title[NAME];

    snprintf(title, sizeof title, "%s", c.kind == CALL_IN ? "Came in" : c.kind == CALL_OUT ? "Went out"
                                                                                           : "Missed");
    for (;;) {
        l.n = 0;
        if (some) {
            snprintf(t, sizeof t, "Call %s", c.number);
            what[l.n] = CALL;
            list_add(&l, t);
            what[l.n] = WRITE;
            list_add(&l, "Write a message");
            if (!contact_name(c.number)) {
                what[l.n] = ADD;
                list_add(&l, "Add to contacts");
            }
        }
        what[l.n] = DELETE;
        list_add(&l, "Delete this call");
        what[l.n] = DELETE_ALL;
        list_add(&l, "Delete all calls");
        if (c.time[0]) {
            snprintf(t, sizeof t, "(%s)", c.time);
            what[l.n] = NOTHING;
            list_add(&l, t);
        }
        way.calls = some;
        k = list_run_clear(title, &l, &at, "Choose", 0);
        way.calls = 0;
        if (k == -1) {
            return 0;
        }
        switch (k == -5 ? CALL : k == -3 ? DELETE
                                         : what[k]) {
        case CALL:
            call_number(c.number);
            return 0; /* it is the first in the list now */
        case WRITE:
            write_to(c.number);
            break;
        case ADD:
        {
            Contact new = { "", "" };

            strlcpy(new.number, c.number, sizeof new.number);
            new_contact(&new);
            at = 0;
            break;
        }
        case DELETE:
            if (call_ask_delete(&c)) {
                return !calls.n;
            }
            break;
        case DELETE_ALL:
            if (sure("Delete all?", "No, keep them", "Yes, delete them")) {
                calls.n = 0;
                kept(calls_save());
                return 1;
            }
            break;
        default:
            break;
        }
    }
}

static void call_list(void)
{
    static List l;
    int at = 0, i;

    for (;;) {
        int all = calls.all, came;
        char t[NAME];

        l.n = 0;
        for (i = 0; i < calls.n; i++) {
            call_line(&calls.c[i], t, sizeof t);
            list_add(&l, t);
        }
        way.calls = 1;
        i = list_run_clear("Calls", &l, &at, "Open", 60000);
        way.calls = 0;
        came = calls.all - all;
        if (came && l.n) { /* stay on the same one */
            at += came;
            i = i >= 0 ? i + came : i;
            if (at >= calls.n) { /* it had to go, as there is room for so many */
                at = 0;
                continue;
            }
        }
        if (i == -1 || (i >= 0 && show_call(i))) {
            return;
        } else if (i == -5 && calls.c[at].number[0]) {
            call_number(calls.c[at].number);
            at = 0;
        } else if (i == -3 && at < calls.n) {
            Call c = calls.c[at];

            call_ask_delete(&c);
        }
    }
}

/* --- files --- */

/* The names in a folder, after those that the list has. */
static void list_more(const char *path, List *l)
{
    DIR *d = opendir(path);
    struct dirent e, *p;

    if (!d) {
        return;
    }
    while (!readdir_r(d, &e, &p) && p) {
        if (strcmp(e.d_name, ".") && strcmp(e.d_name, "..")) {
            list_add(l, e.d_name);
        }
    }
    closedir(d);
}

/* As list_dir, folders first and each kind by name; order says which one in the folder an
 * item is, for fl_name(). */
static void list_sorted(const char *path, List *l, unsigned short *order)
{
    static char folder[ITEMS], whole[FL_PATH];
    DIR *d = opendir(path);
    struct dirent e, *p;
    int i, n = 0;

    l->n = 0;
    while (d && l->n < ITEMS && !readdir_r(d, &e, &p) && p) {
        struct stat st;
        char is;

        if (!strcmp(e.d_name, ".") || !strcmp(e.d_name, "..")) {
            continue;
        }
        strlcpy(whole, path, sizeof whole);
        strlcat(whole, e.d_name, sizeof whole);
        is = !stat(whole, &st) && S_ISDIR(st.st_mode);
        for (i = l->n++; i && (is > folder[i - 1] || (is == folder[i - 1] && later(l->name[i - 1], e.d_name))); i--) {
            memcpy(l->name[i], l->name[i - 1], NAME);
            folder[i] = folder[i - 1];
            order[i] = order[i - 1];
        }
        strlcpy(l->name[i], e.d_name, NAME);
        folder[i] = is;
        order[i] = (unsigned short)n++;
    }
    if (d) {
        closedir(d);
    }
}

static void list_dir(const char *path, List *l)
{
    l->n = 0;
    list_more(path, l);
}

static const char *files_doing;

/* While files are copied or deleted: shows how far it is, and Back stops it. */
static unsigned int files_shown;

static int files_step(void)
{
    const char *name = strrchr(fl.from, '/');
    char t[40];
    int key;

    if (ng_ms() - files_shown < 200) {
        return 0;
    }
    files_shown = ng_ms();
    frame(files_doing, "", "Cancel");
    ng_text(&ng_small, 8, 24, NG_W - 14, NG_TEXT, name ? name + 1 : "");
    snprintf(t, sizeof t, fl.kb ? "Files: %d, %d KB" : "Files: %d", fl.files, (int)fl.kb);
    ng_text(&ng_small, 8, 40, NG_W - 14, NG_DIM, t);
    ng_show();
    key = ui_key(0);
    if (key == UI_REDRAW) {
        store_writable(1); /* a message that came in ended that */
    }
    return is_back(key);
}

/* What came of it; the user has been told of an error */
static int files_do(const char *doing, int (*what)(int), int move)
{
    static const char *const said[] = {
        "", "There is already something of this name here.", "A folder cannot go into itself.", "The names are too long together.",
        "Cancelled.", "The memory card is full or cannot be written to.", "This does not work for all of it. The memory card may have errors."
    };
    int r;

    if (store_writable(1)) {
        message(doing, "The memory card cannot be written to.");
        return FL_FULL;
    }
    files_doing = doing;
    files_shown = ng_ms() - 200;
    fl.step = files_step;
    busy++;
    r = what(move);
    busy--;
    store_writable(0);
    if (r && r != FL_CANCEL) {
        message(doing, said[r]);
    }
    return r;
}

static int files_delete(int unused)
{
    (void)unused;
    return fl_delete();
}

/* Deletes the file or folder at path, if that is meant. */
static void files_ask_delete(const char *path)
{
    if (sure_delete(strrchr(path, '/') + 1)) {
        strlcpy(fl.from, path, sizeof fl.from);
        files_do("Delete", files_delete, 0);
    }
}

/* What the left softkey offers for the file or folder at path: 1 to copy it, 2 to
 * move it, once the place is chosen; 3 to give it another name; 4 for a new folder beside
 * it. An empty folder has no path to offer more for. */
static int files_options(const char *name, const char *path)
{
    static List l;
    int at = 0;

    l.n = 0;
    if (!path) {
        list_add(&l, "New folder");
        return list_run(name, &l, &at, "Choose", 0) < 0 ? 0 : 4;
    }
    list_add(&l, "Copy");
    list_add(&l, "Move");
    list_add(&l, "Rename");
    list_add(&l, "Delete");
    list_add(&l, "New folder");
    switch (list_run(name, &l, &at, "Choose", 0)) {
    case 0:
        return 1;
    case 1:
        return 2;
    case 2:
        return 3;
    case 3:
        files_ask_delete(path);
        break;
    case 4:
        return 4;
    default:
        break;
    }
    return 0;
}

/* --- pictures: image.h reads them --- */

typedef struct Picture
{
    Image m;
    int fd, stopped;
    int got, all; /* bytes of the file */
    unsigned int shown;
    const char *name;
} Picture;

static int is_picture(const char *name)
{
    return ends_in(name, ".bmp") || ends_in(name, ".png") || ends_in(name, ".jpg") || ends_in(name, ".jpeg") || ends_in(name, ".jpe");
}

static int picture_read(void *from, unsigned char *b, int max)
{
    Picture *p = (Picture *)from;
    int n;

    if (ng_ms() - p->shown >= 300) {
        frame(p->name, "", "Back");
        ng_text_mid(&ng_small, 0, 90, NG_W, NG_DIM, "Reading...");
        ng_rect(28, 106, 120, 6, NG_PANEL);
        ng_rect(28, 106, p->all > 0 ? p->got / 1024 * 120 / (p->all / 1024 + 1) : 0, 6, NG_ACCENT);
        ng_show();
        p->stopped |= is_back(ui_key(0));
        p->shown = ng_ms();
    }
    n = p->stopped ? 0 : (int)read(p->fd, b, (size_t)max);
    p->got += n > 0 ? n : 0;
    return n;
}

/* The picture on the whole screen: step is how many of its pixels go into one of the
 * screen, in 1/256; x and y are what is in the middle. The screen has 4 bits a colour,
 * so what is between two of them becomes a pattern. */
static void picture_draw(const Image *m, int step, int x, int y)
{
    static const unsigned char pattern[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
    int w, h, i, j, a, b, n = step > 640 ? 3 : step > 256 ? 2
                                                          : 1;
    int part = n == 3 ? 7282 : n == 2 ? 16384
                                      : 65536; /* 1 / (n * n) */

    image_shown(m, &w, &h);
    for (j = 0; j < NG_H_PX; j++) {
        for (i = 0; i < NG_W; i++) {
            int fx = x * 256 + (i - NG_W / 2) * step, fy = y * 256 + (j - NG_H_PX / 2) * step, r = 0, g = 0, c = 0, more = pattern[(j & 3) * 4 + (i & 3)];

            if (fx < 0 || fy < 0 || fx >> 8 >= w || fy >> 8 >= h) {
                ng_px[j * NG_W + i] = 0;
                continue;
            }
            for (b = 0; b < n; b++) {
                for (a = 0; a < n; a++) {
                    int px = (fx + (n > 1 ? a * step / n : 0)) >> 8, py = (fy + (n > 1 ? b * step / n : 0)) >> 8, v;

                    v = image_pixel(m, px < w ? px : w - 1, py < h ? py : h - 1);
                    r += v >> 11;
                    g += v >> 5 & 63;
                    c += v & 31;
                }
            }
            /* to 0 to 15 with 4 bits after the point, and up by the pattern */
            r = (int)((unsigned int)(r * part) >> 16) * 240 / 31 + more;
            g = (int)((unsigned int)(g * part) >> 16) * 240 / 63 + more;
            c = (int)((unsigned int)(c * part) >> 16) * 240 / 31 + more;
            ng_px[j * NG_W + i] = NG_RGB(r >> 4 << 8 | g >> 4 << 4 | c >> 4);
        }
    }
}

/* Reads one; what is wrong is in "error". NULL without the memory for it, which it says. */
static Picture *picture_open(const char *path, const char *title, const char **error)
{
    Picture *p = (Picture *)malloc(sizeof *p);
    struct stat st;

    *error = "This file cannot be read.";
    if (!p) {
        message(title, "There is not enough memory. End a program first: hold the menu key.");
        return NULL;
    }
    memset(p, 0, sizeof *p);
    p->m.read = picture_read;
    p->m.from = p;
    p->name = title;
    p->all = stat(path, &st) ? 0 : (int)st.st_size;
    p->fd = open(path, O_RDONLY);
    if (p->fd >= 0) {
        *error = image_load(&p->m);
        my_syscall6(__NR_arm_fadvise64_64, p->fd, POSIX_FADV_DONTNEED, 0, 0, 0, 0); /* not in the memory twice */
        close(p->fd);
    }
    return p;
}

static void picture_send(const char *path, const char *title, const char *to);
static void share_send(char kind, const char *path, const char *title);

/* Shows one, with its name; returns 1 or -1 for the next or the last one, if there are
 * more, and 0 to go back. With "deletes", C asks to delete it, and 0 is also for that. */
static int picture_view(const char *path, const char *title, int more, int deletes)
{
    const char *error;
    Picture *p = picture_open(path, title, &error);
    int w, h, x, y, whole, step, key, told = 1, result = 2;

    if (!p) {
        return 0;
    }
    if (error || p->stopped) {
        w = p->stopped;
        image_free(&p->m);
        free(p);
        if (!w) {
            do {
                frame(title, "", "Back");
                text_box(TOP + 6, NG_TEXT, error);
                ng_show();
                key = ui_key(-1);
                if (more && (key == KEY_LEFT || key == KEY_RIGHT)) {
                    return key == KEY_LEFT ? -1 : 1;
                }
                if (deletes && key == NG_CLEAR) {
                    files_ask_delete(path);
                    key = access(path, F_OK) ? NG_RSOFT : 0;
                }
            } while (!is_back(key));
        }
        return 0;
    }
    whole = step = x = y = 0;
    while (result == 2) {
        int to;

        image_shown(&p->m, &w, &h);
        if (!step) { /* all of it, but no pixel larger than it is */
            whole = w * 256 / NG_W > h * 256 / NG_H_PX ? w * 256 / NG_W : h * 256 / NG_H_PX;
            step = whole = whole > 256 ? whole + 1 : 256;
            x = w / 2;
            y = h / 2;
        }
        picture_draw(&p->m, step, x, y);
        if (told) { /* its name, until the next key */
            char b[32];

            snprintf(b, sizeof b, "%d x %d", p->m.width, p->m.height);
            ng_rect(0, NG_H_PX - 24, NG_W, 24, NG_BACK);
            ng_text(&ng_small, 4, NG_H_PX - 22, NG_W - 8, NG_TEXT, title);
            ng_text(&ng_small, 4, NG_H_PX - 11, NG_W - 8, NG_DIM, b);
            ng_text(&ng_small, NG_W - 82, NG_H_PX - 11, 82, NG_DIM, "0 turns, OK +");
            if (arena.wanted) {
                ng_rect(NG_W - 82, NG_H_PX - 22, 82, 10, NG_BACK);
                ng_text(&ng_small, NG_W - 82, NG_H_PX - 22, 82, NG_DIM, "Green: send");
            }
        }
        ng_show();
        key = ui_key(told ? 3000 : -1);
        told = key == NG_LSOFT ? !told : key == UI_REDRAW ? told
                                                          : 0;
        to = step * 60 / 256; /* a third of the screen */
        to = to ? to : 1;
        if (deletes && key == NG_CLEAR) {
            files_ask_delete(path);
            result = access(path, F_OK) ? 0 : 2;
        } else if (key == KEY_SEND && arena.wanted) {
            picture_send(path, title, NULL);
        } else if (is_back(key)) {
            result = 0;
        } else if (more && (key == KEY_NUMERIC_STAR || key == KEY_NUMERIC_POUND || (step == whole && (key == KEY_LEFT || key == KEY_RIGHT)))) {
            result = key == KEY_NUMERIC_STAR || key == KEY_LEFT ? -1 : 1;
        } else if (key == NG_OK || key == KEY_5) { /* closer, at last as it was */
            step = step <= 64 ? 0 : step / 2;
        } else if (key == KEY_0) { /* a quarter clockwise */
            p->m.turn = (p->m.turn + (p->m.mirror ? 3 : 1)) & 3;
            step = 0;
        } else if (key == KEY_LEFT || key == KEY_RIGHT) {
            x += key == KEY_LEFT ? -to : to;
        } else if (key == KEY_UP || key == KEY_DOWN) {
            y += key == KEY_UP ? -to : to;
        }
        if (step == whole) {
            x = w / 2;
            y = h / 2;
        }
        x = x < 0 ? 0 : x >= w ? w - 1
                               : x;
        y = y < 0 ? 0 : y >= h ? h - 1
                               : y;
    }
    image_free(&p->m);
    free(p);
    return result;
}

typedef struct Found
{
    List l;
    int path[ITEMS]; /* where in "paths" */
    int used;
    char paths[ITEMS * 128];
} Found;

static const char *found_path(const Found *all, int i) { return all->paths + all->path[i]; }

/* Which one has this path; -1: none */
static int found_at(const Found *all, const char *path)
{
    int i = all->l.n - 1;

    while (i >= 0 && strcmp(found_path(all, i), path)) {
        i--;
    }
    return i;
}

/* All of a kind in a folder of the card and in those in it, but not what belongs to games
 * and programs */
static void find_files(Found *all, char *path, int deep, int (*is)(const char *name))
{
    int n = (int)strlen(path);
    struct dirent e, *p;
    DIR *d = opendir(path);

    while (d && all->l.n < ITEMS && !readdir_r(d, &e, &p) && p) {
        struct stat st;

        if (e.d_name[0] == '.' || n + (int)strlen(e.d_name) + 2 > FL_PATH) {
            continue;
        }
        strcpy(path + n, "/");
        strcpy(path + n + 1, e.d_name);
        if (!stat(path, &st) && S_ISDIR(st.st_mode)) {
            if (deep < 5 && strcmp(path, "/card/System") && strcmp(path, "/card/system") && strcmp(path, "/card/ngboot") && strcmp(path, STORE "games")) {
                find_files(all, path, deep + 1, is);
            }
        } else if (is(e.d_name) && all->used + (int)strlen(path) < (int)sizeof all->paths) {
            all->path[all->l.n] = all->used;
            strcpy(all->paths + all->used, path);
            all->used += (int)strlen(path) + 1;
            list_add(&all->l, e.d_name);
        }
        path[n] = 0;
    }
    if (d) {
        closedir(d);
    }
}

/* Whether the name of the one at i comes after that of the other path */
static int found_after(const Found *all, int i, int path)
{
    const char *a = strrchr(found_path(all, i), '/'), *b = strrchr(all->paths + path, '/');

    while (*a && tolower((unsigned char)*a) == tolower((unsigned char)*b)) {
        a++;
        b++;
    }
    return tolower((unsigned char)*a) > tolower((unsigned char)*b);
}

/* By name, as a card has them in the order in which they were copied */
static void found_sort(Found *all)
{
    int gap, i, k;

    for (gap = all->l.n / 2; gap; gap /= 2) {
        for (i = gap; i < all->l.n; i++) {
            char name[NAME];
            int path = all->path[i];

            memcpy(name, all->l.name[i], NAME);
            for (k = i; k >= gap && found_after(all, k - gap, path); k -= gap) {
                memcpy(all->l.name[k], all->l.name[k - gap], NAME);
                all->path[k] = all->path[k - gap];
            }
            memcpy(all->l.name[k], name, NAME);
            all->path[k] = path;
        }
    }
}

/* All of a kind on the card, or NULL when there are none, which "none" explains */
static Found *find_all(const char *title, const char *none, int (*is)(const char *name))
{
    Found *all = (Found *)malloc(sizeof *all);
    char path[FL_PATH] = "/card";

    if (!all) {
        message(title, "There is not enough memory. End a program first: hold the menu key.");
        return NULL;
    }
    frame(title, "", "");
    ng_text_mid(&ng_small, 0, 96, NG_W, NG_DIM, "Looking...");
    ng_show();
    all->l.n = all->used = 0;
    find_files(all, path, 0, is);
    found_sort(all);
    if (!all->l.n) {
        message(title, none);
        free(all);
        return NULL;
    }
    return all;
}

/* The file at i is deleted: takes it out of the list. */
static void found_remove(Found *all, int i)
{
    for (all->l.n--; i < all->l.n; i++) {
        memcpy(all->l.name[i], all->l.name[i + 1], NAME);
        all->path[i] = all->path[i + 1];
    }
}

static void pictures(void)
{
    Found *all = find_all("Pictures", "There are no pictures on the memory card. Copy some to any folder of it but System: BMP, JPEG or PNG.", is_picture);
    int at = 0, i, go;

    while (all && all->l.n && (i = list_run_clear("Pictures", &all->l, &at, "Open", 0)) != -1) {
        if (i == -3) {
            files_ask_delete(found_path(all, at));
        }
        while (i >= 0 && (go = picture_view(found_path(all, at), all->l.name[at], all->l.n > 1, 1))) {
            at = (at + go + all->l.n) % all->l.n;
        }
        if (access(found_path(all, at), F_OK)) { /* C deleted it, here or there */
            found_remove(all, at);
            at -= at == all->l.n && at;
        }
    }
    free(all);
}

/* --- GNUBoy: the folder gnuboy has it --- */

static int is_gameboy(const char *name)
{
    return ends_in(name, ".gb") || ends_in(name, ".gbc");
}

static void gameboy_open(const char *path, const char *name)
{
    if (access(GNUBOY, F_OK)) {
        message("GNUBoy", "This needs the file nglinux/bin/gnuboy on the memory card. It is in nglinux.zip.");
        return;
    }
    run_with(name, GNUBOY, path);
}

/* The favourites: a line for each, with its path on the card. In "starred" are those of
 * the games that were found. */
#define GAMEBOY_STARS STORE "gnuboy/favourites.txt"
#define CARD_ROOT     "/card/"

#define JAVA_STARS STORE "java/favourites.txt"

static unsigned char starred[ITEMS];
static const char *stars_file; /* whose they are */

static int gameboy_find(const Found *all, const char *line)
{
    int i;

    for (i = 0; i < all->l.n && strcmp(found_path(all, i) + sizeof CARD_ROOT - 1, line); i++) {
    }
    return i;
}

static void stars_load(const Found *all, const char *from)
{
    static Store s;
    char line[FL_PATH];

    stars_file = from;
    memset(starred, 0, sizeof starred);
    if (!store_read(&s, stars_file)) {
        while (store_line(&s, line, sizeof line)) {
            int i = gameboy_find(all, line);

            if (i < all->l.n) {
                starred[i] = 1;
            }
        }
    }
}

/* One more or one less. Lines of games that are not there now stay. */
static void star_change(const Found *all, int which)
{
    static Store s, old;
    char line[FL_PATH];
    int i;

    starred[which] = !starred[which];
    i = store_begin(&s);
    if (!i) {
        mkdir(STORE "gnuboy", 0755);
        mkdir(STORE "java", 0755);
        for (i = 0; i < all->l.n; i++) {
            if (starred[i]) {
                store_text(&s, found_path(all, i) + sizeof CARD_ROOT - 1);
                store_text(&s, "\r\n");
            }
        }
        if (!store_read(&old, stars_file)) {
            while (store_line(&old, line, sizeof line)) {
                if (line[0] && gameboy_find(all, line) == all->l.n) {
                    store_text(&s, line);
                    store_text(&s, "\r\n");
                }
            }
        }
        s.bad |= store_broken; /* not all of the old lines */
        i = store_end(&s, stars_file, NULL);
    }
    if (i) {
        starred[which] = !starred[which];
    }
    kept(i);
}

/* C: asks whether to delete the game at i. What it saved stays, in nglinux/gnuboy or java. */
static void gameboy_delete(Found *all, int i)
{
    files_ask_delete(found_path(all, i));
    if (access(found_path(all, i), F_OK)) {
        if (starred[i]) {
            star_change(all, i);
        }
        memmove(starred + i, starred + i + 1, (size_t)(all->l.n - i - 1));
        found_remove(all, i);
    }
}

/* Those for the Game Boy (0), for the Color (1), or the favourites of both (2): "l" has
 * their names, "which" their places and "marks" whether they have a star */
static void gameboy_kind(const Found *all, int kind, List *l, int *which, unsigned char *marks)
{
    int i;

    l->n = 0;
    for (i = 0; i < all->l.n; i++) {
        if (kind == 2 ? starred[i] : ends_in(found_path(all, i), ".gbc") == kind) {
            marks[l->n] = starred[i];
            which[l->n] = i;
            list_add(l, all->l.name[i]);
        }
    }
}

/* As list_run_clear(), with the stars */
static int gameboy_choose(const char *title, const List *l, int *at, const char *ok, const unsigned char *marks)
{
    int i;

    way.stars = marks;
    i = list_run_clear(title, l, at, ok, 0);
    way.stars = NULL;
    return i;
}

static int gameboy_colors(const Found *all)
{
    int i, n = 0;

    for (i = 0; i < all->l.n; i++) {
        n += ends_in(found_path(all, i), ".gbc");
    }
    return n;
}

/* After a game its list comes again: last is the path of that one, and list is -1 for the first
 * page or the kind. 1 if one was started. */
static int gameboy_list(char *last, int *list)
{
    static List l;
    static int which[ITEMS];
    static unsigned char marks[ITEMS + 2];
    Found *all = find_all("GNUBoy", "There are no Game Boy games on the memory card. Copy some to any folder of it but System: .gb or .gbc files.", is_gameboy);
    int first = 0, at, colors, stars, kind, i, is;

    if (!all) {
        return 0;
    }
    stars_load(all, GAMEBOY_STARS);
    is = found_at(all, last);
    while (all->l.n) {
        colors = gameboy_colors(all);
        kind = colors > 0;
        gameboy_kind(all, 2, &l, which, marks);
        stars = l.n;
        i = -1;
        if (is >= 0 && *list >= 0) {
            kind = *list;
            first = stars + (kind && colors < all->l.n);
        } else if (stars || (colors && colors < all->l.n)) { /* the favourites, and then a line for each kind */
            int kinds[2], n = 0;
            char b[NAME];

            if (l.n > ITEMS - 2) { /* room for these two */
                l.n = stars = ITEMS - 2;
            }
            if (colors < all->l.n) {
                snprintf(b, sizeof b, "Game Boy (%d)", all->l.n - colors);
                marks[l.n] = 0;
                list_add(&l, b);
                kinds[n++] = 0;
            }
            if (colors) {
                snprintf(b, sizeof b, "Game Boy Color (%d)", colors);
                marks[l.n] = 0;
                list_add(&l, b);
                kinds[n++] = 1;
            }
            for (at = 0; is >= 0 && at < stars; at++) {
                first = which[at] == is ? at : first;
            }
            is = -1;
            first = first < l.n ? first : l.n - 1;
            i = gameboy_choose("GNUBoy", &l, &first, "Open", marks);
            if (i == -7 || i == -6 || i == -3) {
                if (first < stars && i == -7) {
                    share_send('g', found_path(all, which[first]), all->l.name[which[first]]);
                } else if (first < stars && i == -6) {
                    star_change(all, which[first]);
                } else if (first < stars) {
                    gameboy_delete(all, which[first]);
                }
                continue;
            }
            if (i < 0) {
                break;
            }
            if (i >= stars) {
                kind = kinds[i - stars];
                i = -1;
            }
            *list = -1;
        }
        if (i < 0) {
            at = 0;
            *list = kind;
            do {
                gameboy_kind(all, kind, &l, which, marks);
                if (!l.n) { /* the last one was deleted */
                    break;
                }
                for (i = 0; is >= 0 && i < l.n; i++) {
                    at = which[i] == is ? i : at;
                }
                is = -1;
                at = at < l.n ? at : l.n - 1;
                i = gameboy_choose(stars || (colors && colors < all->l.n) ? kind ? "Game Boy Color" : "Game Boy" : "GNUBoy", &l, &at, "Start", marks);
                if (i == -7) {
                    share_send('g', found_path(all, which[at]), all->l.name[which[at]]);
                } else if (i == -6) {
                    star_change(all, which[at]);
                } else if (i == -3) {
                    gameboy_delete(all, which[at]);
                    colors = gameboy_colors(all);
                }
            } while (i == -7 || i == -6 || i == -3);
            if (!l.n) {
                continue;
            }
        }
        if (i >= 0) {
            char name[NAME];

            strlcpy(last, found_path(all, which[i]), FL_PATH);
            strlcpy(name, l.name[i], sizeof name);
            free(all); /* the game can need the memory */
            gameboy_open(last, name);
            return 1;
        }
        if (!colors || colors == all->l.n) { /* one kind: this list was the first page, unless there are favourites now */
            for (i = 0; i < all->l.n && !starred[i]; i++) {
            }
            if (i == all->l.n) {
                break;
            }
        }
    }
    free(all);
    return 0;
}

static void gameboy(void)
{
    char last[FL_PATH] = "";
    int list = -1;

    while (gameboy_list(last, &list) && !leaving) {
    }
}

/* --- songs: Files opens them, in the music player --- */

static void song_open(const char *path, const char *name)
{
    int i;

    if (!music_there()) {
        message(name, "This phone has no part that plays music."); /* a QD */
    } else if (strncmp(path, "/card/", 6)) {
        message(name, "Only songs on the memory card can be played.");
    } else if (music_begin()) {
        message(name, "Not enough memory.");
    } else if ((i = music_number(path)) < 0) {
        message(name, "The names of this song and its folders are too long.");
    } else {
        music_wish('p', i);
        listen_to(-1);
    }
}

/* --- games in Java: Files opens them --- */

#define NANOJAVA STORE "bin/nanojava"

static int is_java(const char *name) { return ends_in(name, ".jar"); }

static void java_open(const char *path, const char *name)
{
    if (access(NANOJAVA, F_OK)) {
        message("Java", "This needs the file nglinux/bin/nanojava on the memory card. It is in nglinux.zip.");
        return;
    }
    run_with(name, NANOJAVA, path);
}

/* Java, in Apps: the games on the card, the favourites first */
static int java_list(char *last)
{
    static List l;
    static int which[ITEMS];
    static unsigned char marks[ITEMS];
    Found *all = find_all("Java", "There are no Java games on the memory card. Copy some to any folder of it but System: .jar files for phones (MIDP).", is_java);
    int at = 0, i, stars, is = -1;

    if (!all) {
        return 0;
    }
    stars_load(all, JAVA_STARS);
    is = found_at(all, last);
    while (all->l.n) {
        l.n = 0;
        for (stars = 1; stars >= 0; stars--) {
            for (i = 0; i < all->l.n; i++) {
                if (starred[i] == stars) {
                    at = i == is ? l.n : at; /* the same game as before */
                    marks[l.n] = (unsigned char)stars;
                    which[l.n] = i;
                    list_add(&l, all->l.name[i]);
                }
            }
        }
        at = at < l.n ? at : l.n - 1;
        i = gameboy_choose("Java", &l, &at, "Play", marks);
        if (i == -1) {
            break;
        }
        is = which[at];
        if (i == -7) {
            share_send('j', found_path(all, is), all->l.name[is]);
        } else if (i == -6) {
            star_change(all, is);
        } else if (i == -3) {
            gameboy_delete(all, is);
            is = -1;
        } else if (i >= 0) {
            char name[NAME];

            strlcpy(last, found_path(all, is), FL_PATH);
            strlcpy(name, all->l.name[is], sizeof name);
            free(all); /* the game can need the memory */
            java_open(last, name);
            return 1;
        }
    }
    free(all);
    return 0;
}

static void java(void)
{
    char last[FL_PATH] = "";

    while (java_list(last) && !leaving) { /* after a game its list comes again */
    }
}

/* On the card every file may be started, so its beginning says what it is. */
static int is_program(const char *path)
{
    char b[5];

    return read_file(path, b, sizeof b) == 4 && (!memcmp(b, "\177ELF", 4) || !memcmp(b, "#!", 2));
}

/* --- SIS files: sis.h installs them --- */

static int is_sis(const char *name)
{
    return ends_in(name, ".sis");
}

static int sis_shows(char *s, int question)
{
    int r;

    strlcpy(text, s, sizeof text);
    view("Installation");
    r = !question || sure("Go on?", "No", "Yes");
    store_writable(1); /* a message that came in ended that */
    return r;
}

static int sis_asks(const char *name)
{
    int r = !sure(name, "Install this part", "Leave it out");

    store_writable(1);
    return r;
}

static int sis_step(const char *file, unsigned int kb)
{
    static unsigned int last;
    char t[40];
    int key;

    if (ng_ms() - last < 300) {
        return 0;
    }
    last = ng_ms();
    frame("Installation", "", "Cancel");
    strlcpy(t, file, sizeof t);
    if (ends_in(t, SIS_FRESH)) {
        t[strlen(t) - sizeof SIS_FRESH + 1] = 0;
    }
    ng_text(&ng_small, 8, 24, NG_W - 14, NG_TEXT, t);
    snprintf(t, sizeof t, "%d KB", (int)kb);
    ng_text(&ng_small, 8, 40, NG_W - 14, NG_DIM, t);
    ng_show();
    key = ui_key(0);
    if (key == UI_REDRAW) {
        store_writable(1);
    }
    return is_back(key);
}

static void sis_file_open(const char *path, const char *title)
{
    static const char *const said[] = {
        "", "Cancelled.", "This is no SIS file for Symbian OS 6 to 8.", "This is for newer phones, with Symbian 9.", "This file is damaged. Copy it again.",
        "The memory card is full or cannot be written to.", "The memory card cannot be written to. It may have errors.", "There is not enough memory. End a program first: hold the menu key."
    };
    static Sis s;
    static char t[200];
    struct stat st;
    int there, i;

    memset(&s, 0, sizeof s);
    s.phone = is_qd() ? 0x101fb2b1 : 0x101f8c19;
    s.text = sis_shows;
    s.option = sis_asks;
    s.step = sis_step;
    s.fd = open(path, O_RDONLY);
    if (s.fd < 0) {
        message(title, "This file cannot be read.");
        return;
    }
    if (sis_open(&s)) {
        close(s.fd);
        message(title, said[s.error]);
        return;
    }
    game_path(s.folder, sizeof s.folder, s.name);
    there = !stat(s.folder, &st);
    snprintf(t, sizeof t, "%s/", s.folder);
    for (i = 0; i < 8; i++) {
        if (there && programs[i].pid && !strncmp(programs[i].what, t, strlen(t))) {
            close(s.fd);
            message(s.name, "This program is running. End it first: hold the menu key.");
            return;
        }
    }
    snprintf(t, sizeof t, "%s %d.%d", s.name, s.major, s.minor);
    if (!sure(t, "No, do not install", there ? "Yes, install it again" : "Yes, install it")) {
        close(s.fd);
        return;
    }
    if (store_writable(1)) {
        close(s.fd);
        message(s.name, "The memory card cannot be written to.");
        return;
    }
    busy++;
    mkdir(GAMES, 0755);
    mkdir(s.folder, 0755);
    sis_install(&s);
    if (s.error && !there) { /* nothing is left of it */
        store_writable(1);
        strlcpy(fl.from, s.folder, sizeof fl.from);
        fl.step = NULL;
        fl_delete();
    }
    busy--;
    close(s.fd);
    store_writable(0);
    if (s.error) {
        message(s.name, said[s.error]);
        return;
    }
    snprintf(t, sizeof t, "Installed: %s is in Symbian now, where C deletes it. Its files are in nglinux/games on the memory card.", s.name);
    message(s.name, t);
}

/* What was typed as a file's name on the card, whose names come in Latin-1. 0 if it
 * cannot be one. */
static int file_name(char *to, int max, const char *s)
{
    char *begin = to;

    while (*s == ' ') {
        s++;
    }
    while (*s) {
        unsigned int u = letter_next(&s);

        if (u < 32 || u > 255 || strchr("\\/:*?\"<>|", (int)u) || to - begin + 1 >= max) {
            return 0;
        }
        *to++ = (char)u;
    }
    while (to > begin && (to[-1] == ' ' || to[-1] == '.')) { /* FAT leaves these out */
        to--;
    }
    *to = 0;
    return to > begin;
}

/* fl.from to fl.to, in the same folder. By way of a third name, as the card takes names
 * that differ only in capitals for the same. */
static int files_rename(int unused)
{
    static char other[FL_PATH];
    struct stat a, b;

    (void)unused;
    if (stat(fl.from, &a)) {
        return FL_FAILED;
    }
    if (!stat(fl.to, &b) && a.st_ino != b.st_ino) {
        return FL_THERE;
    }
    strcpy(other, fl.from);
    strrchr(other, '/')[1] = 0;
    if (strlcat(other, "rename.tmp", sizeof other) >= sizeof other) {
        return FL_LONG;
    }
    if (!access(other, F_OK)) {
        return FL_THERE;
    }
    if (fl_rename(fl.from, other)) {
        return FL_FAILED;
    }
    if (fl_rename(other, fl.to)) {
        fl_rename(other, fl.from);
        return FL_FAILED;
    }
    return FL_OK;
}

/* GNUBoy finds what a game saved by the game's name. */
static void gameboy_rename(const char *from, const char *to)
{
    static const char *const endings[] = { ".sav", ".000" /* the moment that was kept */ };
    int i;

    for (i = 0; i < 2; i++) {
        strcpy(fl.from, STORE "gnuboy/");
        strcpy(fl.to, fl.from);
        strlcat(fl.from, from, sizeof fl.from);
        strlcat(fl.to, to, sizeof fl.to);
        strcpy(strrchr(fl.from, '.'), endings[i]);
        strcpy(strrchr(fl.to, '.'), endings[i]);
        if (strcmp(fl.from, fl.to) && !access(fl.from, F_OK)) {
            files_do("Rename", files_rename, 0);
        }
    }
}

#define BAD_NAME "A name cannot have any of \\ / : * ? \" < > | or letters the memory card does not know."

/* Asks for another name for the file or folder at path; "now" gets the one it has then. */
static void files_ask_name(const char *path, char *now, int max)
{
    static char typed[256], name[256];
    const char *old = strrchr(path, '/') + 1;
    struct stat st;
    int n = (int)(old - path), folder = !stat(path, &st) && S_ISDIR(st.st_mode);

    strlcpy(now, old, max);
    strlcpy(typed, old, sizeof typed);
    text_from_utf8(typed);
    while (write_text(typed, "Rename", 120, TEXT_PLAIN | TEXT_KEPT | (folder ? 0 : TEXT_FILE))) {
        if (!file_name(name, sizeof name, typed)) {
            message("Rename", BAD_NAME);
            continue;
        }
        if (!strcmp(name, old)) {
            return;
        }
        if (n + (int)strlen(name) >= FL_PATH) {
            message("Rename", "The names are too long together.");
            continue;
        }
        strcpy(fl.from, path);
        strcpy(fl.to, path);
        strcpy(fl.to + n, name);
        switch (files_do("Rename", files_rename, 0)) {
        case FL_OK:
            strlcpy(now, name, max);
            if (!folder && is_gameboy(old) && is_gameboy(name)) {
                gameboy_rename(old, name);
            }
            return;
        case FL_THERE:
            continue;
        default:
            return;
        }
    }
}

static int files_folder(int unused)
{
    (void)unused;
    if (!access(fl.to, F_OK)) {
        return FL_THERE;
    }
    return mkdir(fl.to, 0755) ? FL_FULL : FL_OK;
}

/* Asks for the name of a new folder in the one at path, which ends in /; "now" gets it. */
static void files_new_folder(const char *path, char *now, int max)
{
    static char typed[256], name[256];

    typed[0] = 0;
    while (write_text(typed, "Create", 120, TEXT_PLAIN)) {
        int r;

        if (!file_name(name, sizeof name, typed)) {
            message("New folder", BAD_NAME);
            continue;
        }
        if (strlen(path) + strlen(name) + 1 >= FL_PATH) {
            message("New folder", "The names are too long together.");
            continue;
        }
        strcpy(fl.to, path);
        strlcat(fl.to, name, sizeof fl.to);
        r = files_do("New folder", files_folder, 0);
        if (r == FL_OK) {
            strlcpy(now, name, max);
        }
        if (r != FL_THERE) {
            return;
        }
    }
}

static void files(void)
{
    static List l;
    static char path[FL_PATH], source[FL_PATH], from[NAME]; /* the last: the folder that was left */
    static unsigned short order[ITEMS];
    int at = 0, i, take = 0; /* source is to be 1 copied, 2 moved */

    strcpy(path, "/");
    for (;;) {
        struct stat st;
        char name[256];
        int n = (int)strlen(path), card = store_mounted && !strncmp(path, "/card/", 6);

        list_sorted(path, &l, order);
        for (i = 0; from[0] && i < l.n; i++) {
            at = strcmp(l.name[i], from) ? at : i;
        }
        from[0] = 0;
        /* Only the card can be changed: the rest is in memory until the next start */
        way.left = !card ? (take ? "" : NULL) : take == 1 ? "Copy here"
                                            : take        ? "Move here"
                                                          : "Options";
        way.clear_ends = take || (card && l.n);
        i = list_run(path, &l, &at, "Open", 0);
        way.left = NULL;
        way.clear_ends = 0;
        if (i == -3 && take) { /* C: neither copy nor move */
            take = 0;
            continue;
        }
        if (i == -4 && take) {
            strcpy(fl.from, source);
            strcpy(fl.to, path);
            fl.to[n - 1] = 0;
            if (fl_add(fl.to, strrchr(source, '/') + 1) >= 0) {
                files_do(take == 1 ? "Copy" : "Move", fl_paste, take == 2);
            }
            take = 0;
            continue;
        }
        if (i == -4 || i == -3) {
            if (at < l.n && fl_name(path, order[at], name, sizeof name) && n + (int)strlen(name) < (int)sizeof path) {
                strlcat(path, name, sizeof path);
                if (i == -3) {
                    files_ask_delete(path);
                } else {
                    take = files_options(l.name[at], path);
                }
                if (take == 3) {
                    take = 0;
                    files_ask_name(path, from, sizeof from);
                }
                strcpy(source, path);
                path[n] = 0;
            } else if (i == -4 && !l.n) {
                take = files_options("Options", NULL);
            }
            if (take == 4) {
                take = 0;
                files_new_folder(path, from, sizeof from);
            }
            continue;
        }
        if (i < 0) {
            if (n == 1) {
                return;
            }
            path[n - 1] = 0; /* up: cut "name/" */
            strlcpy(from, strrchr(path, '/') + 1, sizeof from);
            strrchr(path, '/')[1] = 0;
            at = 0;
            continue;
        }
        if (!fl_name(path, order[i], name, sizeof name) || n + (int)strlen(name) + 2 > (int)sizeof path) {
            continue;
        }
        strlcat(path, name, sizeof path); /* the list can have it cut */
        if (!stat(path, &st) && S_ISDIR(st.st_mode)) {
            strlcat(path, "/", sizeof path);
            at = 0;
            continue;
        }
        if (!stat(path, &st) && S_ISREG(st.st_mode) && st.st_mode & 0111 && is_program(path)) {
            run_with(l.name[i], path, NULL);
        } else if (S_ISREG(st.st_mode) && is_picture(path)) {
            picture_view(path, l.name[i], 0, 0);
        } else if (S_ISREG(st.st_mode) && is_sis(path)) {
            sis_file_open(path, l.name[i]);
        } else if (S_ISREG(st.st_mode) && is_gameboy(path)) {
            gameboy_open(path, l.name[i]);
        } else if (S_ISREG(st.st_mode) && is_java(path)) {
            java_open(path, l.name[i]);
        } else if (S_ISREG(st.st_mode) && music_is(path)) {
            song_open(path, l.name[i]);
        } else if (S_ISREG(st.st_mode) && is_vcf(path)) {
            if (sure(l.name[i], "No, do not add", "Yes, add its contacts")) {
                contacts_import(path);
            }
        } else if (S_ISREG(st.st_mode)) {
            if (read_file(path, text, sizeof text) < 0) {
                strlcpy(text, "This file cannot be read.", sizeof text);
            }
            view(l.name[i]);
        } else {
            message(l.name[i], "This is a device, not a file with text.");
        }
        path[n] = 0;
    }
}

/* --- system, tasks, log, power --- */

static void bar(int y, const char *name, int part, int all, const char *unit)
{
    char b[40];

    ng_text(&ng_small, 8, y, 80, NG_DIM, name);
    snprintf(b, sizeof b, "%d of %d %s", part, all, unit);
    ng_text(&ng_small, NG_W - 8 - (int)strlen(b) * 6, y, 120, NG_TEXT, b);
    ng_rect(8, y + 12, NG_W - 16, 6, NG_PANEL);
    ng_rect(8, y + 12, all ? (NG_W - 16) * part / all : 0, 6, NG_ACCENT);
}

/* Time the processor worked and all time since the start, in 1/100 s. */
static void cpu_time(unsigned int *busy, unsigned int *all)
{
    static char b[2048];
    const char *p = b;
    int i;

    read_file("/proc/stat", b, sizeof b);
    *busy = *all = 0;
    for (i = 0; i < 8; i++) {
        unsigned int v;

        while (*p && *p != ' ') {
            p++;
        }
        while (*p == ' ') {
            p++;
        }
        v = (unsigned int)atoi(p);
        *all += v;
        *busy += i == 3 || i == 4 ? 0 : v; /* idle, waiting */
    }
}

static void row(int y, const char *name, const char *value)
{
    ng_text(&ng_small, 8, y, 60, NG_DIM, name);
    ng_text(&ng_small, 62, y, NG_W - 62, NG_TEXT, value);
}

static void kernel_log(void);

static void processes(void);

static void update_page(void);
static void bluetooth(void);

static void system_more(void)
{
    static List l;
    int at = 0, i;

    for (;;) {
        l.n = 0;
        list_add(&l, "Bluetooth");
        list_add(&l, "Processes");
        list_add(&l, "Log");
        list_add(&l, "Update PhantomOS");
        i = list_run("System", &l, &at, "Open", 0);
        if (i < 0) {
            return;
        }
        if (i == 3) {
            update_page();
        } else if (i == 0) {
            bluetooth();
        } else if (i == 2) {
            kernel_log();
        } else {
            processes();
        }
    }
}

static void system_info(void)
{
    static char b[2048];
    unsigned int busy, all, was_busy, was_all;
    struct utsname u;

    uname(&u);
    cpu_time(&was_busy, &was_all);
    for (;;) {
        int total, key, percent, x;

        read_file("/proc/meminfo", b, sizeof b);
        total = meminfo(b, "MemTotal");
        cpu_time(&busy, &all);
        percent = all > was_all ? (int)((busy - was_busy) * 100 / (all - was_all)) : 0;
        was_busy = busy;
        was_all = all;
        frame("System", "Options", "Back");
        x = ng_text(&ng_large, 8, 24, NG_W, NG_TEXT, "Nokia ");
        x = ng_text(&ng_large, x, 24, NG_W, NG_RED, "N");
        ng_text(&ng_large, x, 24, NG_W, NG_TEXT, "-Gage");
        bar(48, "Memory", total - meminfo(b, "MemAvailable"), total, "KB");
        bar(76, "Processor", percent, 100, "%");
        ng_text(&ng_small, 8, 100, 60, NG_DIM, "PhantomOS"); /* the name needs more room */
        ng_text(&ng_small, 68, 100, NG_W - 68, NG_TEXT, PHANTOMOS_VERSION);
        row(113, u.sysname, u.release);
        row(126, "Machine", u.machine);
        row(139, "Chip", "ARM915T, 104 MHz");
        x = battery(&total);
        if (x >= 0) {
            char takes[16];
            int n = snprintf(b, sizeof b, total ? "%d of 7, %d.%d%d V" : "%d of 7", x, total / 1000, total / 100 % 10, total / 10 % 10);

            if (!total && read_file("/sys/module/uem/parameters/milliamperes", takes, sizeof takes) > 0) {
                snprintf(b + n, sizeof b - (size_t)n, ", %d mA", atoi(takes)); /* below 0 it is charged */
            }
            row(152, "Battery", b);
            row(165, "Charger", charger == CHARGING ? "charging" : charger == CHARGED    ? "battery full"
                                                               : charger == NOT_CHARGING ? "does not charge"
                                                                                         : "not connected");
        }
        uptime(b, sizeof b);
        row(178, "Running", b);
        ng_show();
        key = ui_tick();
        if (is_back(key)) {
            return;
        }
        if (is_ok(key)) {
            system_more();
        }
    }
}

/* The list that the menu key opens: the programs that run, and the menu. C ends
 * one. */
static void tasks(void)
{
    static List l;
    Program *which[8], *p;
    int at = 0, i, n, status, sounds;

    no_tasks++;
    chosen = NULL;
    do {
        l.n = n = 0;
        for (p = programs; p < programs + 8; p++) {
            if (p->pid && waitpid(p->pid, &status, WNOHANG) == p->pid) { /* there was no memory left */
                gone(p);
            }
            if (p->pid) {
                which[n++] = p;
                list_add(&l, p->name);
            }
        }
        sounds = music_process > 0 && music->state != MUSIC_STOPPED; /* in the background, or paused */
        if (sounds) {
            list_add(&l, music->state == MUSIC_RADIO ? "Radio" : "Music");
        }
        list_add(&l, "Menu");
        way.clear_ends = 1;
        i = list_run("Tasks", &l, &at, "Open", 0);
        way.clear_ends = 0;
        if (i == -3 && at < n) {
            if (sure("End it?", "No, let it run", "Yes, end it") && which[at]->pid) {
                kill(which[at]->pid, SIGKILL);
                waitpid(which[at]->pid, &status, 0);
                gone(which[at]);
            }
        } else if (i == -3 && at == n && sounds) {
            if (sure("Stop it?", "No, let it play", "Yes, stop it")) {
                music_wish('s', 0);
                for (i = 0; i < 20 && music->state != MUSIC_STOPPED; i++) {
                    poll(NULL, 0, 50);
                }
                i = -3;
            }
        } else if (i == n && sounds) {
            if (!listening) {
                listen_to(0);
            }
        } else if (i >= 0) {
            chosen = i < n ? which[i] : MENU;
        }
    } while (i == -3);
    no_tasks--;
}

static void processes(void)
{
    static List all, l;
    int at = 0, i;

    no_tasks++;
    for (;;) {
        list_dir("/proc", &all);
        l.n = 0;
        for (i = 0; i < all.n; i++) {
            char path[64], b[256], *name, *end;

            if (all.name[i][0] < '0' || all.name[i][0] > '9') {
                continue;
            }
            snprintf(path, sizeof path, "/proc/%s/statm", all.name[i]);
            if (read_file(path, b, sizeof b) <= 0 || b[0] == '0') {
                continue; /* the kernel's own: no memory of its own */
            }
            snprintf(path, sizeof path, "/proc/%s/stat", all.name[i]);
            read_file(path, b, sizeof b);
            name = strchr(b, '(');
            end = strrchr(b, ')');
            if (name && end) {
                char s[NAME];

                *end = 0;
                snprintf(s, sizeof s, "%s  %s", all.name[i], name + 1);
                list_add(&l, s);
            }
        }
        i = list_run_clear("Processes", &l, &at, "End", lit() ? 2000 : 30000);
        if (i == -1) {
            no_tasks--;
            return;
        }
        if ((i >= 0 || i == -3) && at < l.n) { /* C, too */
            int pid = atoi(l.name[at]);

            if (pid == 1 || pid == getpid()) {
                message("Processes", "The system needs this one.");
            } else if (sure(l.name[at], "No, let it run", "Yes, end it")) {
                kill(pid, SIGKILL);
            }
        }
    }
}

/* What link.c is doing, and the way to pair a computer. */
static void bluetooth(void)
{
    char was[32] = "", s[32], address[20];

    pairs = 1;
    for (;;) {
        const char *text = "Starting...", *more = "";
        int key, fd, usable = 1;

        if (read_file(LINK_STATUS, s, sizeof s) <= 0) {
            usable = 0;
        } else if (!strcmp(s, "none")) {
            text = "Bluetooth does not";
            more = "start.";
            usable = 0;
        } else if (!strcmp(s, "ready")) {
            text = "On. Paired computers";
            more = "can connect.";
        } else if (!strcmp(s, "pairing")) {
            text = "Pair the computer with";
            more = "\"PhantomOS\" now.";
        } else if (!strncmp(s, "pin ", 4)) {
            text = "Type this PIN on the";
            more = "computer:";
        } else if (!strcmp(s, "paired")) {
            text = "The computer is paired.";
        } else {
            text = "A computer is";
            more = "connected.";
        }
        if (strcmp(s, was)) {
            strlcpy(was, s, sizeof was);
            ng_light();
        }
        frame("Bluetooth", usable ? "Pair" : "", "Back");
        ng_icon((NG_W - 24) / 2, 50, ng_icon_bluetooth, NG_ACCENT);
        ng_text_mid(&ng_small, 0, 88, NG_W, NG_TEXT, text);
        ng_text_mid(&ng_small, 0, 102, NG_W, NG_TEXT, more);
        if (!strncmp(s, "pin ", 4)) {
            ng_text_mid(&ng_large, 0, 122, NG_W, NG_ACCENT, s + 4);
        } else if (usable && read_file(LINK_ADDRESS, address, sizeof address) > 0) {
            ng_text_mid(&ng_small, 0, 170, NG_W, NG_TEXT, address);
        }
        ng_show();
        key = ui_tick();
        if (is_back(key)) {
            pairs = 0;
            return;
        }
        if (usable && is_ok(key)) {
            fd = open(LINK_PAIR, O_WRONLY | O_CREAT, 0600);
            if (fd >= 0) {
                close(fd);
            }
        }
    }
}

static void put_text(const char *path, const char *s)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);

    if (fd >= 0) {
        write(fd, s, strlen(s));
        close(fd);
    }
}

/* PhantomLink: games for several players over a bridge. This finds and keeps the bridge. */
static void link_search(void)
{
    static List l;
    char state[16], *p, *next;
    int at = 0, i;

    unlink(LINK_STATE);
    put_text(LINK_FIND, "");
    for (;;) {
        static char found[2048];
        const char *line = "Looking for the bridge...";
        int key;

        if (read_file(LINK_STATE, state, sizeof state) <= 0) {
            state[0] = 0;
        }
        if (!strcmp(state, "ok")) {
            message("Link", "The bridge is saved.");
            return;
        }
        if (!strcmp(state, "lost") || !strcmp(state, "none") || !strcmp(state, "card")) {
            message("Link", state[0] == 'l' ? "It does not answer." : state[0] == 'n' ? "This is no PhantomLink bridge."
                                                                                      : "The memory card cannot be written to.");
            return;
        }
        if (!strcmp(state, "ask")) {
            line = "Asking the bridge...";
        } else if (read_file(LINK_FOUND, found, sizeof found) > 0 && found[0]) {
            l.n = 0;
            for (p = found; *p && (next = strchr(p, '\n')) != NULL; p = next + 1) {
                *next = 0;
                list_add(&l, strlen(p) > 13 ? p + 13 : p);
            }
            i = list_run(strcmp(state, "found") ? "Looking..." : "Choose", &l, &at, "Choose", 2000);
            if (i == -2) {
                continue;
            }
            if (i < 0) {
                return;
            }
            for (p = found; i--; p += strlen(p) + 1) {
            }
            put_text(LINK_CHOICE, p);
            put_text(LINK_STATE, "ask");
            continue;
        } else if (!strcmp(state, "found")) {
            line = "No device found.";
        }
        frame("Link", "", "Back");
        ng_icon((NG_W - 24) / 2, 60, ng_icon_ghost, NG_ACCENT);
        ng_text_mid(&ng_small, 0, 98, NG_W, NG_TEXT, line);
        ng_show();
        key = ui_key(1000);
        if (is_back(key)) {
            return;
        }
    }
}

/* --- Pocket Kingdom's save and the one at the server --- */

static const char *sync_text;

/* While it is connected: shows that, and Back stops it. */
static int sync_step(void)
{
    static unsigned int shown;
    static const char *was;
    static int dots;
    int key;

    if (sync_text != was || ng_ms() - shown > 500) {
        was = sync_text;
        shown = ng_ms();
        dots = (dots + 1) % 4;
        frame("Pocket Kingdom", "", "Back");
        ng_icon((NG_W - 24) / 2, 60, ng_icon_ghost, NG_ACCENT);
        ng_text_mid(&ng_small, 0, 98, NG_W, NG_TEXT, sync_text);
        ng_text(&ng_small, NG_W / 2 - 9, 112, 30, NG_ACCENT, &"..."[3 - dots]);
        ng_show();
    }
    key = ui_key(0);
    return !is_back(key);
}

/* --- a new Linux from the server: update.h --- */

static const char *update_text;

/* As sync_step(), with how far it is */
static int update_step(void)
{
    static unsigned int shown;
    static const char *was;
    static int before;

    if (update_text != was || update.done != before || ng_ms() - shown > 1000) {
        was = update_text;
        before = update.done;
        shown = ng_ms();
        frame("Update PhantomOS", "", "Back");
        ng_icon((NG_W - 24) / 2, 60, ng_icon_ghost, NG_ACCENT);
        ng_text_mid(&ng_small, 0, 98, NG_W, NG_TEXT, update.making ? "Making the new system..." : update_text);
        if (update.making) {
            struct stat s;

            bar(116, "Written", stat(SYSTEM_FRESH, &s) ? 0 : (int)s.st_size / 1024, (update.making + 1023) / 1024, "KB");
        } else if (update.bytes) {
            bar(116, "Received", update.done / 1024, (update.bytes + 1023) / 1024, "KB");
        }
        ng_show();
    }
    return !is_back(ui_key(0));
}

static void update_page(void)
{
    const char *wrong;
    int i, games = 0;

    card_look();
    if (!store_mounted) {
        message("Update PhantomOS", "There is no memory card.");
        return;
    }
    if (access(BRIDGE_FILE, F_OK)) {
        message("Update PhantomOS", "Updates come through a PhantomLink bridge. Choose one in Apps, Link. With a computer: update.py, see the README.");
        return;
    }
    for (i = 0; i < 8; i++) {
        games |= programs[i].pid;
    }
    if (games) {
        message("Update PhantomOS", "End the programs that still run first.");
        return;
    }
    update.b = malloc(UPDATE_PIECE + 1024);
    if (!update.b) {
        message("Update PhantomOS", "There is not enough memory.");
        return;
    }
    update.bytes = update.done = 0;
    update_text = "Looking for an update...";
    arena_hold(1);
    busy++;
    wrong = update_look(update_step);
    busy--;
    tunnel_close(); /* the bridge is free while the user thinks */
    if (!wrong && !update.n) {
        snprintf(text, sizeof text, "This is the newest one:\n\n%s", update.build);
        wrong = text;
    } else if (!wrong) {
        snprintf(text, sizeof text, "%s\n\n%d new %s, %d KB. It takes some minutes; keep the bridge near.\n\nGames, saves, messages and settings stay as they are.",
                 update.build, update.n, update.n == 1 ? "file" : "files", (update.bytes + 1023) / 1024);
        message("Update PhantomOS", text);
        if (sure("Update now?", "No, later", "Yes, update")) {
            update_text = "Getting the update...";
            busy++;
            wrong = sync_connect(update_step);
            wrong = wrong ? wrong : update_run(update_step);
            busy--;
            tunnel_close();
            if (!wrong && update.system) {
                if (sure("Restart now?", "No, later", "Yes, restart")) {
                    go_down(LINUX_REBOOT_CMD_RESTART);
                }
                wrong = "The new system starts with the next restart.";
            } else if (!wrong) {
                wrong = "Done.";
            }
        } else {
            wrong = "";
        }
    }
    arena_hold(0);
    free(update.b);
    update.b = NULL;
    if (*wrong) {
        message("Update PhantomOS", wrong);
    }
}

/* Which one stays: 1 the phone's, 0 the server's, -1 none was chosen. */
static int sync_which(void)
{
    static List l;
    char phone[60], server[60];
    int at = 0, i, key;

    sync_about(phone, sizeof phone, sync_.phone);
    sync_about(server, sizeof server, sync_.server);
    snprintf(text, sizeof text, "The phone's save and the server's are different, and it is not known which one is to stay.\n\nPhone: %s\n\nServer: %s", phone, server);
    l.n = 0;
    list_add(&l, "Keep the phone's");
    list_add(&l, "Take the server's");
    for (;;) {
        frame("Pocket Kingdom", "Choose", "Back");
        text_box(TOP + 6, NG_TEXT, text);
        ng_show();
        key = ui_key(-1);
        if (is_back(key)) {
            return -1;
        }
        if (is_ok(key) && (i = list_run("Which save?", &l, &at, "Choose", 0)) >= 0) {
            return !i;
        }
    }
}

/* 0 if the account is not there in the end. */
static int sync_account(void)
{
    char name[SYNC_NAME + 1], pass[SYNC_PASS + 1] = "";
    int ok = 0;

    strlcpy(name, sync_.name, sizeof name);
    way.what = "Name of the Arena account";
    while (write_text(name, "Next", SYNC_NAME, TEXT_PLAIN | TEXT_KEPT)) {
        if (strchr(name, ':')) {
            message("Link", "A name with a colon does not work here.");
            continue;
        }
        way.what = "Its password";
        if (write_text(pass, "Save", SYNC_PASS, TEXT_PLAIN)) {
            ok = 1;
            break;
        }
        way.what = "Name of the Arena account";
    }
    way.what = NULL;
    if (ok) {
        strlcpy(sync_.name, name, sizeof sync_.name);
        strlcpy(sync_.pass, pass, sizeof sync_.pass);
        if (sync_account_save()) {
            not_kept();
        }
    }
    return ok;
}

static int is_kingdom(const char *path)
{
    const char *p;
    int i;

    for (p = path; *p; p++) {
        for (i = 0; i < 6 && (p[i] | 32) == "/6rah/"[i]; i++) {
        }
        if (i == 6) {
            return 1;
        }
    }
    return 0;
}

static int kingdom_runs(void)
{
    int i;

    for (i = 0; i < 8 && !(programs[i].pid && is_kingdom(programs[i].what)); i++) {
    }
    return i < 8;
}

/* Whether sync_.folder has this file */
static int sync_has(const char *name)
{
    char path[SYNC_FOLDER + 60];

    snprintf(path, sizeof path, "%s%s", sync_.folder, name);
    return !access(path, F_OK);
}

/* The game's folder: where its save is, or else where the game is. The names are
 * longer than those of a List. */
static int sync_find(void)
{
    const char *const files[] = { SYNC_SAVE, SYNC_APP "6rah.app" };
    struct dirent e, *p;
    int pass, found, where;
    DIR *d;

    for (pass = 0; pass < 2; pass++) {
        strlcpy(sync_.folder, "/card", sizeof sync_.folder);
        found = sync_has(files[pass]);
        for (where = 0; where < 2; where++) {
            d = opendir(where ? GAMES_TOO : GAMES);
            while (d && !found && !readdir_r(d, &e, &p) && p) {
                if (e.d_name[0] != '.' && strlen(e.d_name) < GAME) {
                    strlcpy(sync_.folder, where ? GAMES_TOO "/" : GAMES "/", sizeof sync_.folder);
                    strlcat(sync_.folder, e.d_name, sizeof sync_.folder);
                    found = sync_has(files[pass]);
                }
            }
            if (d) {
                closedir(d);
            }
        }
        if (found) {
            return 1;
        }
    }
    return 0;
}

/* sync_.folder is known. With quiet only what needs the user is said. */
static void sync_now(int quiet)
{
    PkAction done = PK_SAME;
    const char *wrong;
    int phone;

    if (kingdom_runs()) {
        if (!quiet) {
            message("Pocket Kingdom", "End the game first.");
        }
        return;
    }
    sync_text = "Comparing the saves";
    arena_hold(1);
    wrong = sync_run(&done, sync_step);
    if (!wrong && done == PK_ASK) {
        phone = sync_which();
        if (phone < 0) {
            arena_hold(0);
            return;
        }
        done = phone ? PK_UPLOAD : PK_DOWNLOAD;
        sync_text = "Sending the save";
        wrong = sync_choice(phone, sync_step);
    }
    tunnel_close();
    arena_hold(0);
    if (wrong) {
        if (*wrong) {
            message("Pocket Kingdom", wrong);
        }
    } else if (!quiet) {
        message("Pocket Kingdom", done == PK_UPLOAD     ? "The phone's save is at the server now."
                                  : done == PK_DOWNLOAD ? sync_.empty ? "The server's save is on the phone now." : "The server's save is on the phone now. The one before is save-before.dat in nglinux/link."
                                  : sync_.empty         ? "There is no save yet, neither on the phone nor at the server."
                                                        : "The phone and the server have the same save.");
    }
}

/* Before the game starts and after it has ended */
static void sync_with_game(const char *folder, int before)
{
    char s[32];

    sync_account_load();
    if (!sync_.name[0] || sync_.by_hand || access(BRIDGE_FILE, F_OK) || read_file(LINK_STATUS, s, sizeof s) <= 0 || !strcmp(s, "none")) {
        return;
    }
    strlcpy(sync_.folder, folder, sizeof sync_.folder);
    if (before || !access(sync_path(SYNC_SAVE), F_OK)) { /* else it ended without a save */
        sync_now(1);
    }
}

static void link_options(void)
{
    static List l;
    char b[NAME];
    int at = 0, i;

    for (;;) {
        sync_account_load();
        l.n = 0;
        list_add(&l, "Sync Pocket Kingdom");
        list_add(&l, sync_.by_hand ? "Sync with the game: no" : "Sync with the game: yes");
        snprintf(b, sizeof b, "Account: %s", sync_.name[0] ? sync_.name : "none");
        list_add(&l, b);
        list_add(&l, "Search for a bridge");
        i = list_run("Link", &l, &at, "Choose", 0);
        if (i < 0) {
            return;
        } else if (i == 0) {
            if (!sync_find()) {
                message("Pocket Kingdom", "The game is not on the memory card. It belongs in nglinux/symbian or nglinux/games.");
            } else if (sync_.name[0] || sync_account()) {
                sync_now(0);
            }
        } else if (i == 1) {
            sync_.by_hand = !sync_.by_hand;
            if (!sync_.name[0]) {
                sync_account();
            } else if (sync_account_save()) {
                not_kept();
            }
        } else if (i == 2) {
            sync_account();
        } else {
            link_search();
        }
    }
}

static void phantom_link(void)
{
    char b[80], s[32];
    int key, known, usable;

    for (;;) {
        known = read_file(BRIDGE_FILE, b, sizeof b) > 16;
        usable = read_file(LINK_STATUS, s, sizeof s) > 0 && strcmp(s, "none");
        if (known && strchr(b, '\n')) {
            *strchr(b, '\n') = 0;
        }
        frame("Link", !usable ? "" : known ? "Options"
                                           : "Search",
              "Back");
        ng_icon((NG_W - 24) / 2, 42, ng_icon_ghost, NG_ACCENT);
        ng_text_mid(&ng_small, 0, 74, NG_W, NG_TEXT, "PhantomLink");
        if (known) {
            ng_text_mid(&ng_small, 0, 98, NG_W, NG_TEXT, "Games play over:");
            ng_text_mid(&ng_small, 0, 112, NG_W, NG_ACCENT, b + 16);
        } else {
            ng_text_mid(&ng_small, 0, 98, NG_W, NG_TEXT, usable ? "Start the bridge, make it" : "Bluetooth does not");
            ng_text_mid(&ng_small, 0, 112, NG_W, NG_TEXT, usable ? "visible, then search." : "start.");
        }
        ng_show();
        key = ui_tick();
        if (is_back(key)) {
            return;
        }
        if (usable && is_ok(key)) {
            if (known) {
                link_options();
            } else {
                link_search();
            }
        }
    }
}

/* --- Arena: arena.h's users and messages, with the look of the N-Gage Arena --- */

#define CM_DARK  0x200
#define CM_RED   0xA11
#define CM_GOLD  0xFB5
#define CM_CREAM 0xFDA
#define CM_DIM   0xB87
#define CM_GREEN 0x3D5
#define CM_LINE  12 /* above a message: whose, when */
#define CM_BLOCK 5  /* around it */

#define STAGE_Y    100 /* the arena's middle */
#define STAGE_X    37  /* and its size, with the rim */
#define STAGE_H    29
#define STAGE_WALL 11

static struct
{
    int kind; /* what is in the picture: 0 nothing yet */
    unsigned short px[NG_W * NG_H_PX];
} *cm_ground;

/* How far a place is from the middle of an ellipse: 1024 is on it */
static int cm_from(int x, int y, int w, int h) { return x * x * 1024 / (w * w) + y * y * 1024 / (h * h); }

static void cm_mix(int *c, int red, int green, int blue, int part) /* of 256 */
{
    c[0] += (red - c[0]) * part / 256;
    c[1] += (green - c[1]) * part / 256;
    c[2] += (blue - c[2]) * part / 256;
}

/* The arena: a round stage of gold on red ground, with a way in each direction and light
 * that goes up from it. */
static void cm_arena(int *c, int x, int y)
{
    int far = cm_from(x, y, STAGE_X, STAGE_H), side = x < 0 ? -x : x, up = y < 0 ? -y : y, k;

    if (far > 2100 && far < 2900) { /* a step in the ground */
        cm_mix(c, 50, 0, 4, far < 2300 ? 190 : 110);
    }
    if ((up < 7 + side / 16 && side > 20) || (side < 8 + y / 12 && y > 0) || (side < 7 && y < 0)) {
        int edge = side > up ? up > 4 + side / 16 : side > 5 + (y > 0 ? y / 12 : -1);

        k = side > up ? side : up;
        cm_mix(c, 255, edge ? 150 : 205, edge ? 60 : 130, 256 - (k > 100 ? 200 : k * 2));
    }
    for (k = 0; k <= STAGE_WALL && cm_from(x, y - k, STAGE_X, STAGE_H) > 1024; k++) {
    }
    if (k > 0 && k <= STAGE_WALL) { /* its wall, with lines around it */
        int light = 200 + x * 2 * (x < 0 ? 1 : -1);

        cm_mix(c, 255 * light / 200, (k % 4 == 3 ? 50 : 170) * light / 200, (k % 4 == 3 ? 20 : 70) * light / 200, 256);
    } else if (!k) {
        int in = cm_from(x, y, STAGE_X - 7, STAGE_H - 6);

        if (in > 1024) { /* the rim */
            cm_mix(c, 255, in < 1150 ? 130 : 215 - x / 2, in < 1150 ? 50 : 140 - x, 256);
        } else {
            cm_mix(c, 255, 245 - in / 11, 215 - in / 7, 256);
        }
    }
    k = STAGE_X - 4 - y / 3; /* the light: half as wide as this */
    if (y < 0 && far > 1024 && side < k) {
        cm_mix(c, 255, 190, 140, (110 + y) * (side > k - 4 ? 130 : 60) / 110);
    }
}

/* The ground of all pages: 1 with the arena, 2 for lists, with its light from below */
static void cm_clear(int kind)
{
    static const unsigned char mix[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
    int x, y, i;

    news.drawn = 0;
    if (!cm_ground) {
        ng_rect(0, 0, NG_W, NG_H_PX, CM_DARK);
        return;
    }
    for (y = 0; y < NG_H_PX && cm_ground->kind != kind; y++) {
        for (x = 0; x < NG_W; x++) {
            int c[3] = { 28 + y * 5 / 8, 4 + y / 16, 8 + y / 16 }, all = 0, far;

            if (kind == 1) {
                cm_arena(c, x - NG_W / 2, y - STAGE_Y);
            } else {
                far = cm_from(x - NG_W / 2, y - 250, 130, 100);
                if (far < 1024) {
                    cm_mix(c, 255, 150, 70, (1024 - far) / 6);
                } else if (far < 1090) {
                    cm_mix(c, 255, 180, 90, 150);
                }
            }
            for (i = 0; i < 3; i++) {
                int v = ((c[i] < 0 ? 0 : c[i]) + mix[y & 3][x & 3]) >> 4;

                all = all << 4 | (v > 15 ? 15 : v);
            }
            cm_ground->px[y * NG_W + x] = NG_RGB(all);
        }
    }
    cm_ground->kind = kind;
    memcpy(ng_px, cm_ground->px, sizeof ng_px);
}

static void cm_dot(int x, int y, int color)
{
    ng_rect(x + 1, y, 4, 6, color);
    ng_rect(x, y + 1, 6, 4, color);
}

/* How many are new, one character with its pixels in the middle: "!" for more than 9 */
static void unread_sign(int x, int y, int n)
{
    const char t[2] = { (char)(n > 9 ? '!' : '0' + n), 0 };
    const unsigned char *g = ng_small.bits + t[0] * ng_small.h;
    int left = ng_small.w, right = 0, top = ng_small.h, bottom = 0, i, j;

    for (j = 0; j < ng_small.h; j++) {
        for (i = 0; i < ng_small.w; i++) {
            if (g[j] & (0x80 >> i)) {
                left = i < left ? i : left;
                right = i > right ? i : right;
                top = j < top ? j : top;
                bottom = j;
            }
        }
    }
    ng_rect(x + 2, y, 7, 11, NG_RED);
    ng_rect(x + 1, y + 1, 9, 9, NG_RED);
    ng_rect(x, y + 2, 11, 7, NG_RED);
    ng_text(&ng_small, x + (10 - left - right) / 2, y + (10 - top - bottom) / 2, 20, NG_TEXT, t);
}

/* The title with a dot before it, in this colour, and the softkeys */
static void cm_bars(const char *title, const char *left, const char *right, int color)
{
    char t[24];
    Date d;
    int i;

    for (i = 0; i < TOP; i++) {
        ng_rect(0, i, NG_W, 1, i < 2 ? 0x511 : i < 8 ? 0x300
                                                     : CM_DARK);
        ng_rect(0, NG_H_PX - BOTTOM + i, NG_W, 1, i < 2 ? 0x511 : i < 8 ? 0x300
                                                                        : CM_DARK);
    }
    ng_rect(0, TOP - 1, NG_W, 1, CM_GOLD);
    ng_rect(0, NG_H_PX - BOTTOM, NG_W, 1, CM_GOLD);
    cm_dot(4, 5, color);
    ng_text(&ng_small, 14, 3, NG_W - (set.quiet ? 78 : 68), NG_TEXT, title);
    if (set.quiet) {
        quiet_sign(NG_W - 62, 4);
    }
    battery_sign(NG_W - 49, 4);
    if (clock_now(&d)) {
        date_text(&d, t);
        t[16] = 0;
        ng_text(&ng_small, NG_W - 34, 3, 60, CM_DIM, t + 11);
    }
    ng_text(&ng_small, 4, NG_H_PX - 13, 84, NG_TEXT, left);
    ng_text(&ng_small, NG_W - 4 - (int)strlen(right) * 6, NG_H_PX - 13, 84, NG_TEXT, right);
}

static int cm_color(void) /* of the own connection */
{
    return arena.state == ARENA_ONLINE ? CM_GREEN : arena.state == ARENA_OFF ? 0x777
                                                                             : CM_GOLD;
}

static const char *cm_state(void)
{
    return arena.state == ARENA_ONLINE         ? "Online"
           : !arena.wanted                     ? "Signed out"
           : arena.state != ARENA_OFF          ? "Connecting..."
           : arena.trouble == TUNNEL_NO_BRIDGE ? "No bridge near"
           : arena.trouble == TUNNEL_NO_SERVER ? "No server"
           : arena.trouble == TUNNEL_REFUSED   ? "Bridge refused"
                                               : "Connecting...";
}

static const char *cm_trouble(void)
{
    return !arena.wanted                       ? "Sign in with Options."
           : arena.trouble == TUNNEL_NO_BRIDGE ? "The bridge does not answer. Is it on and near? This phone tries again by itself."
           : arena.trouble == TUNNEL_NO_SERVER ? "The bridge does not reach the server. This phone tries again by itself."
           : arena.trouble == TUNNEL_REFUSED   ? "The server refuses this bridge. Is the access key right?"
           : arena.trouble                     ? "The connection was lost. This phone tries again by itself."
                                               : "Connecting to the server...";
}

/* --- talking to one of them --- */

static int cm_same(const Mail *m, const char *who) { return !arena_compare(m->who, who); }

static void log_page(const char *who, const Mail *from);

static const char *share_kind(char kind) { return kind == 'a' ? "App" : kind == 'j' ? "Java game"
                                                                                    : "Game Boy game"; }

/* "App: Stopwatch, 34 KB", or NULL if it is no such message */
static const char *share_line(const Mail *m)
{
    static char t[90];
    Offer o;
    int n;

    if (!offer_read(&o, m->text)) {
        return NULL;
    }
    n = m->state < MAIL_NEW ? 0 : share_percent(m->who, &o);
    snprintf(t, sizeof t, n ? "%s: %s, %d KB, %d%% here" : "%s: %s, %d KB", share_kind(o.kind), o.title, (o.packed + 1023) / 1024, n);
    return t;
}

/* What stands there for a message: a log or a picture is one line where its first part is,
 * and nothing for the others. Select opens the chosen one. */
static const char *cm_text(const Mail *m, int chosen)
{
    static char t[48];
    int of, id, k = arena_part(m->text, &of, &id), all;

    if (!k) {
        return m->text;
    }
    if (share_line(m)) {
        return share_line(m);
    }
    if (!arena_picture(m->text, &of, &id)) {
        return k > 1 ? "" : chosen ? "A log. Select opens it."
                                   : "A log";
    }
    all = arena_percent(m);
    if (m->state >= MAIL_NEW && all < 100) {
        snprintf(t, sizeof t, all ? "A picture, %d%% of it here" : "A picture, not all here yet", all);
        return t;
    }
    return chosen ? "A picture. Select opens it." : "A picture";
}

static int cm_height(const Mail *m)
{
    const char *p = cm_text(m, 0);
    int h = CM_LINE + CM_BLOCK, n;

    if (!*p) {
        return 0;
    }
    while (*p) {
        p = text_line(p, &n);
        h += LINE;
    }
    return h;
}

static void cm_draw(const Mail *m, int y, int chosen)
{
    static const char *const states[] = { "waiting", "sending", "delivered", "kept", "not sent" };
    const char *p = cm_text(m, chosen), *next, *state = m->state < MAIL_NEW ? states[m->state] : "";
    int mine = m->state < MAIL_NEW, n;
    char part[16];

    if (m->state == MAIL_WAITS && arena_percent(m) % 100) { /* a picture */
        snprintf(part, sizeof part, "%d%% sent", arena_percent(m));
        state = part;
    }

    ng_rect(0, y, NG_W, cm_height(m) - 2, mine ? 0x620 : CM_DARK);
    ng_rect(mine ? NG_W - 2 : 0, y, 1, cm_height(m) - 2, mine ? CM_GOLD : CM_CREAM);
    if (chosen) {
        ng_rect(0, y + CM_LINE - 1, NG_W - 2, LINE, CM_RED);
    }
    ng_text(&ng_small, 3, y + 1, 78, mine ? CM_GOLD : CM_CREAM, mine ? "You" : shown_name(m->who));
    ng_text(&ng_small, 24, y + 1, 60, m->state == MAIL_FAILED ? NG_RED : CM_DIM, state);
    ng_text(&ng_small, NG_W - 4 - (int)strlen(m->time) * 6, y + 1, 80, CM_DIM, m->time);
    for (y += CM_LINE; *p; p = next, y += LINE) {
        next = text_line(p, &n);
        text_draw(y, NG_TEXT, p, n);
    }
}

static void cm_write(const char *who)
{
    static char draft[ARENA_WRITE + 1], to[ARENA_NAME + 4];

    snprintf(to, sizeof to, "To %s", shown_name(who));
    draft[0] = 0;
    way.what = to;
    if (write_text(draft, "Send", ARENA_WRITE, TEXT_LINES | TEXT_WORDS)) {
        arena_write(who, draft);
        if (arena_save()) {
            not_kept();
        }
    }
    way.what = NULL;
}

static int shot_save(unsigned short *px, int w, int h, char *path);

/* A picture of the talk over the whole screen. Left and right go to the one before and after
 * it, and back is the talk as it was: 1 to write something now. */
static int cm_picture(const char *who, const Mail *first)
{
    static unsigned char b[ARENA_PIECES * ARENA_PIECE];
    static unsigned short px[SMALL_MOST_W * SMALL_MOST_H];
    Small *s = malloc(sizeof *s);
    Mail m = *first;
    char title[ARENA_NAME + 1], text[90], path[40];
    int bars = 1, w = 0, h = 0, got = 0, i, y, key, step, of, id, is;

    while (s) {
        if (!got) {
            i = arena_pic_get(&m, b, (int)sizeof b);
            got = small_read(s, b, i, px, &w, &h) ? 1 : -1;
            strlcpy(title, m.state < MAIL_NEW ? "You" : shown_name(m.who), sizeof title);
        }
        ng_rect(0, 0, NG_W, NG_H_PX, 0);
        for (y = 0; got > 0 && y < h; y++) {
            memcpy(ng_px + (y + (NG_H_PX - h) / 2) * NG_W + (NG_W - w) / 2, px + y * w, (size_t)w * 2);
        }
        if (got < 0) {
            if (m.state >= MAIL_NEW && arena_picture(m.text, &of, &id) && arena_percent(&m) < 100) {
                arena_pic_open(m.who, of, id); /* it asks for the rest */
            }
            i = arena_percent(&m);
            snprintf(text, sizeof text, i < 100 && m.state >= MAIL_NEW ? "Not all of this picture has come yet: %d%%." : "This picture is not on the memory card any more.", i);
            text_box(TOP + 8, NG_TEXT, text);
        }
        if (bars || got < 0) {
            cm_bars(title, "Write", "Back", cm_color());
            ng_text(&ng_small, NG_W - 90, 3, 54, CM_DIM, "");
            ng_text_mid(&ng_small, 0, NG_H_PX - 13, NG_W, CM_DIM, got > 0 ? "OK: save" : "");
        }
        news.drawn = 0;
        ng_show();
        key = ui_key(got < 0 ? 1000 : bars ? 3000
                                           : -1);
        if (got < 0) { /* the rest may have come */
            got = 0;
        }
        if (key == UI_REDRAW) {
            continue;
        }
        if (!key) {
            bars = 0;
            continue;
        }
        if (key == KEY_LEFT || key == KEY_RIGHT) {
            step = key == KEY_LEFT ? -1 : 1;
            arena_picture(m.text, &of, &id);
            for (i = 0; i < arena.mails; i++) { /* where it is by now */
                if (cm_same(&arena.mail[i], who) && arena_picture(arena.mail[i].text, &of, &is) && is == id && (arena.mail[i].state < MAIL_NEW) == (m.state < MAIL_NEW)) {
                    break;
                }
            }
            for (i += step; i >= 0 && i < arena.mails; i += step) {
                if (cm_same(&arena.mail[i], who) && arena_picture(arena.mail[i].text, &of, &id)) {
                    m = arena.mail[i];
                    got = 0;
                    break;
                }
            }
            bars = 1;
        } else if (key == NG_LSOFT || is_back(key)) {
            free(s);
            return key == NG_LSOFT;
        } else if (is_ok(key) && got > 0) {
            if (sure("Save it?", "No", "Yes, as a PNG file")) {
                i = shot_save(px, w, h, path);
                snprintf(text, sizeof text, "Saved as %s. Pictures, in Apps, shows it.", i ? "" : strrchr(path, '/') + 1);
                message("Picture", i ? "The memory card cannot be written to, or is full." : text);
            }
            bars = 1;
        } else {
            bars = !bars;
        }
    }
    message("Picture", "There is not enough memory. End a program first: hold the menu key.");
    return 0;
}

static void picture_choose(const char *to);
static void share_page(const Mail *m);

static void cm_talk(const char *name)
{
    char who[ARENA_NAME + 1], title[ARENA_NAME + 1];
    int up = 0, chosen = -1, i, key, of, id;

    strlcpy(who, name, sizeof who);
    strlcpy(title, shown_name(who), sizeof title);
    for (;;) {
        int all = 0, new = 0, y, at = -1, above = -1, below = -1;
        Mail is;

        for (i = 0; i < arena.mails; i++) {
            Mail *m = &arena.mail[i];

            if (cm_same(m, who)) {
                all += cm_height(m);
                if (m->state == MAIL_NEW) {
                    m->state = MAIL_READ;
                    new = 1;
                }
            }
        }
        if (new) {
            arena_save();
        }
        up = up > all - AREA ? all - AREA : up;
        up = up < 0 ? 0 : up;
        cm_clear(2);
        y = all < AREA ? TOP + 2 : NG_H_PX - BOTTOM - all + up;
        chosen = new ? -1 : chosen;
        for (i = 0; i < arena.mails; i++) { /* the chosen log or picture, or the last one on the page */
            if (cm_same(&arena.mail[i], who)) {
                int h = cm_height(&arena.mail[i]);

                if (h && y + h > TOP + LINE && y + CM_LINE < NG_H_PX - BOTTOM && arena_part(arena.mail[i].text, &of, &id)) {
                    if (at == chosen && at >= 0) {
                        below = below < 0 ? i : below;
                    } else {
                        above = at;
                        at = i;
                        is = arena.mail[i];
                    }
                }
                y += h;
            }
        }
        y = all < AREA ? TOP + 2 : NG_H_PX - BOTTOM - all + up;
        for (i = 0; i < arena.mails; i++) {
            const Mail *m = &arena.mail[i];

            if (cm_same(m, who)) {
                int h = cm_height(m);

                if (h && y + h > 0 && y < NG_H_PX) {
                    cm_draw(m, y, i == at);
                }
                y += h;
            }
        }
        if (!all) {
            ng_text_mid(&ng_small, 0, 86, NG_W, NG_TEXT, "No messages yet.");
            ng_text_mid(&ng_small, 0, 100, NG_W, NG_TEXT, arena_is_online(who) ? "Say hello!" : "Write, and they get it");
            ng_text_mid(&ng_small, 0, 112, NG_W, NG_TEXT, arena_is_online(who) ? "" : "when they are online.");
            ng_text_mid(&ng_small, 0, 130, NG_W, CM_DIM, "* sends a picture");
        }
        cm_bars(title, "Write", "Back", arena_is_online(who) ? CM_GREEN : 0x777);
        ng_show();
        chatting = who;
        key = ui_key(10000);
        chatting = NULL;
        if ((key == KEY_UP && above >= 0) || (key == KEY_DOWN && below >= 0)) {
            chosen = key == KEY_UP ? above : below;
        } else if (key == KEY_UP) {
            up += 3 * LINE;
        } else if (key == KEY_DOWN) {
            up -= 3 * LINE;
        } else if (key == KEY_LEFT || key == KEY_RIGHT) {
            up += key == KEY_LEFT ? AREA - 2 * LINE : 2 * LINE - AREA;
        } else if (key == NG_CLEAR) {
            if (all && sure("Delete all?", "No, keep them", "Yes, delete them")) {
                arena_forget(who);
                kept(arena_save());
            }
        } else if (key == KEY_NUMERIC_STAR) {
            picture_choose(who);
            up = 0;
        } else if (key != NG_LSOFT && is_ok(key) && at >= 0) {
            if (share_line(&is)) {
                share_page(&is);
            } else if (!arena_picture(is.text, &of, &id)) {
                log_page(who, &is);
            } else if (cm_picture(who, &is)) {
                cm_write(who);
                up = 0;
            }
        } else if (is_ok(key)) {
            cm_write(who);
            up = 0;
        } else if (is_back(key)) {
            return;
        }
    }
}

/* --- the lists --- */

enum
{
    CM_ONLINE,
    CM_EVERYONE,
    CM_TALKS
};

static const char *cm_who[ARENA_USERS]; /* on the page */
static const char *cm_last[ARENA_USERS];

static int cm_fill(int which)
{
    int i, k, n = 0, of, id;

    if (which == CM_TALKS) { /* the newest first */
        for (i = arena.mails - 1; i >= 0; i--) {
            for (k = 0; k < n && !cm_same(&arena.mail[i], cm_who[k]); k++) {
            }
            if (k == n) {
                cm_last[n] = arena_picture(arena.mail[i].text, &of, &id) ? "A picture" : share_line(&arena.mail[i])             ? "An app or a game"
                                                                                     : arena_part(arena.mail[i].text, &of, &id) ? "A log"
                                                                                                                                : arena.mail[i].text;
                cm_who[n++] = arena.mail[i].who;
            }
        }
        return n;
    }
    for (i = 0; i < arena.n; i++) {
        const Member *m = &arena.member[arena.order[i]];

        if (arena_compare(m->name, arena.name) && (which == CM_EVERYONE || m->online)) {
            cm_last[n] = "";
            cm_who[n++] = m->name;
        }
    }
    return n;
}

static char *cm_pick; /* the list is there to choose somebody, who gets here */

static void cm_list(int which)
{
    static const char *const titles[] = { "Online", "Everyone", "Messages" };
    char is[ARENA_NAME + 1] = "", title[32], line[NAME];
    int at = 0, i, k, key;

    for (;;) {
        int n = cm_fill(which), first;

        for (i = 0; i < n && arena_compare(cm_who[i], is); i++) { /* the same one as before */
        }
        at = i < n ? i : at < n ? at
                     : n        ? n - 1
                                : 0;
        strlcpy(is, n ? cm_who[at] : "", sizeof is);
        first = at - at % ROWS;
        cm_clear(2);
        for (i = first; i < n && i < first + ROWS; i++) {
            int y = TOP + (i - first) * ROW, unread = arena_unread(cm_who[i]), x;

            ng_rect(0, y, NG_W - 3, ROW - 1, i == at ? CM_RED : CM_DARK);
            if (i == at) {
                ng_rect(0, y, 2, ROW - 1, CM_GOLD);
            }
            cm_dot(6, y + 4, arena_is_online(cm_who[i]) ? CM_GREEN : 0x666);
            x = ng_text(&ng_small, 16, y + 2, NG_W - 40, NG_TEXT, shown_name(cm_who[i]));
            if (cm_last[i][0]) {
                strlcpy(line, cm_last[i], sizeof line);
                for (k = 0; line[k]; k++) {
                    line[k] = line[k] == '\n' ? ' ' : line[k];
                }
                ng_text(&ng_small, x + 6, y + 2, NG_W - 6 - x - (unread ? 24 : 6), i == at ? CM_CREAM : CM_DIM, line);
            }
            if (unread) {
                unread_sign(NG_W - 20, y + 1, unread);
            }
        }
        if (n > ROWS) {
            ng_rect(NG_W - 2, TOP + AREA * first / n, 2, AREA * ROWS / n, CM_GOLD);
        }
        if (!n) {
            if (which == CM_TALKS) {
                text_box(TOP + 8, NG_TEXT, "No messages yet.\n\nChoose somebody in Online or Everyone and write to them.");
            } else if (arena.state != ARENA_ONLINE) {
                text_box(TOP + 8, NG_TEXT, cm_trouble());
            } else {
                text_box(TOP + 8, NG_TEXT, !arena.listed ? "Getting the list..." : which == CM_ONLINE ? "Nobody else is online now.\n\nThose in Everyone get a message when they are."
                                                                                                      : "You are the first one here!");
            }
        }
        if (n) {
            snprintf(title, sizeof title, "%s: %d", titles[which], n);
        } else {
            strlcpy(title, titles[which], sizeof title);
        }
        cm_bars(cm_pick ? "Send to" : title, !n ? "" : cm_pick ? "Choose"
                                                               : "Open",
                "Back", cm_color());
        ng_show();
        key = ui_key(10000);
        if (key == KEY_UP || key == KEY_DOWN || key == KEY_LEFT || key == KEY_RIGHT) { /* the list may be another one by now */
            n = cm_fill(which);
            for (i = 0; i < n && arena_compare(cm_who[i], is); i++) {
            }
            at = i < n ? i : 0;
        }
        if (!n) {
            at = 0;
        } else if (key == KEY_UP) {
            at = at ? at - 1 : n - 1;
        } else if (key == KEY_DOWN) {
            at = at + 1 < n ? at + 1 : 0;
        } else if (key == KEY_LEFT) {
            at = at > ROWS ? at - ROWS : 0;
        } else if (key == KEY_RIGHT) {
            at = at + ROWS < n ? at + ROWS : n - 1;
        }
        if (n && (key == KEY_UP || key == KEY_DOWN || key == KEY_LEFT || key == KEY_RIGHT)) {
            strlcpy(is, cm_who[at], sizeof is);
        } else if (key == NG_CLEAR && n && which == CM_TALKS) {
            if (sure("Delete all?", "No, keep them", "Yes, delete them")) {
                arena_forget(is);
                kept(arena_save());
            }
        } else if (is_ok(key) && n && cm_pick) {
            strlcpy(cm_pick, is, ARENA_NAME + 1);
            return;
        } else if (is_ok(key) && n) {
            cm_talk(is);
        } else if (is_back(key)) {
            return;
        }
    }
}

/* To whom: who stays empty if nobody is chosen */
static void cm_choose(char *who)
{
    void *had = cm_ground;

    who[0] = 0;
    if (!had) {
        cm_ground = malloc(sizeof *cm_ground);
        if (cm_ground) {
            cm_ground->kind = 0;
        }
    }
    cm_pick = who;
    cm_list(CM_EVERYONE);
    cm_pick = NULL;
    if (!had) {
        free(cm_ground);
        cm_ground = NULL;
    }
}

/* --- pictures for somebody --- */

/* As the screen has it: not changed if it is not larger, a screenshot for example */
static int picture_pixels(const char *path, const char *title, unsigned short *px, int *w, int *h)
{
    const char *error;
    Picture *p = picture_open(path, title, &error);
    int x, y, step;

    if (!p) {
        return -1;
    }
    if (error || p->stopped) {
        x = p->stopped;
        image_free(&p->m);
        free(p);
        if (!x) {
            message(title, error);
        }
        return -1;
    }
    image_shown(&p->m, w, h);
    if (*w <= NG_W && *h <= NG_H_PX) {
        for (y = 0; y < *h; y++) {
            for (x = 0; x < *w; x++) {
                int v = image_pixel(&p->m, x, y);

                *px++ = (unsigned short)(((v >> 11) * 15 + 15) / 31 << 8 | ((v >> 5 & 63) * 15 + 31) / 63 << 4 | ((v & 31) * 15 + 15) / 31);
            }
        }
    } else {
        step = *w * 256 / NG_W > *h * 256 / NG_H_PX ? *w * 256 / NG_W : *h * 256 / NG_H_PX;
        picture_draw(&p->m, step + 1, *w / 2, *h / 2);
        for (x = 0; x < NG_W * NG_H_PX; x++) {
            px[x] = (unsigned short)(ng_px[x] & 0xFFF);
        }
        *w = NG_W;
        *h = NG_H_PX;
    }
    image_free(&p->m);
    free(p);
    return 0;
}

/* Sends one to somebody of the Arena, or asks to whom if "to" is NULL */
static void picture_send(const char *path, const char *title, const char *to)
{
    static unsigned short px[SMALL_MOST_W * SMALL_MOST_H];
    static unsigned char b[ARENA_PIECES * ARENA_PIECE];
    char who[ARENA_NAME + 1], ask[ARENA_NAME + 12];
    Small *s;
    int w, h, n = 0, y, key;

    if (!to && arena.state != ARENA_ONLINE) {
        message("Send picture", "Sign in to Arena first: the picture goes to one of its users.");
        return;
    }
    if (picture_pixels(path, title, px, &w, &h)) {
        return;
    }
    if (to) {
        strlcpy(who, to, sizeof who);
    } else {
        cm_choose(who);
    }
    if (!who[0]) {
        return;
    }
    snprintf(ask, sizeof ask, "To %s?", shown_name(who));
    do {
        ng_rect(0, 0, NG_W, NG_H_PX, 0);
        for (y = 0; y < h; y++) {
            memcpy(ng_px + (y + (NG_H_PX - h) / 2) * NG_W + (NG_W - w) / 2, px + y * w, (size_t)w * 2);
        }
        cm_bars(ask, "Send", "Back", cm_color());
        news.drawn = 0;
        ng_show();
        key = ui_key(-1);
        if (is_back(key)) {
            return;
        }
    } while (!is_ok(key) && key != KEY_SEND);
    s = malloc(sizeof *s);
    if (s) {
        n = small_make(s, px, w, h, b, (int)sizeof b);
        free(s);
    }
    if (!n) {
        message("Send picture", s ? "This picture has too many details to be sent." : "There is not enough memory. End a program first: hold the menu key.");
    } else if (arena_give(who, b, n)) {
        message("Send picture", "The memory card cannot be written to, or is full.");
    } else if (arena_save()) {
        not_kept();
    } else if (!to) {
        message("Send picture", "It is on its way. The talk in Arena shows how far it is.");
    }
}

/* --- apps and games for somebody: share.h --- */

static const char *share_title, *share_doing;

static int share_step(int percent)
{
    static unsigned int shown;
    char t[16];

    if (ng_ms() - shown < 300) {
        return 0;
    }
    shown = ng_ms();
    frame(share_title, "", "");
    snprintf(t, sizeof t, "%d%%", percent > 100 ? 100 : percent);
    ng_text_mid(&ng_small, 0, 86, NG_W, NG_TEXT, share_doing);
    ng_text_mid(&ng_small, 0, 102, NG_W, NG_ACCENT, t);
    ng_show();
    return is_back(ui_key(0));
}

static const char *share_said(ShareError e)
{
    static const char *const said[] = { "", "It is not on the other phone any more.", "The other phone does not answer. What has come stays here: try again later.",
                                        "The memory card cannot be written to, or is full.", "This file is damaged. Get it again.",
                                        "There is not enough memory. End a program first: hold the menu key.", "" };

    return said[e];
}

static int share_symbian(const char *path)
{
    unsigned char b[20];
    int n = arena_pic_read(path, b, sizeof b);

    return n > 0 && offer_symbian(b, n);
}

static void share_send(char kind, const char *path, const char *title)
{
    static char t[ARENA_TEXT + 1], from[FL_PATH];
    char who[ARENA_NAME + 1], name[NAME];
    const char *file;
    Offer o;
    ShareError e;
    int i, key;

    strlcpy(from, path, sizeof from);
    strlcpy(name, title, sizeof name);
    file = strrchr(from, '/') + 1;
    if (arena.state != ARENA_ONLINE) {
        message(name, "Sign in to Arena first: it goes to one of its users.");
        return;
    }
    if (share_symbian(from) || (kind == 'a' && !nga_good(from))) {
        message(name, kind == 'a' ? "Only apps with their source code inside, .nga files, can be sent." : "Only games for GNUBoy and Java can be sent.");
        return;
    }
    memset(&o, 0, sizeof o);
    o.kind = kind;
    o.id = (int)(ng_ms() % 900000) + 100000;
    strlcpy(o.title, name, sizeof o.title);
    if (strlen(file) >= sizeof o.file || !offer_file(kind, file)) {
        message(name, "Give the file a shorter and simpler name first, in Files.");
        return;
    }
    strcpy(o.file, file);
    for (i = 0; o.file[i]; i++) { /* the letters that are the same here as in a file's name */
        if ((unsigned char)o.file[i] >= 0x80 && (unsigned char)o.file[i] < 0xC0) {
            o.file[i] = '_';
        }
    }
    cm_choose(who);
    if (!who[0]) {
        return;
    }
    snprintf(t, sizeof t, "To %s\n\n%s, %d KB.\n\nThey are asked first. Then it goes from this phone to theirs, while both are signed in to Arena.\n\nOnly send what you may pass on.",
             shown_name(who), share_kind(kind), (share_size(from) + 1023) / 1024);
    do {
        frame(name, "Send", "Back");
        text_box(TOP + 6, NG_TEXT, t);
        ng_show();
        key = ui_key(-1);
        if (is_back(key)) {
            return;
        }
    } while (!is_ok(key));
    share_title = name;
    share_doing = "Packing...";
    busy++;
    e = share_pack(from, who, &o, share_step);
    busy--;
    if (e) {
        if (e != SHARE_CANCEL) {
            message(name, e == SHARE_BROKEN ? "This file cannot be read, or is larger than 16 MB." : share_said(e));
        }
        return;
    }
    i = snprintf(t, sizeof t, "Log 1/1 #%d s\n%c %d %d ", o.id, o.kind, o.packed, o.whole);
    for (key = 28; key >= 0; key -= 4) {
        t[i++] = "0123456789abcdef"[o.crc >> key & 15];
    }
    snprintf(t + i, sizeof t - (size_t)i, " %c\n%s\n%s", o.flat ? 'n' : 'z', o.file, o.title);
    arena_write(who, t);
    if (arena_save()) {
        not_kept();
        return;
    }
    message(name, "It is offered. Stay signed in to Arena until they have it.");
}

/* Puts it in its place: 1 if it is there */
static int share_install(const char *who, const Offer *o)
{
    static char to[FL_PATH], t[200];
    const char *folder = o->kind == 'a' ? CARD_APPS : o->kind == 'g' ? "/card/GameBoy"
                                                                     : "/card/Java";
    char name[NAME], fresh[40];
    ShareError e;
    int i, no_source = 0;

    if (!file_name(name, sizeof name, o->file)) {
        message(o->title, share_said(SHARE_BROKEN));
        return 0;
    }
    snprintf(to, sizeof to, "%s/%s", folder, name);
    for (i = 0; i < 8; i++) {
        if (programs[i].pid && !strcmp(programs[i].what, to)) {
            message(o->title, "This program is running. End it first: hold the menu key.");
            return 0;
        }
    }
    if (!access(to, F_OK) && !sure("It is there already", "Keep the old one", "Replace it")) {
        return 0;
    }
    if (store_writable(1)) {
        message(o->title, share_said(SHARE_CARD));
        return 0;
    }
    mkdir(folder, 0755);
    snprintf(fresh, sizeof fresh, "%s", ARENA_DIR "install.tmp");
    share_title = o->title;
    share_doing = "Installing...";
    busy++;
    e = share_unpack(who, o, fresh, share_step);
    if (!e && share_symbian(fresh)) {
        e = SHARE_BROKEN;
    }
    if (!e && o->kind == 'a' && !nga_good(fresh)) {
        no_source = 1;
        e = SHARE_BROKEN;
    }
    store_writable(1); /* a message that came in ended that */
    if (!e && store_rename(fresh, to)) {
        e = SHARE_CARD;
    }
    if (e) {
        unlink(fresh);
    }
    busy--;
    store_writable(0);
    if (!e || e == SHARE_BROKEN) {
        share_unlink(share_file(who, 0, o->id));
    }
    if (e) {
        message(o->title, no_source ? "This app has no source code inside, so it is not installed." : share_said(e));
        return 0;
    }
    snprintf(t, sizeof t, "Installed: it is in %s now. Its file is %s on the memory card.", o->kind == 'a' ? "Apps" : o->kind == 'g' ? "GNUBoy"
                                                                                                                                     : "Java",
             to + 6);
    message(o->title, t);
    return 1;
}

/* What somebody offers, or was offered: nothing of it comes before it is accepted here. */
static void share_page(const Mail *from)
{
    static char t[ARENA_TEXT + 1];
    Mail m = *from;
    Offer o;
    int key, mine = m.state < MAIL_NEW, comes, all, agreed = 0;

    if (!offer_read(&o, m.text)) {
        return;
    }
    for (;;) {
        comes = !mine && share_is(m.who, o.id) && share_in.on;
        all = !mine && !comes && share_percent(m.who, &o) == 100;
        if (all && agreed) {
            share_install(m.who, &o);
            return;
        }
        if (mine) {
            snprintf(t, sizeof t, "%s, %d KB.\n\nYou offered it to %s, who can get it while you are both signed in to Arena.", share_kind(o.kind), (o.packed + 1023) / 1024, shown_name(m.who));
        } else if (comes) {
            snprintf(t, sizeof t, "%s\n\n%d%% of %d KB is here.\n\nYou can leave this page. It goes on as long as you are both signed in to Arena.", arena_is_online(m.who) ? "It is coming." : "It waits for the other phone to sign in to Arena.",
                     share_percent(m.who, &o), (o.packed + 1023) / 1024);
        } else {
            snprintf(t, sizeof t, "%s from %s\n\nTo download: %d KB\nOn the card: %d KB\n\n%s\n\n%s", share_kind(o.kind), shown_name(m.who), (o.packed + 1023) / 1024, (o.whole + 1023) / 1024,
                     o.kind == 'a' ? "An app can read, change and delete everything on this phone. Accept it only if you know and trust who sent it." : "Accept it only if you know and trust who sent it.",
                     share_is(m.who, o.id) ? share_said(share_in.error) : "");
        }
        frame(o.title, mine ? "" : comes ? "Stop"
                               : all     ? "Install"
                                         : "Accept",
              "Back");
        text_box(TOP + 6, NG_TEXT, t);
        ng_show();
        key = ui_key(comes ? 1000 : -1);
        if (is_back(key)) {
            return;
        }
        if (mine || !is_ok(key)) {
            continue;
        }
        if (comes) {
            share_keep();
            share_stop(SHARE_FINE);
            agreed = 0;
        } else if (all) {
            share_install(m.who, &o);
            return;
        } else if (arena.state != ARENA_ONLINE || !arena_is_online(m.who)) {
            message(o.title, "You both have to be signed in to Arena for that.");
        } else {
            share_get(m.who, &o);
            agreed = 1;
        }
    }
}

/* One of those on the card for somebody, the last screenshot first */
static void picture_choose(const char *to)
{
    Found *all = find_all("Pictures", "There are no pictures on the memory card. Screenshot, in the power key's menu, makes one of what is on the screen.", is_picture);
    int at = 0, i;

    for (i = 0; all && i < all->l.n; i++) {
        at = strstr(found_path(all, i), "/screenshots/") ? i : at;
    }
    if (all && (i = list_run("Send picture", &all->l, &at, "Choose", 0)) >= 0) {
        picture_send(found_path(all, i), all->l.name[i], to);
    }
    free(all);
}

/* --- the account --- */

/* What the server says to it, and what the user does then: 0 if they give up */
static int cm_refused(void)
{
    char again[SYNC_PASS + 1] = "", was[sizeof arena.refused];

    strcpy(was, arena.refused);
    arena.refused[0] = 0;
    if (!strcmp(was, "old")) {
        message("Arena", "This server does not know the Arena app yet. PhantomLink's server has to be brought up to date.");
        return 0;
    }
    if (!strcmp(was, "unknown")) {
        snprintf(text, sizeof text, "There is no account \"%s\" yet.\n\nA new one belongs to this N-Gage and is the same in every N-Gage Arena game that plays over PhantomLink.", sync_.name);
        message("New account", text);
        if (sure("New account?", "No, change the name", "Yes, create it")) {
            way.what = "The password once more";
            if (!write_text(again, "Create", SYNC_PASS, TEXT_PLAIN)) {
                way.what = NULL;
                return 0;
            }
            way.what = NULL;
            if (!strcmp(again, sync_.pass)) {
                arena_start(1);
                return 1;
            }
            message("New account", "The two passwords are different.");
        }
    } else {
        message("Arena", !strcmp(was, "device")  ? "This account belongs to another N-Gage."
                         : !strcmp(was, "owner") ? "This N-Gage has an account already, with another name. Each N-Gage can have one."
                         : !strcmp(was, "full")  ? "The server has no room for another account."
                         : !strcmp(was, "name")  ? "The server does not take this name."
                                                 : "The password is wrong.");
    }
    if (!sync_account()) {
        return 0;
    }
    arena_begin();
    return 1;
}

static void cm_welcome(void)
{
    cm_clear(2);
    ng_icon((NG_W - 24) / 2, 30, ng_icon_users_round_collaboration, CM_GOLD);
    text_box(68, NG_TEXT, "Meet everybody who plays over PhantomLink: see who is online and write to them.\n\nUse the name and password of your N-Gage Arena account. A new name makes a new account.");
    cm_bars("Arena", "Sign in", "Back", cm_color());
    ng_show();
}

static void cm_account(void)
{
    int key;

    do {
        cm_clear(2);
        ng_rect(6, 24, NG_W - 12, 160, CM_DARK);
        ng_rect(6, 24, NG_W - 12, 1, CM_GOLD);
        ng_rect(6, 183, NG_W - 12, 1, CM_GOLD);
        ng_icon((NG_W - 24) / 2, 32, ng_icon_circle_user_round, CM_GOLD);
        ng_text_mid(&ng_large, 8, 62, NG_W - 16, NG_TEXT, shown_name(arena.name));
        ng_text_mid(&ng_small, 8, 84, NG_W - 16, CM_CREAM, cm_state());
        if (arena.state == ARENA_ONLINE) {
            snprintf(text, sizeof text, "%d online, %d in all", arena_count_online() + 1, arena.total);
            ng_text_mid(&ng_small, 8, 100, NG_W - 16, NG_TEXT, text);
        }
        ng_text_mid(&ng_small, 8, 126, NG_W - 16, CM_DIM, "The same account is");
        ng_text_mid(&ng_small, 8, 138, NG_W - 16, CM_DIM, "yours in all N-Gage");
        ng_text_mid(&ng_small, 8, 150, NG_W - 16, CM_DIM, "Arena games here.");
        cm_bars("Account", "", "Back", cm_color());
        ng_show();
        key = ui_key(10000);
    } while (!is_back(key));
}

static void cm_options(void)
{
    static List l;
    int at = 0, i;

    for (;;) {
        l.n = 0;
        list_add(&l, arena.wanted ? "Sign out" : "Sign in");
        list_add(&l, "Delete all messages");
        list_add(&l, "The bridge");
        i = list_run("Arena", &l, &at, "Choose", 0);
        if (i == 0) {
            if (arena.wanted) {
                arena_stop();
                arena_stay(0);
            } else {
                arena_begin();
                arena_stay(1);
            }
            return;
        } else if (i == 1) {
            if (sure("Delete all?", "No, keep them", "Yes, delete them")) {
                arena_forget(NULL);
                kept(arena_save());
            }
        } else if (i == 2) {
            phantom_link();
        } else {
            return;
        }
    }
}

/* Five tiles in a cross, as in the Arena's menus: the rocker goes to the one that way. */
static void cm_home(void)
{
    static const struct
    {
        const char *name;
        const unsigned char *icon;
        signed char x, y;
    } tiles[] = {
        { "Online", ng_icon_users_round_collaboration, 0, 0 },
        { "Messages", ng_icon_message_circle, 0, -1 },
        { "Everyone", ng_icon_users, -1, 0 },
        { "Account", ng_icon_circle_user_round, 1, 0 },
        { "Options", ng_icon_settings, 0, 1 },
    };
    int at = 0, i, key;

    card_look();
    sync_account_load();
    if (access(BRIDGE_FILE, F_OK)) {
        message("Arena", "The Arena is at a PhantomLink server, and the way there is a bridge near the phone. Choose one first.");
        phantom_link();
        if (access(BRIDGE_FILE, F_OK)) {
            return;
        }
    }
    if (!sync_.name[0]) {
        do {
            cm_welcome();
            key = ui_key(-1);
            if (is_back(key)) {
                return;
            }
        } while (!is_ok(key));
        if (!sync_account()) {
            return;
        }
    }
    if (!arena.wanted) {
        arena_begin();
    } else if (arena.state == ARENA_OFF) { /* now, and not in some minutes */
        arena.tries = 0;
        arena.again = ng_ms();
    }
    for (;;) {
        char label[NAME];

        if (arena.refused[0] && !cm_refused()) {
            return;
        }
        if (arena.created) {
            arena.created = 0;
            snprintf(text, sizeof text, "Welcome, %s!\n\nYour account is ready. It is also yours in the N-Gage Arena games: use the same name and password there.\n\nYou stay online until you sign out in Options, also when this page is closed.", shown_name(arena.name));
            message("Arena", text);
        }
        if (arena.state == ARENA_ONLINE && access(ARENA_DIR "online", F_OK) && store_mounted) {
            arena_stay(1);
        }
        cm_clear(1);
        for (i = 0; i < 5; i++) {
            int x = NG_W / 2 + tiles[i].x * 60, y = STAGE_Y + tiles[i].y * (tiles[i].y < 0 ? 62 : 68), on = i == at;
            int h = i ? 42 : 52; /* the middle one has a row more, for how many there are */

            if (i || on) { /* where nothing is chosen, the middle is the bright stage */
                ng_rect(x - 27, y - h / 2, 54, h, on ? CM_CREAM : CM_GOLD);
                ng_rect(x - 26, y - h / 2 + 1, 52, h - 2, on ? CM_RED : CM_DARK);
            }
            ng_icon(x - 12, y - h / 2 + 3, tiles[i].icon, on ? NG_TEXT : i ? CM_GOLD
                                                                           : 0x610);
            ng_text_mid(&ng_small, x - 26, y - h / 2 + 28, 53, i || on ? NG_TEXT : 0x410, tiles[i].name);
            if (!i && arena.state == ARENA_ONLINE) {
                snprintf(label, sizeof label, "%d", arena_count_online());
                ng_text_mid(&ng_small, x - 26, y - h / 2 + 39, 53, on ? CM_CREAM : 0x410, label);
            }
            if (i == 1 && arena_unread(NULL)) {
                unread_sign(x + 29, y - h / 2, arena_unread(NULL));
            }
        }
        cm_bars(arena.state == ARENA_ONLINE ? shown_name(arena.name) : cm_state(), "Open", "Back", cm_color());
        ng_show();
        key = ui_key(10000);
        if (key == KEY_UP || key == KEY_DOWN || key == KEY_LEFT || key == KEY_RIGHT) {
            int x = tiles[at].x + (key == KEY_RIGHT) - (key == KEY_LEFT), y = tiles[at].y + (key == KEY_DOWN) - (key == KEY_UP);

            if (x && y) { /* no tile in the corners: on to the outer one that way */
                x -= tiles[at].x;
                y -= tiles[at].y;
            }
            for (i = 0; i < 5; i++) {
                if (tiles[i].x == x && tiles[i].y == y) {
                    at = i;
                    break;
                }
            }
        } else if (is_ok(key)) {
            if (at == 3) {
                cm_account();
            } else if (at == 4) {
                cm_options();
            } else {
                cm_list(!at ? CM_ONLINE : at == 1 ? CM_TALKS
                                                  : CM_EVERYONE);
            }
        } else if (is_back(key)) {
            return;
        }
    }
}

/* The picture behind the pages is there only while they are. */
static void arena_app(void)
{
    cm_ground = malloc(sizeof *cm_ground);
    if (cm_ground) {
        cm_ground->kind = 0;
    }
    arena_shown = 1;
    cm_home();
    arena_shown = 0;
    free(cm_ground);
    cm_ground = NULL;
}

/*
 * Linux' log. A line of it is "<6>[    4.331431] mmc0: new MMC card": here a
 * heading for each second, and the text wrapped between words, with a dot in
 * front of each message and another colour for what went wrong.
 */
#define LOG_CHARS ((NG_W - 12) / 6)
#define LOG_ROWS  1500

typedef struct
{
    const char *at; /* NULL: a heading */
    unsigned short n;
    signed char level; /* of the message's first row, otherwise -1 */
    unsigned char bad;
    int second;
} LogRow;

static LogRow log_row[LOG_ROWS];

static int log_rows(int bad_only)
{
    const char *p, *next;
    int n = 0, second = -1;

    for (p = text; *p; p = next) {
        const char *q = p, *end = strchr(p, '\n');
        int level = 6, at, first = 1;

        end = end ? end : p + strlen(p);
        next = *end ? end + 1 : end;
        if (*q == '<') {
            level = atoi(q + 1) & 7;
            q = strchr(q, '>');
            q = q && q < end ? q + 1 : p;
        }
        at = second < 0 ? 0 : second;
        if (*q == '[') {
            const char *e = strchr(q, ']');

            if (e && e < end) {
                for (q++; *q == ' '; q++) {
                }
                at = atoi(q);
                q = e + 1;
            }
        }
        while (end > q && end[-1] == ' ') {
            end--;
        }
        while (q < end && *q == ' ') {
            q++;
        }
        /* 7 is for those who look for a fault in Linux itself. */
        if (q == end || level > (bad_only ? 4 : 6)) {
            continue;
        }
        if (at != second && n < LOG_ROWS) {
            log_row[n].at = NULL;
            log_row[n++].second = second = at;
        }
        while (q < end && n < LOG_ROWS) {
            int len = (int)(end - q), k;

            if (len > LOG_CHARS) {
                for (k = LOG_CHARS; k > LOG_CHARS / 2 && q[k] != ' '; k--) {
                }
                len = k > LOG_CHARS / 2 ? k : LOG_CHARS;
            }
            log_row[n].at = q;
            log_row[n].n = (unsigned short)len;
            log_row[n].bad = level < 4 ? 2 : level == 4;
            log_row[n++].level = (signed char)(first ? level : -1);
            first = 0;
            for (q += len; q < end && *q == ' '; q++) {
            }
        }
    }
    return n;
}

/* What Linux has of it now, into text */
static void log_read(void)
{
    int n = (int)syscall(__NR_syslog, 3, text, sizeof text - 1);

    text[n > 0 ? n : 0] = 0;
}

/*
 * For a fault that a restart ends, as the log is gone then: with the setting, it goes to
 * nglinux/logs/1.txt on the card, and those of the starts before are 2.txt to 5.txt. Once
 * a minute if there is something new, and when the phone goes off. Not while a program is
 * in front, which may be writing to the card itself. 0, or -1 if it could not be written.
 */
#define LOGS      STORE "logs/"
#define LOGS_KEPT 5
#define LOG_EVERY 60000           /* ms */
#define LOG_BEGUN "/log.kept"     /* there once this start has its file */
#define LOG_SIZE  ((1 << 14) + 1) /* CONFIG_LOG_BUF_SHIFT */

static void log_name(char *path, int i)
{
    strcpy(path, LOGS "1.txt");
    path[sizeof LOGS - 1] = (char)('0' + i);
}

static int log_keep(int now)
{
    static Store s;
    static unsigned int last, had;
    unsigned int sum = 2166136261u;
    char from[sizeof LOGS + 8], to[sizeof LOGS + 8], *b;
    int i, n, r = 0;

    if (!set.logs || !store_mounted || (!now && (program || calling || busy || music_plays() || ng_ms() - last < LOG_EVERY))) {
        return set.logs && !store_mounted ? -1 : 0;
    }
    last = ng_ms();
    b = malloc(LOG_SIZE);
    if (!b) {
        return -1;
    }
    n = (int)syscall(__NR_syslog, 3, b, LOG_SIZE - 1);
    b[n > 0 ? n : 0] = 0;
    for (i = 0; b[i]; i++) {
        sum = (sum ^ (unsigned char)b[i]) * 16777619u;
    }
    if (sum != had) {
        r = store_begin(&s);
        if (!r) {
            mkdir(LOGS, 0755);
            if (access(LOG_BEGUN, F_OK)) {
                for (i = LOGS_KEPT - 1; i; i--) {
                    log_name(from, i);
                    log_name(to, i + 1);
                    if (!access(from, F_OK)) {
                        store_rename(from, to);
                    }
                }
                close(open(LOG_BEGUN, O_WRONLY | O_CREAT, 0644));
            }
            store_text(&s, "PhantomOS " PHANTOMOS_VERSION ", " PHANTOMOS_DATE "\r\n");
            store_text(&s, b);
            log_name(to, 1);
            r = store_end(&s, to, NULL);
        }
        had = r ? had : sum;
    }
    free(b);
    return r;
}

/* The parts that belong to the message; a line says so if one is missing */
static void log_join(const Mail *from)
{
    int of, id, of2, id2, i, k;
    Mail first = *from;

    text[0] = 0;
    if (!arena_part(first.text, &of, &id)) {
        return;
    }
    for (k = 1; k <= of; k++) {
        for (i = 0; i < arena.mails; i++) {
            const Mail *m = &arena.mail[i];

            if (cm_same(m, first.who) && (m->state < MAIL_NEW) == (first.state < MAIL_NEW) && arena_part(m->text, &of2, &id2) == k && of2 == of && id2 == id) {
                strlcat(text, strchr(m->text, '\n') + 1, sizeof text);
                break;
            }
        }
        if (i == arena.mails) {
            strlcat(text, "<4>[0]A part of the log is missing here.\n", sizeof text);
        }
    }
}

static int log_old; /* the page shows this one of those on the card; 0: it does not */

/* A log that came in Arena, from that message on, or one of this phone: into text */
static void log_get(const Mail *from)
{
    char path[sizeof LOGS + 8];

    if (from) {
        log_join(from);
    } else if (log_old) {
        log_name(path, log_old);
        read_file(path, text, sizeof text);
    } else {
        log_read();
    }
}

/* The whole log, for a computer: nglinux/log.txt */
static void log_save(const Mail *from)
{
    static Store s;

    log_get(from);
    if (!store_begin(&s)) {
        store_text(&s, from ? "A log that came in Arena\r\n" : log_old ? "" /* it has that line */
                                                                       : "PhantomOS " PHANTOMOS_VERSION ", " PHANTOMOS_DATE "\r\n");
        store_text(&s, text);
        if (!store_end(&s, STORE "log.txt", NULL)) {
            message("Log", "It is in nglinux/log.txt on the memory card. Attach that file to a report on GitHub, for example.\n\nngage-link gets it without taking the card out.");
            return;
        }
    }
    message("Log", "The memory card cannot be written to.");
}

/* The end of the log, or of its problems, as messages to somebody in Arena. Each has whole
 * lines, "<6>[4] mmc0: new MMC card", for the same page to show them there. */
static void log_send(int bad_only)
{
    static char part[ARENA_PARTS][ARENA_WRITE + 1];
    char who[ARENA_NAME + 1] = "", b[ARENA_WRITE - 30], title[ARENA_NAME + 12];
    int i, n = 0, id = (int)(ng_ms() % 9000) + 1000, room = ARENA_WRITE - 20, size = 0; /* 20: "Log 20/20 #1234\n" */
    const char *p, *end;

    if (arena.state != ARENA_ONLINE) {
        message("Send the log", "Sign in to Arena first: the log goes to one of its users.");
        return;
    }
    log_get(NULL);
    memset(part, 0, sizeof part);
    /* From the end, so part[0] is the last one and each line goes before the others */
    for (end = text + strlen(text); end > text; end = p) {
        const char *q, *time;
        int level = 6, k;

        for (p = end - 1; p > text && p[-1] != '\n'; p--) {
        }
        q = p;
        if (*q == '<') {
            level = atoi(q + 1) & 7;
            for (; q < end && *q != '>'; q++) {
            }
            q++;
        }
        if (q >= end || level > (bad_only ? 4 : 6)) {
            continue;
        }
        time = *q == '[' ? q + 1 : NULL;
        for (; time && q < end && *q != ']'; q++) {
        }
        q += time != NULL;
        for (; time && *time == ' '; time++) {
        }
        snprintf(b, sizeof b, "<%d>[%d]", level, time ? atoi(time) : 0);
        k = (int)strlen(b);
        for (; q < end && *q != '\n' && k < (int)sizeof b - 2; q++) {
            b[k++] = *q >= ' ' && *q < 127 ? *q : ' ';
        }
        b[k++] = '\n';
        if (k > size) {
            if (n == ARENA_PARTS) {
                break;
            }
            n++;
            size = room;
        }
        memmove(part[n - 1] + k, part[n - 1], strlen(part[n - 1]) + 1);
        memcpy(part[n - 1], b, (size_t)k);
        size -= k;
    }
    if (!n) {
        message("Send the log", bad_only ? "There are no problems to send." : "There is nothing yet.");
        return;
    }
    cm_choose(who);
    if (!who[0]) {
        return;
    }
    message("Send the log", "It says what the phone and its programs did, and can have names of files and of Bluetooth devices. It goes through PhantomLink's server.");
    snprintf(title, sizeof title, "Send to %s?", shown_name(who));
    if (!sure(title, "No, do not send it", "Yes, send it")) {
        return;
    }
    for (i = 1; i <= n; i++) {
        snprintf(b, sizeof b, "Log %d/%d #%d\n", i, n, id);
        memmove(part[n - i] + strlen(b), part[n - i], strlen(part[n - i]) + 1);
        memcpy(part[n - i], b, strlen(b));
        arena_write(who, part[n - i]);
    }
    if (arena_save()) {
        not_kept();
    }
    message("Send the log", "It is on its way. It opens there like the log here.");
}

/* Those of the starts before this one */
static void log_earlier(void)
{
    static List l;
    char path[sizeof LOGS + 8], b[24];
    int at = 0, i, one = access(LOG_BEGUN, F_OK) ? 1 : 2; /* 1.txt is still from before */

    for (;;) {
        l.n = 0;
        for (i = one; i <= LOGS_KEPT; i++) {
            log_name(path, i);
            if (access(path, F_OK)) {
                break;
            }
            snprintf(b, sizeof b, i == one ? "The start before" : "%d starts before", i - one + 1);
            list_add(&l, b);
        }
        if (!l.n) {
            message("Earlier logs", "There are none yet. With \"Keep after restart\" on, the log of each start stays on the memory card, for the last five.");
            return;
        }
        i = list_run("Earlier logs", &l, &at, "Open", 0);
        if (i < 0) {
            return;
        }
        log_old = one + i;
        log_page("", NULL);
        log_old = 0;
    }
}

static void log_page(const char *who, const Mail *from)
{
    static const unsigned short color[] = { NG_TEXT, NG_ACCENT, NG_RED };
    static List l;
    char title[ARENA_NAME + 8] = "Log";
    int bad_only = 0, rows, top, i, j;

    if (from) {
        snprintf(title, sizeof title, "Log: %s", shown_name(who));
    }
    log_get(from);
    rows = log_rows(0);
    top = rows; /* the newest, at the end */
    for (;;) {
        int key;

        if (top > rows - LINES) {
            top = rows - LINES;
        }
        if (top < 0) {
            top = 0;
        }
        frame(bad_only && !from ? "Problems" : title, "Options", "Back");
        if (!rows) {
            ng_text(&ng_small, 8, TOP + 8, NG_W, NG_DIM, bad_only ? "No problems" : "Nothing yet");
        }
        for (i = 0; i < LINES && top + i < rows; i++) {
            const LogRow *r = &log_row[top + i];
            int y = TOP + 1 + i * LINE;
            char b[LOG_CHARS + 1];

            if (!r->at) {
                snprintf(b, sizeof b, "%d:%d%d", r->second / 60, r->second / 10 % 6, r->second % 10);
                ng_text(&ng_small, 2, y, NG_W, NG_DIM, b);
                j = 2 + (int)strlen(b) * 6 + 4;
                ng_rect(j, y + 5, NG_W - 6 - j, 1, NG_SELECT);
                continue;
            }
            for (j = 0; j < r->n; j++) {
                b[j] = r->at[j] >= ' ' && r->at[j] < 127 ? r->at[j] : ' ';
            }
            b[j] = 0;
            if (r->level >= 0) {
                ng_rect(2, y + 4, 2, 2, r->bad ? color[r->bad] : NG_ACCENT);
            }
            ng_text(&ng_small, 8, y, NG_W, color[r->bad], b);
        }
        if (rows > LINES) { /* where in the log */
            j = AREA * LINES / rows;
            j = j < 8 ? 8 : j;
            ng_rect(NG_W - 2, TOP + (AREA - j) * top / (rows - LINES), 2, j, NG_SILVER);
        }
        ng_show();
        key = ui_key(-1);
        if (key == KEY_UP || key == KEY_LEFT) {
            top -= key == KEY_UP ? 1 : LINES - 1;
        } else if (key == KEY_DOWN || key == KEY_RIGHT) {
            top += key == KEY_DOWN ? 1 : LINES - 1;
        } else if (key == NG_LSOFT) {
            l.n = i = 0;
            list_add(&l, bad_only ? "Show everything" : "Show problems only");
            list_add(&l, "Save on the card");
            if (!from) {
                list_add(&l, "Send in Arena");
            }
            if (!from && !log_old) {
                list_add(&l, set.logs ? "Keep after restart: on" : "Keep after restart: off");
                list_add(&l, "Earlier logs");
            }
            i = list_run("Log", &l, &i, "Choose", 0);
            if (i < 0) {
                continue;
            }
            if (!i) {
                bad_only = !bad_only;
            } else if (i == 1) {
                log_save(from);
            } else if (i == 2) {
                log_send(bad_only);
            } else if (i == 3) {
                set.logs = !set.logs;
                kept(set_save() || log_keep(1));
            } else {
                log_earlier();
            }
            log_get(from); /* other pages use the same memory */
            rows = log_rows(bad_only);
            top = rows;
        } else if (is_back(key)) {
            return;
        }
    }
}

static void kernel_log(void) { log_page("", NULL); }

/* The calculator (calc.h). The digits type, the rocker chooses what is on the
 * screen, star is the point and hash is =. */
typedef struct CalcButton
{
    const char *name;
    CalcKey key;
} CalcButton;

static void calculator(void)
{
    static const CalcButton normal[] = {
        { "/", CALC_DIV },
        { "x", CALC_MUL },
        { "-", CALC_SUB },
        { "+", CALC_ADD },
        { "+/-", CALC_NEG },
        { "%", CALC_MOD },
        { "Clear", CALC_CLEAR },
        { "=", CALC_EQUALS },
    };
    static const CalcButton bits[] = {
        { "A", CALC_DIGIT + 10 },
        { "B", CALC_DIGIT + 11 },
        { "C", CALC_DIGIT + 12 },
        { "D", CALC_DIGIT + 13 },
        { "E", CALC_DIGIT + 14 },
        { "F", CALC_DIGIT + 15 },
        { "AND", CALC_AND },
        { "OR", CALC_OR },
        { "XOR", CALC_XOR },
        { "NOT", CALC_NOT },
        { "<<", CALC_SHL },
        { ">>", CALC_SHR },
        { "/", CALC_DIV },
        { "x", CALC_MUL },
        { "-", CALC_SUB },
        { "+", CALC_ADD },
        { "%", CALC_MOD },
        { "=", CALC_EQUALS },
    };
    static const struct
    {
        int base;
        const char *name;
    } modes[] = { { 0, "Normal" }, { 16, "Hex" }, { 10, "Dec" }, { 8, "Oct" }, { 2, "Bin" } };
    static const unsigned char next[] = { 1, 4, 0, 2, 3 }; /* Dec last: it keeps the sign */
    static Calc c;                                         /* stays until the restart */
    static int mode, at = 7;

    for (;;) {
        const CalcButton *button = mode ? bits : normal;
        int columns = mode ? 6 : 4, buttons = mode ? 18 : 8, w = NG_W / columns, h = mode ? 24 : 32, i, key;
        int top = NG_H_PX - BOTTOM - buttons / columns * h;
        char b[CALC_TEXT + 8];

        frame(mode ? modes[mode].name : "Calc", modes[next[mode]].name, "Back");
        calc_first_text(&c, b);
        ng_text(&ng_small, NG_W - 6 - 6 * (int)strlen(b), TOP + 5, NG_W, NG_DIM, b);
        if (c.error) {
            ng_text_mid(&ng_large, 0, TOP + (mode ? 40 : 42), NG_W, NG_RED, c.error);
        } else if (!mode) {
            calc_text(&c, b);
            ng_text(&ng_large, NG_W - 6 - 8 * (int)strlen(b), TOP + 42, NG_W, NG_TEXT, b);
        } else {
            for (i = 1; i < 5; i++) {
                int y = TOP + 18 + (i - 1) * 15, j, n;

                if (i == mode) {
                    ng_rect(0, y - 2, NG_W, i == 4 ? 27 : 14, NG_SELECT);
                    ng_rect(0, y - 2, 3, i == 4 ? 27 : 14, NG_ACCENT);
                }
                ng_text(&ng_small, 8, y, NG_W, NG_DIM, modes[i].name);
                if (i < 4) {
                    calc_base_text(c.u, modes[i].base, b);
                    n = (int)strlen(b);
                    ng_text(&ng_small, NG_W - 6 - 6 * n, y, NG_W, NG_TEXT, b);
                    continue;
                }
                for (j = n = 0; j < 32; j++) { /* two lines, in groups of 4 */
                    b[n++] = (char)('0' + (c.u >> (31 - j) & 1u));
                    if (j % 16 == 15) {
                        b[n] = 0;
                        ng_text(&ng_small, NG_W - 6 - 6 * n, y + j / 16 * 12, NG_W, NG_TEXT, b);
                        n = 0;
                    } else if (j % 4 == 3) {
                        b[n++] = ' ';
                    }
                }
            }
        }
        for (i = 0; i < buttons; i++) {
            int x = i % columns * w + (NG_W - columns * w) / 2, y = top + i / columns * h;
            int off = button[i].key >= CALC_DIGIT && mode != 1;

            ng_rect(x + 1, y + 1, w - 2, h - 2, i == at ? NG_ACCENT : NG_SELECT);
            if (i == at) {
                ng_rect(x + 2, y + 2, w - 4, h - 4, NG_SELECT);
            }
            ng_text_mid(&ng_small, x, y + h / 2 - 5, w, off ? NG_DIM : i == at ? NG_ACCENT
                                                                               : NG_TEXT,
                        button[i].name);
        }
        ng_show();
        key = ui_key(-1);
        if (key == KEY_LEFT) {
            at = at ? at - 1 : buttons - 1;
        } else if (key == KEY_RIGHT) {
            at = at + 1 < buttons ? at + 1 : 0;
        } else if (key == KEY_UP) {
            at = at >= columns ? at - columns : at + buttons - columns;
        } else if (key == KEY_DOWN) {
            at = at + columns < buttons ? at + columns : at + columns - buttons;
        } else if (key == KEY_ENTER) {
            calc_key(&c, button[at].key);
        } else if (key == KEY_NUMERIC_STAR) {
            calc_key(&c, CALC_POINT);
        } else if (key == KEY_NUMERIC_POUND) {
            calc_key(&c, CALC_EQUALS);
        } else if (key == NG_CLEAR) {
            calc_key(&c, CALC_DELETE);
        } else if (key == NG_LSOFT) {
            int was = mode;

            mode = next[mode];
            calc_base(&c, modes[mode].base);
            if (!was != !mode) {
                at = mode ? 17 : 7; /* = */
            }
        } else if (digit(key)) {
            calc_key(&c, (CalcKey)(CALC_DIGIT + digit(key) - '0'));
        } else if (is_back(key)) {
            return;
        }
    }
}

/* --- settings --- */

static void ringtone(void)
{
    static List l, found;
    int at = 0, i;

    l.n = 0;
    for (i = 0; i < RING_TUNES; i++) {
        list_add(&l, ring_tunes[i].name);
    }
    if (store_mounted) {
        list_dir(RING_DIR, &found);
        for (i = 0; i < found.n; i++) {
            const char *name = found.name[i];
            int n = (int)strlen(name);

            if (n > 4 && name[n - 4] == '.' && (name[n - 3] | 32) == 'w' && (name[n - 2] | 32) == 'a' && (name[n - 1] | 32) == 'v') {
                list_add(&l, name);
            }
        }
    }
    for (i = 0; i < l.n; i++) {
        if (!strcmp(l.name[i], set.tune)) {
            at = i;
        }
    }
    l.is = at + 1;
    while ((i = list_run("Ringtone", &l, &at, "Choose", 0)) >= 0) {
        char path[sizeof RING_DIR + NAME];

        snprintf(path, sizeof path, RING_DIR "%s", l.name[i]);
        if (i >= RING_TUNES && !ring_playable(path)) {
            ring_stop();
            message("Ringtone", "Only WAV files with PCM sound, 8 or 16 bits, can be played.");
            continue;
        }
        strlcpy(set.tune, l.name[i], sizeof set.tune);
        l.is = i + 1;
        ring_try();
    }
    ring_stop();
}

static void volume(int message)
{
    static List l;
    int *is = message ? &set.message : &set.volume, at = *is, i;
    char b[4];

    l.n = 0;
    list_add(&l, "Off");
    for (i = 1; i <= SET_LOUDEST; i++) {
        snprintf(b, sizeof b, "%d", i);
        list_add(&l, b);
    }
    l.is = at + 1;
    while ((i = list_run(message ? "Message volume" : "Ringtone volume", &l, &at, "Choose", 0)) >= 0) {
        *is = i;
        l.is = i + 1;
        if (message) {
            ring_message(RING_BOTH);
        } else {
            ring_try();
        }
    }
    ring_stop();
}

static void volume_name(char *to, int size, const char *what, int n)
{
    if (n) {
        snprintf(to, (size_t)size, "%s: %d", what, n);
    } else {
        snprintf(to, (size_t)size, "%s: off", what);
    }
}

static const char *vibration_name(int n)
{
    static const char *const names[] = { "off", "soft", "medium", "strong" };

    return names[n];
}

static void vibration(void)
{
    static List l;
    int at = set.vibration, i;

    l.n = 0;
    for (i = 0; i <= VIBRATION_MOST; i++) {
        list_add(&l, vibration_name(i));
    }
    l.is = at + 1;
    while ((i = list_run("Vibration", &l, &at, "Choose", 0)) >= 0) {
        set.vibration = i;
        l.is = i + 1;
        vibrate_once(vibration_strength[i]);
    }
}

static void light_time(void)
{
    static const int seconds[] = { 5, 10, 15, 30, 60, 120 };
    static List l;
    int at = 0, i;
    char b[24];

    l.n = 0;
    for (i = 0; i < 6; i++) {
        snprintf(b, sizeof b, "%d seconds", seconds[i]);
        list_add(&l, b);
        if (seconds[i] <= set.light) {
            at = i;
        }
    }
    l.is = at + 1;
    i = list_run("Light", &l, &at, "Choose", 0);
    if (i >= 0) {
        set_light(seconds[i]);
    }
}

/* Each one shows itself while it is chosen from. */
static void brightness(void)
{
    static List l;
    int at = set.bright - 1, i, was = set.bright;
    char b[12];

    l.n = 0;
    for (i = 1; i <= 5; i++) {
        snprintf(b, sizeof b, "%d of 5", i);
        list_add(&l, b);
    }
    l.is = at + 1;
    do {
        if (at + 1 != set.bright) { /* each time turns the light on for longer */
            set_bright(at + 1);
        }
        i = list_run("Brightness", &l, &at, "Choose", MOVES);
    } while (i == -2);
    set_bright(i >= 0 ? i + 1 : was);
}

static const char *screen_name(int seconds)
{
    return seconds < 0 ? "never" : !seconds    ? "with the light"
                               : seconds == 60 ? "1 minute later"
                                               : "5 minutes later";
}

static void screen_time(void)
{
    static const int seconds[] = { 0, 60, 300, -1 };
    static List l;
    int at = 0, i;

    l.n = 0;
    for (i = 0; i < 4; i++) {
        list_add(&l, screen_name(seconds[i]));
        if (seconds[i] == set.screen) {
            at = i;
        }
    }
    l.is = at + 1;
    i = list_run("Screen off", &l, &at, "Choose", 0);
    if (i >= 0) {
        set.screen = seconds[i];
    }
}

static const char *lock_name(int minutes)
{
    return !minutes ? "by hand" : minutes == 1 ? "1 minute"
                              : minutes == 2   ? "2 minutes"
                                               : "5 minutes";
}

static void lock_time(void)
{
    static const int minutes[] = { 0, 1, 2, 5 };
    static List l;
    int at = 0, i;

    l.n = 0;
    for (i = 0; i < 4; i++) {
        list_add(&l, lock_name(minutes[i]));
        if (minutes[i] == set.lock) {
            at = i;
        }
    }
    l.is = at + 1;
    i = list_run("Keypad lock", &l, &at, "Choose", 0);
    if (i >= 0) {
        set.lock = minutes[i];
    }
}

/* Digits type over what is there, as in "07:00", and the rocker goes from one to the next:
 * 1 once "good" takes it. */
static int type_digits(const char *title, const char *hint, char *b, int (*good)(const char *))
{
    char one[2] = "";
    int at = 0, i, n = (int)strlen(b), left = (NG_W - n * 10) / 2, wrong = 0;

    for (;;) {
        int key, step;

        frame(title, "Save", "Back");
        ng_text_mid(&ng_small, 0, 50, NG_W, NG_DIM, hint);
        ng_rect(left + at * 10, 73, 10, 22, NG_SELECT);
        ng_rect(left + at * 10, 95, 10, 2, NG_ACCENT);
        for (i = 0; b[i]; i++) {
            one[0] = b[i];
            ng_text_mid(&ng_large, left + i * 10, 76, 10, NG_TEXT, one);
        }
        if (wrong) {
            ng_text_mid(&ng_small, 0, 120, NG_W, NG_ACCENT, "There is no such time");
        }
        ng_show();
        key = ui_key(-1);
        step = digit(key) >= '0' || key == KEY_RIGHT ? 1 : key == KEY_LEFT ? -1
                                                                           : 0;
        if (digit(key) >= '0') {
            b[at] = digit(key);
            wrong = 0;
        }
        for (i = at + step; step && i >= 0 && i < n; i += step) {
            if (b[i] >= '0' && b[i] <= '9') {
                at = i;
                break;
            }
        }
        if (key == NG_LSOFT || key == NG_OK) {
            if (good(b)) {
                return 1;
            }
            wrong = 1;
        } else if (is_back(key)) {
            return 0;
        }
    }
}

static int good_date(const char *b)
{
    Date d;

    return date_read(b, &d);
}

static int good_time(const char *b) { return alarm_time(b) >= 0; }

static void set_time(void)
{
    char b[DATE_TEXT];
    Date d;

    clock_now(&d);
    if (!clock_dated(&d)) { /* the day is not known, the time may be */
        d.year = 2026;
        d.month = d.day = 1;
    }
    date_text(&d, b);
    if (type_digits("Date and time", "Day, month, year, time", b, good_date)) {
        date_read(b, &d);
        clock_set(date_seconds(&d) - clock_found());
        clock_guess();
    }
}

static void game_speed(void)
{
    static const int mhz[] = { 104, 123, 130, 147 };
    static List l;
    int at = 0, i;
    char b[24];

    l.n = 0;
    for (i = 0; i < 4; i++) {
        snprintf(b, sizeof b, i ? "%d MHz" : "%d MHz (normal)", mhz[i]);
        list_add(&l, b);
        if (mhz[i] == set.mhz) {
            at = i;
        }
    }
    l.is = at + 1;
    i = list_run("Speed of games", &l, &at, "Choose", 0);
    if (i >= 0) {
        set.mhz = mhz[i];
    }
}

/* "Writing: Deutsch", "Mixed with: English" */
static void writing_name(char *to, int size, int second)
{
    Language all[KB_LANGUAGES];
    const char *is = second ? set.words2 : set.words;
    int n = is[0] ? kb_languages(all) : 0, i;

    for (i = 0; i < n && strcmp(all[i].file, is); i++) {
    }
    snprintf(to, size, second ? "Mixed with: %s" : "Writing: %s", i < n ? all[i].name : second ? "nothing"
                                                                                               : "no words");
}

/* The words that writing suggests; second: of another language besides */
static void writing(int second)
{
    static List l;
    Language all[KB_LANGUAGES];
    char *is = second ? set.words2 : set.words;
    int n = kb_languages(all), at = 0, i;

    if (!n) {
        message("Writing", "There are no words on the memory card. They are in nglinux/words of nglinux.zip.");
        return;
    }
    if (second && !set.words[0]) {
        message("Writing", "Choose the first language before a second one.");
        return;
    }
    l.n = 0;
    list_add(&l, second ? "Only one language" : "No suggestions");
    for (i = 0; i < n; i++) {
        list_add(&l, all[i].name);
        if (!strcmp(all[i].file, is)) {
            at = i + 1;
        }
    }
    l.is = at + 1;
    i = list_run(second ? "Mixed with" : "Writing", &l, &at, "Choose", 0);
    if (i >= 0) {
        strlcpy(is, i ? all[i - 1].file : "", sizeof set.words);
    }
    if (!set.words[0] || !strcmp(set.words, set.words2)) {
        set.words2[0] = 0;
    }
}

static void time_zone(void)
{
    static List l;
    int at = clock_zone + 1, i;

    l.n = 0;
    list_add(&l, "None, set by hand");
    for (i = 0; i < ZONES; i++) {
        list_add(&l, zones[i].name);
    }
    l.is = at + 1;
    i = list_run("Time zone", &l, &at, "Choose", 0);
    if (i < 0) {
        return;
    }
    clock_zone = i - 1;
    clock_guess();
    clock_follow();
    if (i && !clock_told) {
        message("Time zone", "The clock is set when the phone signs in to the Arena, through a PhantomLink bridge. It then also goes to summer time and back by itself.");
    }
}

static void date_time(void)
{
    static List l;
    int at = 0, i;
    char b[NAME] = "Time zone: ";
    Date d;

    for (;;) {
        l.n = 0;
        if (clock_now(&d) && clock_dated(&d)) {
            date_text(&d, b + 11);
            list_add(&l, b + 11);
        } else {
            list_add(&l, "Set the clock");
        }
        if (clock_zone >= 0) {
            zone_name(b + 11, clock_zone);
        } else {
            strcpy(b + 11, "none");
        }
        list_add(&l, b);
        i = list_run("Date and time", &l, &at, "Change", 0);
        if (i < 0) {
            return;
        }
        if (i) {
            time_zone();
        } else {
            set_time();
        }
    }
}

static void settings(void)
{
    static List l;
    int at = 0, i, sound = !access("/dev/sound", F_OK), phone = ph.fd >= 0; /* a QD has no telephone */
    unsigned int change;
    int zone;
    char b[NAME], was[sizeof set];
    Date d;

    for (;;) {
        memcpy(was, &set, sizeof set);
        change = clock_change;
        zone = clock_zone;
        l.n = 0;
        if (clock_now(&d) && clock_dated(&d)) {
            date_text(&d, b);
            list_add(&l, b);
        } else {
            list_add(&l, "Date and time");
        }
        snprintf(b, sizeof b, "Light: %d seconds", set.light);
        list_add(&l, b);
        snprintf(b, sizeof b, "Brightness: %d of 5", set.bright);
        list_add(&l, b);
        snprintf(b, sizeof b, "Screen off: %s", screen_name(set.screen));
        list_add(&l, b);
        snprintf(b, sizeof b, "Keypad lock: %s", lock_name(set.lock));
        list_add(&l, b);
        snprintf(b, sizeof b, "Games: %d MHz", set.mhz);
        list_add(&l, b);
        list_add(&l, set.fps ? "Games: show FPS" : "Games: no FPS");
        snprintf(b, sizeof b, "Vibration: %s", vibration_name(set.vibration));
        list_add(&l, b);
        writing_name(b, sizeof b, 0);
        list_add(&l, b);
        writing_name(b, sizeof b, 1);
        list_add(&l, b);
        if (phone) {
            snprintf(b, sizeof b, "Ringtone: %s", set.tune[0] ? set.tune : ring_tunes[0].name);
            list_add(&l, b);
            volume_name(b, sizeof b, "Ringtone volume", set.volume);
            list_add(&l, b);
        }
        if (sound) {
            volume_name(b, sizeof b, "Message volume", set.message);
            list_add(&l, b);
        }
        if (phone) {
            list_add(&l, set.deep ? "Deep sleep: on" : "Deep sleep: off"); /* it needs ENOS */
        }
        i = list_run("Settings", &l, &at, "Change", 0);
        if (i < 0) {
            return;
        }
        if (!phone && i >= 10) { /* without the two for calls */
            i += 2;
        }
        if (i == 0) {
            date_time();
        } else if (i == 1) {
            light_time();
        } else if (i == 2) {
            brightness();
        } else if (i == 3) {
            screen_time();
        } else if (i == 4) {
            lock_time();
        } else if (i == 5) {
            game_speed();
        } else if (i == 6) {
            set.fps = !set.fps;
        } else if (i == 7) {
            vibration();
        } else if (i == 8 || i == 9) {
            writing(i == 9);
        } else if (i == 10) {
            ringtone();
        } else if (i < 13) {
            volume(i == 12);
        } else {
            set_deep(!set.deep);
        }
        if (memcmp(was, &set, sizeof set) || change != clock_change || zone != clock_zone) {
            kept(set_save());
        }
    }
}

#define SHOTS STORE "screenshots/"

static int shot_to_file(void *to, const unsigned char *b, int n) { return write(*(int *)to, b, n) != n; }

/* Writes one under the next free name, which gets into path (40): 0, 1 if there is no name
 * left, or -1 */
static int shot_save(unsigned short *px, int w, int h, char *path)
{
    char *digits = path + sizeof SHOTS - 1 + 4;
    int i, fd = -1, bad = 1;
    Shot s;

    strcpy(path, SHOTS "shot000.png");
    for (i = 1; i < 1000; i++) {
        digits[0] = (char)('0' + i / 100);
        digits[1] = (char)('0' + i / 10 % 10);
        digits[2] = (char)('0' + i % 10);
        if (access(path, F_OK)) {
            break;
        }
    }
    if (i < 1000 && store_mounted && !store_writable(1)) {
        mkdir("/card/nglinux", 0755);
        mkdir(SHOTS, 0755);
        fd = open(STORE_NEW, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    }
    if (fd >= 0) {
        s.write = shot_to_file;
        s.to = &fd;
        bad = shot_write(&s, px, w, h);
        bad |= fsync(fd);
        bad |= close(fd);
        bad = bad || store_rename(STORE_NEW, path);
        if (bad) {
            unlink(STORE_NEW);
        }
    }
    store_writable(0);
    return !bad ? 0 : i == 1000 ? 1
                                : -1;
}

/* Screenshot, in Power: what was on the screen before, also of a game, which stands still */
static void screenshot(void)
{
    char path[40], said[100];
    int r = shot_save(shown, NG_W, NG_H_PX, path), key;

    if (r) {
        message("Screenshot", !store_mounted ? "There is no memory card."
                              : r > 0        ? "There are 999 already. Move some of them to a computer."
                                             : "The memory card cannot be written to, or is full.");
        return;
    }
    snprintf(said, sizeof said, "Saved as %s. Pictures, in Apps, shows it.", strrchr(path, '/') + 1);
    do {
        frame("Screenshot", arena.state == ARENA_ONLINE ? "Send" : "", "Back");
        text_box(TOP + 6, NG_TEXT, said);
        ng_show();
        key = ui_key(-1);
        if (key == NG_LSOFT && arena.state == ARENA_ONLINE) {
            picture_send(path, strrchr(path, '/') + 1, NULL);
            return;
        }
    } while (!is_back(key));
}

#define AUTOSTART "/card/System/Programs/SharedDataServer.exe" /* ngboot's, or ngreset's */

static void power(void)
{
    enum
    {
        OFF,
        RESTART,
        SYMBIAN,
        SHOT
    };
    static List l;
    int at = 0, i, fd, running = 0, quiet;

    no_power++;
    l.n = 0;
    list_add(&l, "Switch off");
    list_add(&l, "Restart");
    if (store_mounted && !access(AUTOSTART, F_OK)) {
        list_add(&l, "Symbian");
    }
    quiet = l.n;
    list_add(&l, set.quiet ? "Do not disturb: on" : "Do not disturb: off");
    if (shown) {
        list_add(&l, "Screenshot");
    }
    for (i = 0; i < 8; i++) {
        running += programs[i].pid != 0;
    }
    i = list_run("Power", &l, &at, "Choose", 0);
    if (i == quiet) {
        set.quiet = !set.quiet;
        set_save();
        if (set.quiet) {
            message("Do not disturb", "Calls and messages make no sound now, and messages do not light the screen. Alarms still ring.");
        }
        no_power--;
        return;
    }
    if (shown && i == l.n - 1) {
        i = SHOT; /* there may be no Symbian before it */
    }
    if (i == SHOT) {
        screenshot();
        no_power--;
        return;
    }
    if (i >= 0 && running && !sure(running > 1 ? "End programs?" : "End program?", running > 1 ? "No, they still run" : "No, one still runs", i == OFF ? "Yes, switch off" : "Yes, restart")) {
        i = -1; /* what it has not saved would be lost */
    }
    if (i == SYMBIAN) { /* the autostart deletes the file and lets Symbian start, once */
        fd = store_writable(1) ? -1 : open("/card/ngboot/symbian.txt", O_WRONLY | O_CREAT, 0644);
        if (fd >= 0) {
            close(fd);
        } else {
            store_writable(0);
            message("Power", "The memory card cannot be written to. Hold C while the phone starts to get Symbian.");
            i = -1;
        }
    }
    if (i >= 0) {
        go_down(i == OFF ? LINUX_REBOOT_CMD_POWER_OFF : LINUX_REBOOT_CMD_RESTART);
    }
    no_power--;
}

/* --- home --- */

typedef struct Tile
{
    const char *name;
    void (*open)(void);
    const unsigned char *icon;
} Tile;

#define COLS      3
#define CELL_W    58
#define CELL_H    58
#define TILE_ROWS 3 /* of tiles, on the screen */

static int tile_line; /* the first one on the screen */

/* Scrolls as far as it takes for the chosen one to be there. */
static void tile_scroll(int at, int n)
{
    int line = at / COLS, lines = (n + COLS - 1) / COLS;

    tile_line = tile_line > line ? line : tile_line < line - TILE_ROWS + 1 ? line - TILE_ROWS + 1
                                                                           : tile_line;
    tile_line = tile_line > lines - TILE_ROWS ? lines - TILE_ROWS : tile_line;
    tile_line = tile_line < 0 ? 0 : tile_line;
    if (lines > TILE_ROWS) {
        ng_rect(NG_W - 2, TOP + AREA * tile_line / lines, 2, AREA * TILE_ROWS / lines, NG_DIM);
    }
}

/* One of the tiles, if it is on the screen; without an icon it is a program. */
static void tile(int i, int at, const char *title, const unsigned char *icon)
{
    int line = i / COLS - tile_line, x = i % COLS * CELL_W, y = TOP + 1 + line * CELL_H;
    char name[NAME];

    if (line < 0 || line >= TILE_ROWS) {
        return;
    }
    strlcpy(name, title, sizeof name);
    if (*name >= 'a' && *name <= 'z') { /* programs: the file's name, with a capital */
        *name -= 32;
    }
    if (i == at) {
        ng_rect(x, y, CELL_W, CELL_H, NG_ACCENT);
        ng_rect(x + 1, y + 1, CELL_W - 2, CELL_H - 2, NG_SELECT);
    }
    ng_icon(x + 17, y + 11, icon ? icon : ng_icon_gamepad_2, i == at ? NG_ACCENT : NG_SILVER);
    ng_text_mid(&ng_small, x - 1, y + 42, CELL_W + 2, NG_TEXT, name); /* 10 characters */
}

/* The rocker moves among n tiles. Where the last row has none below or above, it goes to
 * the last one there is. */
static int tile_move(int key, int at, int n)
{
    int last = (n - 1) / COLS * COLS; /* where that row begins */

    switch (key) {
    case KEY_LEFT:
        return at ? at - 1 : n - 1;
    case KEY_RIGHT:
        return at + 1 < n ? at + 1 : 0;
    case KEY_UP:
        return at >= COLS ? at - COLS : last + at < n ? last + at
                                                      : n - 1;
    case KEY_DOWN:
        return at + COLS < n ? at + COLS : at < last ? n - 1
                                                     : at % COLS;
    default:
        return at < n ? at : 0;
    }
}

/* --- games for Symbian --- */

#define MOST 64

static char game_folder[MOST][GAME]; /* sorted by name, as the list is */

/* The folder's name without anything in brackets: "Name (v1.0) (MMC-ID ...)" is "Name" */
static void game_title(char *to, const char *folder)
{
    int n = 0, depth = 0;
    const char *p;

    for (p = folder; *p && n < NAME - 1; p++) {
        if (*p == '(' || *p == '[') {
            depth++;
        } else if (depth && (*p == ')' || *p == ']')) {
            depth--;
        } else if (!depth && (*p != ' ' || (n && to[n - 1] != ' '))) {
            to[n++] = *p;
        }
    }
    while (n && to[n - 1] == ' ') {
        n--;
    }
    to[n] = 0;
    if (!n) {
        strlcpy(to, folder, NAME);
    }
}

/* Whole programs only: one of the games has the first bytes of another beside it */
static int is_there(const char *folder, const char *name, const char *ending, char *path, int size)
{
    unsigned h[34]; /* a Symbian file's start: 4 its mark, 12 and 25 its code's size and place */
    int fd, ok;

    snprintf(path, (size_t)size, "%s/%s/%s%s", folder, name, name, ending);
    fd = open(path, O_RDONLY);
    if (fd < 0) {
        return 0;
    }
    ok = read(fd, h, sizeof h) == (int)sizeof h && h[4] == 0x434f5045 && h[12] + h[25] <= (unsigned)lseek(fd, 0, SEEK_END);
    close(fd);
    return ok;
}

/* Its programs are in system/apps/NAME/NAME.app, or .exe. Most have one. */
static void game_start(const char *title, const char *folder)
{
    static List all, l;
    static char apps_folder[GAME + 40], path[GAME + 2 * NAME + 50];
    int i;

    game_path(apps_folder, sizeof apps_folder, folder);
    strlcat(apps_folder, "/system/apps", sizeof apps_folder);
    list_dir(apps_folder, &all);
    l.n = 0;
    for (i = 0; i < all.n; i++) {
        if (is_there(apps_folder, all.name[i], ".app", path, sizeof path) || is_there(apps_folder, all.name[i], ".exe", path, sizeof path)) {
            list_add(&l, all.name[i]);
        }
    }
    i = 0;
    if (!l.n) {
        message(title, "There is no program in this folder. It needs what the game's card had, with the folder \"system\".");
        return;
    }
    if (l.n > 1 && (i = list_run(title, &l, &i, "Start", 0)) < 0) {
        return;
    }
    if (!is_there(apps_folder, l.name[i], ".app", path, sizeof path)) {
        is_there(apps_folder, l.name[i], ".exe", path, sizeof path);
    }
    game_path(apps_folder, sizeof apps_folder, folder);
    if (is_kingdom(path) && !kingdom_runs()) {
        sync_with_game(apps_folder, 1);
    }
    frame(title, "", "");
    ng_text_mid(&ng_small, 0, 100, NG_W, NG_DIM, "Starting...");
    ng_show(); /* stays until the game draws */
    if (run_with(title, "/bin/epoc", path) == NOT_YET) {
        message(title, "This game does not run on Linux yet.");
    } else if (is_kingdom(path) && !kingdom_runs()) { /* it ended, and is not only in the background */
        sync_with_game(apps_folder, 0);
    }
}

/* Fills game_folder, and the list with their titles */
static void games_find(List *l)
{
    DIR *d;
    struct dirent e, *p;
    int i, n = 0, pass;

    card_look();
    for (pass = 0; pass < 2; pass++) {
        d = opendir(pass ? GAMES_TOO : GAMES);
        while (d && n < MOST && !readdir_r(d, &e, &p) && p) {
            if (e.d_name[0] == '.' || strlen(e.d_name) >= GAME) {
                continue;
            }
            if (pass) { /* programs for tests may lie there, too, without a folder */
                char path[GAME + 40], first[GAME + 40];

                snprintf(path, sizeof path, GAMES_TOO "/%s/system", e.d_name);
                snprintf(first, sizeof first, GAMES "/%s", e.d_name);
                if (access(path, F_OK) || !access(first, F_OK)) {
                    continue;
                }
            }
            for (i = n++; i && later(game_folder[i - 1], e.d_name); i--) {
                strlcpy(game_folder[i], game_folder[i - 1], GAME);
            }
            strlcpy(game_folder[i], e.d_name, GAME);
        }
        if (d) {
            closedir(d);
        }
    }
    l->n = 0;
    for (i = 0; i < n; i++) {
        char title[NAME];

        game_title(title, game_folder[i]);
        list_add(l, title);
    }
}

static int saves_free(const char *title);
static char saves_folder[GAME]; /* the game's */

/* Its folder, with the saves that are in it; not what Saves has copied */
static void game_ask_delete(const char *title, const char *folder)
{
    char path[GAME + 40];

    strlcpy(saves_folder, folder, sizeof saves_folder);
    if (!saves_free(title) || !sure(title, "No, keep it", "Delete it and its saves")) {
        return;
    }
    game_path(path, sizeof path, folder);
    strlcpy(fl.from, path, sizeof fl.from);
    files_do("Delete", files_delete, 0);
}

/* On a QD Select starts the game of the card in Nokia's software, as long as nothing else is
 * on the screen. Here it opens a tile, and held it starts the game with the star, whose
 * folder is in this file. */
#define GAME_STAR STORE "game.txt"

static void game_star(char *folder) /* GAME characters; "" without one */
{
    static Store s;

    char rest[2];

    *folder = 0;
    if (!store_read(&s, GAME_STAR) && store_line(&s, folder, GAME)) {
        while (store_line(&s, rest, sizeof rest)) { /* to the end, which closes it */
        }
    }
}

static int game_star_save(const char *folder)
{
    static Store s;

    if (store_begin(&s)) {
        return -1;
    }
    store_text(&s, folder);
    store_text(&s, "\r\n");
    return store_end(&s, GAME_STAR, NULL);
}

static void games(void)
{
    static List l;
    static int at;
    static char star[GAME];
    unsigned char marks[MOST];

    for (;;) {
        int i;

        games_find(&l);
        if (!l.n) {
            message("Symbian", "Put the folder of each game or program into nglinux/symbian or nglinux/games on the memory card, or open a SIS file in Files.");
            return;
        }
        game_star(star);
        for (i = 0; i < l.n; i++) {
            marks[i] = !strcmp(game_folder[i], star);
        }
        way.stars = is_qd() ? marks : NULL;
        i = list_run_clear("Symbian", &l, &at, "Start", 0);
        way.stars = NULL;
        if (i == -3) {
            game_ask_delete(l.name[at], game_folder[at]);
            continue;
        }
        if (i == -6) {
            kept(game_star_save(marks[at] ? "" : game_folder[at]));
            continue;
        }
        if (i < 0) {
            return;
        }
        game_start(l.name[i], game_folder[i]);
    }
}

/* After Select went down: 1 once it was held, 0 if it goes up before */
static int select_held(void)
{
    struct pollfd p = { ng_keys, POLLIN, 0 };
    unsigned int start = ng_ms();
    int left;

    while ((left = NG_HOLD - (int)(ng_ms() - start)) > 0) {
        NgEvent e;

        if (poll(&p, 1, left) > 0 && read(ng_keys, &e, sizeof e) == sizeof e && e.type == EV_KEY && e.code == NG_OK && !e.value) {
            return 0;
        }
    }
    return 1;
}

static void game_favourite(void)
{
    static char star[GAME];
    char title[NAME], path[GAME + 40];

    card_look();
    game_star(star);
    game_path(path, sizeof path, star);
    if (*star && !access(path, F_OK)) {
        game_title(title, star);
        game_start(title, star);
    } else {
        games();
    }
}

/* --- controller: pad.h sends the keys --- */

static void controller(void)
{
    int draw = 1, was = -1;

    if (pad_open()) {
        message("Gamepad", "Bluetooth does not start.");
        return;
    }
    hear_all(1);
    while (!pad_leaves()) {
        struct pollfd p[4] = { { ng_keys, POLLIN, 0 }, { pad.wait, POLLIN, 0 }, { pad.computer, POLLIN, 0 }, { ph.fd, POLLIN, 0 } };
        char b[16];

        if (draw || was != (pad.computer >= 0)) {
            was = pad.computer >= 0;
            draw = 0;
            frame("Gamepad", "", "");
            ng_icon((NG_W - 24) / 2, 40, ng_icon_gamepad, was ? NG_ACCENT : NG_DIM);
            ng_text_mid(&ng_small, 0, 76, NG_W, NG_TEXT, was ? "The keys go to ngage-emu." : "Waiting for ngage-emu on");
            ng_text_mid(&ng_small, 0, 90, NG_W, NG_TEXT, was ? "" : "a paired computer...");
            ng_rect(8, 126, NG_W - 16, 44, NG_PANEL);
            ng_text_mid(&ng_small, 0, 132, NG_W, NG_ACCENT, "To leave:");
            ng_text_mid(&ng_small, 0, 144, NG_W, NG_TEXT, "hold both softkeys");
            ng_text_mid(&ng_small, 0, 156, NG_W, NG_TEXT, "for a second");
            ng_show();
        }
        poll(p, 4, pad.leaves ? 50 : PAD_BEAT);
        if (p[0].revents) {
            NgEvent e;

            if (read(ng_keys, &e, sizeof e) == sizeof e) {
                pad_event(&e);
            }
        }
        if (p[1].revents) {
            pad_come();
        }
        if (p[2].revents && pad.computer == p[2].fd && read(pad.computer, b, sizeof b) <= 0) {
            pad_lost();
        }
        if (p[3].revents && phone_says()) {
            pad.keys = pad.leaves = 0; /* a call had the keys */
            draw = 1;
        }
        if (ng_ms() - pad.sent >= PAD_BEAT) {
            pad_send();
        }
    }
    pad_close();
    while (ng_key(300)) { /* the softkeys are let go, which nothing else is to see */
    }
}

/* --- saves: saves.h copies them --- */

#define SAVES      STORE "saves" /* a folder for each game, in there one for each copy */
#define SAVES_DATE 20            /* "2026-12-30 15.04.05", the copy's name */

static int saves_run(void)
{
    char what[GAME + 40];
    int i;

    game_path(what, sizeof what, saves_folder);
    strlcat(what, "/", sizeof what);
    for (i = 0; i < 8 && !(programs[i].pid && !strncmp(programs[i].what, what, strlen(what))); i++) {
    }
    return i < 8;
}

/* The dates of the copies, the newest first, as they are called and as to be read */
static void saves_copies(List *names, List *l)
{
    static List all;
    char path[GAME + 40];
    int i, k;

    snprintf(path, sizeof path, SAVES "/%s", saves_folder);
    list_dir(path, &all);
    names->n = l->n = 0;
    for (i = 0; i < all.n; i++) {
        if (strlen(all.name[i]) != SAVES_DATE - 1) { /* one that was not finished */
            continue;
        }
        for (k = names->n; k && strcmp(names->name[k - 1], all.name[i]) < 0; k--) {
            strcpy(names->name[k], names->name[k - 1]);
        }
        strcpy(names->name[k], all.name[i]);
        names->n++;
    }
    for (i = 0; i < names->n; i++) {
        const char *s = names->name[i];
        char t[NAME];

        snprintf(t, sizeof t, "%c%c.%c%c.%c%c%c%c %c%c:%c%c:%c%c", s[8], s[9], s[5], s[6], s[0], s[1], s[2], s[3], s[11], s[12], s[14], s[15], s[17], s[18]);
        list_add(l, t);
    }
}

static int saves_result;

static int saves_do_backup(int unused) { return (void)unused, saves_backup(); }
static int saves_do_restore(int unused) { return (void)unused, saves_restore(); }
static int saves_do_delete(int unused) { return (void)unused, saves_delete(); }
static int saves_do_clear(int unused) { return (void)unused, fl_delete(); }

/* Copies what saves_look() has found: 1 if it worked */
static int saves_keep(void)
{
    char date[SAVES_DATE];
    Date d;

    clock_now(&d);
    date_put(date, d.year, 4);
    date_put(date + 5, d.month, 2);
    date_put(date + 8, d.day, 2);
    date_put(date + 11, d.hour, 2);
    date_put(date + 14, d.minute, 2);
    date_put(date + 17, d.second, 2);
    date[4] = date[7] = '-';
    date[10] = ' ';
    date[13] = date[16] = '.';
    date[19] = 0;
    snprintf(sv.copy, sizeof sv.copy, SAVES "/%s/%s", saves_folder, date);
    saves_result = files_do("Back up", saves_do_backup, 0);
    return !saves_result;
}

/* Which of the copies; its path is in sv.copy then */
static int saves_choose(const char *title, const char *ok)
{
    static List names, l;
    int at = 0;

    saves_copies(&names, &l);
    at = list_run(title, &l, &at, ok, 0);
    if (at < 0) {
        return 0;
    }
    snprintf(sv.copy, sizeof sv.copy, SAVES "/%s/%s", saves_folder, names.name[at]);
    return 1;
}

static int saves_free(const char *title)
{
    if (saves_run()) {
        message(title, "This game is running. End it first: hold the menu key.");
        return 0;
    }
    return 1;
}

static void saves_ask_delete(const char *title)
{
    if (saves_free(title) && sure("Delete saves?", "No, keep them", "Yes, delete them")) {
        files_do("Delete", saves_do_delete, 0);
    }
}

static void saves_of(const char *title)
{
    static List l, names, dates;
    int at = 0, before = 0;

    for (;;) {
        char path[GAME + 40], t[NAME];
        int have, copies;

        game_path(path, sizeof path, saves_folder);
        have = saves_look(path);
        saves_copies(&names, &dates);
        copies = names.n;
        if (!have && !copies) {
            return;
        }
        l.n = 0;
        if (have) {
            snprintf(t, sizeof t, have == 1 ? "Back up (%d file, %d KB)" : "Back up (%d files, %d KB)", have, sv.kb);
            list_add(&l, t);
            list_add(&l, "Delete the saves");
        }
        if (copies) {
            snprintf(t, sizeof t, copies == 1 ? "Restore (%d backup)" : "Restore (%d backups)", copies);
            list_add(&l, t);
            list_add(&l, "Delete a backup");
        }
        if (l.n != before) { /* not on another line than it was */
            at = 0;
            before = l.n;
        }
        at = list_run(title, &l, &at, "Choose", 0);
        if (at < 0) {
            return;
        }
        switch (at + (have ? 0 : 2)) {
        case 0:
            if (saves_free(title) && saves_keep()) {
                message(title, "Backed up. On the memory card it is in nglinux/saves.");
            }
            break;
        case 1:
            saves_ask_delete(title);
            break;
        case 2:
            if (saves_free(title) && saves_choose("Restore", "Restore") && sure(have ? "Replace saves?" : "Restore?", have ? "No, keep them" : "No", have ? "Yes, replace them" : "Yes, restore them")) {
                if (!files_do("Restore", saves_do_restore, 0)) {
                    message(title, "The saves are as they were in this backup.");
                }
            }
            break;
        default:
            if (saves_choose("Delete a backup", "Delete") && sure_delete("Delete backup?")) {
                strlcpy(fl.from, sv.copy, sizeof fl.from);
                files_do("Delete", saves_do_clear, 0);
            }
            break;
        }
    }
}

/* What the games in game_folder have */
#define SAVES_FILES  1
#define SAVES_COPIES 2

static char saves_have[MOST];

static void saves_one(int i, int copies)
{
    static List names, dates;
    char path[GAME + 40];

    strlcpy(saves_folder, game_folder[i], sizeof saves_folder);
    game_path(path, sizeof path, saves_folder);
    if (saves_broken(path, 0) && !store_writable(1)) {
        saves_broken(path, 1);
        store_writable(0);
    }
    saves_have[i] = saves_has(path) ? SAVES_FILES : 0;
    if (copies) {
        saves_copies(&names, &dates);
        saves_have[i] |= names.n ? SAVES_COPIES : 0;
    }
}

/* Looks at all games once; 0 if Back ended that */
static int saves_search(List *all)
{
    static char copies[MOST];
    struct dirent e, *p;
    unsigned int shown = 0;
    int i;
    DIR *d;

    frame("Saves", "", "Back");
    ng_text_mid(&ng_small, 0, 90, NG_W, NG_DIM, "Looking...");
    ng_show();
    games_find(all);
    memset(copies, 0, sizeof copies);
    d = opendir(SAVES);
    while (d && !readdir_r(d, &e, &p) && p) {
        for (i = 0; i < all->n; i++) {
            copies[i] |= !strcmp(e.d_name, game_folder[i]);
        }
    }
    if (d) {
        closedir(d);
    }
    for (i = 0; i < all->n; i++) {
        if (is_back(ui_key(0))) {
            return 0;
        }
        if (ng_ms() - shown > 300) {
            char t[40];

            shown = ng_ms();
            snprintf(t, sizeof t, "Looking... %d of %d", i + 1, all->n);
            frame("Saves", "", "Back");
            ng_text_mid(&ng_small, 0, 90, NG_W, NG_DIM, t);
            ng_show();
        }
        saves_one(i, copies[i]);
    }
    return 1;
}

/* The saves of all games that are not running */
static void saves_all(const List *games_there)
{
    int i, n = 0, left = 0;
    char path[GAME + 40], t[80];

    saves_result = FL_OK;
    for (i = 0; i < games_there->n && !saves_result; i++) {
        strlcpy(saves_folder, game_folder[i], sizeof saves_folder);
        game_path(path, sizeof path, saves_folder);
        if (!(saves_have[i] & SAVES_FILES) || !saves_look(path)) {
            continue;
        }
        if (saves_run()) {
            left++;
        } else if (saves_keep()) {
            saves_have[i] |= SAVES_COPIES;
            n++;
        }
    }
    if (!saves_result) {
        snprintf(t, sizeof t, left ? "Backed up: %d. One that is running was left out." : "Backed up: %d.", n);
        message("Saves", t);
    }
}

/* The games that have saves, or copies of some */
static void saves(void)
{
    static List all, l;
    static int which[ITEMS];
    static int at;

    if (!saves_search(&all)) {
        return;
    }
    for (;;) {
        char path[GAME + 40];
        int i, any = 0;

        l.n = 0;
        list_add(&l, "Back up all games");
        for (i = 0; i < all.n; i++) {
            any |= saves_have[i] & SAVES_FILES;
            if (saves_have[i] && l.n < ITEMS) {
                which[l.n] = i;
                list_add(&l, all.name[i]);
            }
        }
        if (l.n == 1) {
            message("Saves", "No game has saved anything yet.");
            return;
        }
        i = list_run_clear("Saves", &l, &at, "Open", 0);
        if (i == -3 && at) {
            strlcpy(saves_folder, game_folder[which[at]], sizeof saves_folder);
            game_path(path, sizeof path, saves_folder);
            if (saves_look(path)) {
                saves_ask_delete(l.name[at]);
                saves_one(which[at], 1);
            }
        } else if (i == 0 && any) {
            saves_all(&all);
        } else if (i > 0) {
            strlcpy(saves_folder, game_folder[which[i]], sizeof saves_folder);
            saves_of(l.name[i]);
            saves_one(which[i], 1);
        } else if (i < 0 && i != -3) {
            return;
        }
    }
}

/* --- repair --- */

#define REPAIR "/card/ngboot/repair.exe"
#define SAVED  "/card/ngreset"

/* An earlier copy of C: keeps its place under another name. */
static int repair_keep(void)
{
    char from[] = SAVED "/C.bin", to[sizeof from + 4];
    int i;

    if (access(SAVED "/C", F_OK) && access(from, F_OK)) {
        return 0;
    }
    for (i = 1; i < 100; i++) {
        snprintf(to, sizeof to, SAVED "/C-%d", i);
        if (access(to, F_OK) && (strlcat(to, ".bin", sizeof to), access(to, F_OK))) {
            if (!access(from, F_OK) && fl_rename(from, to)) {
                return -1;
            }
            to[strlen(to) - 4] = 0;
            return access(SAVED "/C", F_OK) ? 0 : fl_rename(SAVED "/C", to);
        }
    }
    return -1;
}

static int repair_write(const char *path, const char *s)
{
    int n = (int)strlen(s), fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644), r = fd < 0;

    if (!r) {
        r = write(fd, s, n) != n;
        r |= close(fd) != 0;
    }
    return r;
}

#define FLASH_C      0x02400000 /* the upper half of the second chip */
#define FLASH_C_SIZE 0x400000

/* C.bin, and as much for the files. repair.exe looks again. */
static int repair_room(void)
{
    unsigned int s[32] = { 0 }; /* struct statfs64: type, block size, then blocks, free, available with 64 bits */

    return !syscall(__NR_statfs64, "/card", 88, s) && ((unsigned long long)s[7] << 32 | s[6]) * s[1] >= 9u << 20;
}

/* The flash of C: as it is, for a C: that Symbian cannot open any more. */
static int repair_flash(void)
{
    const int step = 0x10000;
    int from = open("/dev/mem", O_RDONLY | O_SYNC), to = -1, at, r = from < 0;

    if (!r) {
        to = open(SAVED "/C.bin", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        r = to < 0;
    }
    for (at = 0; !r && at < FLASH_C_SIZE; at += step) {
        void *p = mmap(NULL, step, PROT_READ, MAP_SHARED, from, FLASH_C + at);

        frame("Repair", "", "");
        ng_text_mid(&ng_small, 0, 80, NG_W, NG_TEXT, "Saving...");
        ng_rect(20, 104, NG_W - 40, 6, NG_SELECT);
        ng_rect(20, 104, (NG_W - 40) * (at / step) / (FLASH_C_SIZE / step), 6, NG_ACCENT);
        ng_show();
        r = p == MAP_FAILED || write(to, p, step) != step;
        if (p != MAP_FAILED) {
            munmap(p, step);
        }
    }
    if (to >= 0) {
        r |= close(to) != 0;
    }
    close(from);
    return r;
}

/* Restarts the phone. repair.exe (device/ngreset) runs early in Symbian's start-up
 * then, saves C: and wipes it, or only saves it. */
static void repair_start(const char *what, int wipe)
{
    int r = store_writable(1);

    if (!r) {
        mkdir(SAVED, 0755);
        unlink(SAVED "/begun.txt");
        r = repair_keep() || repair_flash() || (wipe && repair_write("/card/ngboot/symbian.txt", "")) || repair_write(SAVED "/armed.txt", what);
        if (r) {
            unlink(SAVED "/armed.txt");
            if (wipe) {
                unlink("/card/ngboot/symbian.txt"); /* or the next start is Symbian's */
            }
        }
    }
    store_writable(0);
    if (r) {
        message("Repair", "C: could not be saved: the memory card is full or cannot be written to. Nothing was changed.");
    } else {
        go_down(LINUX_REBOOT_CMD_RESTART);
    }
}

static int repair_sure(void)
{
    int key;

    do {
        frame("Repair", "Repair", "Back");
        text_box(TOP + 6, NG_TEXT, "C: is emptied: Symbian's contacts, messages, settings and programs. Copies go to ngreset on the memory card first.\n\nThe phone restarts more than once. Do not switch it off until Symbian asks for the time.");
        ng_show();
        key = ui_key(-1);
    } while (key != NG_LSOFT && !is_back(key));
    return key == NG_LSOFT;
}

static void card_check_wait(void)
{
    frame("Memory card", "", "");
    ng_text(&ng_small, 8, 24, NG_W, NG_TEXT, "Checking the card...");
    ng_text(&ng_small, 8, 38, NG_W, NG_TEXT, "Leave the battery in.");
    ng_show();
}

/* What a start does by itself after a hang, for when somebody does not trust the card */
static void card_check(void)
{
    char b[200];

    if (!store_mounted) {
        message("Memory card", "There is no card, or it cannot be read.");
        return;
    }
    card_check_wait();
    store_wait = NULL;
    if (store_check_now()) {
        message("Memory card", "A program has files of the card open. Stop the music, leave the terminal and end all programs (hold the menu key), then try again.");
        return;
    }
    if (store_check > 0) {
        snprintf(b, sizeof b, "The card had errors and is corrected now (%d). A file that was being written may be shorter than it was.", store_check);
        message("Memory card", b);
    } else {
        message("Memory card", store_check == FAT_CLEAN ? "No errors." : store_check == FAT_BROKEN ? "The card has errors that this phone cannot correct. Nothing was changed. Copy what you need to a PC and let Windows check the card: Properties, Tools, Check."
                                                                     : store_check == FAT_UNKNOWN  ? "This kind of card cannot be checked here. Nothing was changed."
                                                                                                   : "The card could not be read. Restart the phone and try again. If it stays like this, copy what you need to a PC.");
    }
}

static void repair(void)
{
    static List l;
    int at = 0, i;

    for (;;) {
        l.n = 0;
        list_add(&l, "Check the memory card");
        list_add(&l, "Repair Symbian: what is it?");
        if (!is_qd()) {
            list_add(&l, "Save C: and repair");
            list_add(&l, "Only save C:");
        }
        if (!is_qd() && !access(SAVED "/log.txt", F_OK)) {
            list_add(&l, "What was done");
        }
        i = list_run("Repair", &l, &at, "Choose", 0);
        if (i < 0) {
            return;
        } else if (!i) {
            card_check();
        } else if (is_qd()) {
            message("Repair", "This is for the first N-Gage. The N-Gage QD can do it by itself: hold the green key, * and 3 while you switch it on. That empties C:, without a copy.");
        } else if (i == 1) {
            message("Repair", "For a phone whose Symbian stops at a white screen. That comes from its drive C:.\n\nThis copies C: to the memory card, then empties it. Symbian makes it anew and starts as on its first day.");
        } else if (i == 4) {
            read_file(SAVED "/log.txt", text, sizeof text);
            view("Repair");
        } else if (!store_mounted || access(AUTOSTART, F_OK) || access(REPAIR, F_OK)) {
            message("Repair", "This needs the files of nglinux.zip on the memory card: System and ngboot.");
        } else if (!repair_room()) {
            message("Repair", "The memory card needs 9 MB of free space for the copy of C:. Nothing was changed.");
        } else if (i == 3) {
            if (sure("Restart now?", "No, later", "Yes, save C:")) {
                repair_start("only", 0);
            }
        } else if (repair_sure()) {
            repair_start("save", 1);
        }
    }
}

/* --- notes and lists: text files in nglinux/notes, their lines as in notes.h --- */

#define NOTES      STORE "notes/"
#define NOTES_MOST 200
#define NOTE_FILE  60

typedef struct NoteFile
{
    char file[NOTE_FILE], title[NAME];
    time_t time;
} NoteFile;

typedef struct Notes
{
    List l;
    int n, at;
    NoteFile f[NOTES_MOST]; /* the last changed first */
    char b[3 * NOTE_MAX + 2];
    Store file;
} Notes;

static const char *note_path(const char *file)
{
    static char path[sizeof NOTES + NOTE_FILE];

    snprintf(path, sizeof path, "%s%s", NOTES, file);
    return path;
}

/* Into notes->b. 0 if it cannot be read or is too long. */
static int note_load(Notes *notes, const char *file)
{
    int n = read_file(note_path(file), notes->b, sizeof notes->b);
    char *from, *to;

    if (n < 0 || n == (int)sizeof notes->b - 1) {
        return 0;
    }
    if (!strncmp(notes->b, "\xEF\xBB\xBF", 3)) {
        memmove(notes->b, notes->b + 3, n - 2);
    }
    for (from = to = notes->b; *from; from++) {
        if (*from != '\r') {
            *to++ = *from == '\t' ? ' ' : *from;
        }
    }
    *to = 0;
    text_from_utf8(notes->b);
    return strlen(notes->b) <= NOTE_MAX;
}

/* -1 if it is not on the card, which the user is told */
static int note_save(Notes *notes, const char *file)
{
    const char *p;
    char utf[4];

    if (store_begin(&notes->file)) {
        not_kept();
        return -1;
    }
    mkdir(NOTES, 0755);
    for (p = notes->b; *p;) {
        if (*p == '\n') {
            store_char(&notes->file, '\r');
        }
        p = letter_to_utf8(utf, p);
        store_text(&notes->file, utf);
    }
    if (store_end(&notes->file, note_path(file), NULL)) {
        not_kept();
        return -1;
    }
    return 0;
}

/* A name that no file has: 1.txt and so on */
static void note_new_file(char *file)
{
    int i = 1;

    do {
        snprintf(file, NOTE_FILE, "%d.txt", i++);
    } while (!access(note_path(file), F_OK));
}

static void notes_look(Notes *notes)
{
    DIR *d = opendir(NOTES);
    struct dirent e, *p;
    int i;

    notes->n = 0;
    while (d && notes->n < NOTES_MOST && !readdir_r(d, &e, &p) && p) {
        int n = (int)strlen(e.d_name), done, all;
        struct stat st;
        NoteFile f;

        if (n < 5 || n >= NOTE_FILE || (strcmp(e.d_name + n - 4, ".txt") && strcmp(e.d_name + n - 4, ".TXT"))) {
            continue;
        }
        strcpy(f.file, e.d_name);
        f.time = stat(note_path(f.file), &st) ? 0 : st.st_mtime;
        note_load(notes, f.file);
        notes->b[NOTE_MAX] = 0;
        note_line(f.title, sizeof f.title, notes->b);
        all = note_count(notes->b, &done);
        if (!f.title[0]) {
            strlcpy(f.title, f.file, sizeof f.title);
        }
        if (all) { /* how much of it is done, where it can be seen */
            char b[16];

            f.title[18] = 0;
            snprintf(b, sizeof b, " %d/%d", done, all);
            strlcat(f.title, b, sizeof f.title);
        }
        for (i = notes->n++; i && notes->f[i - 1].time < f.time; i--) {
            notes->f[i] = notes->f[i - 1];
        }
        notes->f[i] = f;
    }
    if (d) {
        closedir(d);
    }
}

/* 1 if it is gone */
static int note_delete(const char *file, const char *title)
{
    int gone;

    if (!sure_delete(title)) {
        return 0;
    }
    gone = !store_writable(1) && !unlink(note_path(file));
    store_writable(0);
    if (!gone) {
        message("Notes", "The memory card cannot be written to.");
    }
    return gone;
}

/* Things to do, one after the other until nothing more is written. */
static void note_more(Notes *notes, const char *file)
{
    char what[NOTE_ITEM + 1];

    way.what = "One more, or Back";
    for (what[0] = 0; write_text(what, "Add", NOTE_ITEM, TEXT_WORDS); what[0] = 0) {
        if (!note_add(notes->b, what)) {
            message("Notes", "This list is full.");
            break;
        }
        way.what = NULL;
        if (note_save(notes, file)) {
            break;
        }
        way.what = "One more, or Back";
    }
    way.what = NULL;
}

/* What the left softkey has for a list. 1 if the list is gone. */
static int list_options(Notes *notes, const char *file, const char *title, int *at)
{
    static List l;
    char what[NOTE_ITEM + 1], *item = note_item(notes->b, *at);
    int i = 0;

    l.n = 0;
    list_add(&l, "Add");
    list_add(&l, "Change the title");
    list_add(&l, "Delete the list");
    if (item) {
        list_add(&l, "Remove what is done");
        list_add(&l, "Change this one");
        list_add(&l, "Move it up");
        list_add(&l, "Move it down");
        list_add(&l, "Delete this one");
    }
    switch (list_run(title, &l, &i, "Choose", 0)) {
    case 0:
        note_more(notes, file);
        break;
    case 1:
        note_line(what, sizeof what, notes->b);
        if (note_box(notes->b)) { /* it has none so far */
            what[0] = 0;
        }
        if (write_text(what, "Save", NAME - 1, TEXT_WORDS | TEXT_KEPT) && !(note_box(notes->b) ? note_insert(notes->b, notes->b, what) : note_change(notes->b, notes->b, what))) {
            message("Notes", "This list is full.");
        }
        break;
    case 2:
        return note_delete(file, "Delete list?");
    case 3:
        if (sure("Remove them?", "No, keep them", "Yes, remove what is done")) {
            note_remove_done(notes->b);
        }
        break;
    case 4:
        note_line(what, sizeof what, item);
        if (write_text(what, "Save", NOTE_ITEM, TEXT_WORDS | TEXT_KEPT) && !note_change(notes->b, item, what)) {
            message("Notes", "This list is full.");
        }
        break;
    case 5:
        *at = note_move(notes->b, *at, -1);
        break;
    case 6:
        *at = note_move(notes->b, *at, 1);
        break;
    case 7:
        if (sure_delete("Delete?")) {
            note_remove(item);
        }
        break;
    default:
        break;
    }
    return 0;
}

static void check_box(int x, int y, int on)
{
    int i;

    ng_rect(x, y, 9, 9, on ? NG_DIM : NG_ACCENT);
    ng_rect(x + 1, y + 1, 7, 7, NG_BACK);
    for (i = 0; i < 5 && on; i++) {
        ng_rect(x + 2 + i, y + (i < 2 ? 4 + i : 7 - i), 1, 2, NG_ACCENT);
    }
}

static struct
{
    Notes *notes;
    const char *file;
} list_open; /* the list on the screen, if it has something that is not on the card */

static void list_flush(void)
{
    if (list_open.notes) {
        note_save(list_open.notes, list_open.file);
    }
}

/* A list of things to do: OK is done, or not yet. */
static void list_page(Notes *notes, const char *file)
{
    int at = 0, was = 1, now = 0;

    for (;;) {
        char title[NAME], line[NOTE_ITEM + 1];
        int done, n = note_count(notes->b, &done), i, key, first;
        static char saved[NOTE_MAX + 1];

        if (was) { /* as it is on the card */
            strcpy(saved, notes->b);
            was = 0;
        }
        at = at >= n ? n - 1 : at;
        at = at < 0 ? 0 : at;
        first = at - at % ROWS;
        note_line(title, sizeof title, notes->b);
        frame(note_box(notes->b) ? "List" : title, "Options", "Back");
        if (!n) {
            ng_text_mid(&ng_small, 0, 96, NG_W, NG_DIM, "Nothing to do");
        }
        for (i = first; i < n && i < first + ROWS; i++) {
            char *item = note_item(notes->b, i);
            int y = TOP + (i - first) * ROW, on = note_box(item) == 2;

            if (i == at) {
                ng_rect(0, y, NG_W - 3, ROW, NG_SELECT);
                ng_rect(0, y, 3, ROW, NG_ACCENT);
            }
            check_box(7, y + 2, on);
            note_line(line, sizeof line, item);
            ng_text(&ng_small, 21, y + 2, NG_W - 25, on ? NG_DIM : NG_TEXT, line);
        }
        if (n > ROWS) {
            ng_rect(NG_W - 2, TOP + AREA * first / n, 2, AREA * ROWS / n, NG_DIM);
        }
        ng_show();
        now = strcmp(saved, notes->b);
        list_open.notes = now ? notes : NULL;
        list_open.file = file;
        before_off = list_flush;
        key = ui_key(now ? 3000 : -1);
        before_off = NULL;
        if (key == KEY_UP) {
            at = at ? at - 1 : n - 1;
        } else if (key == KEY_DOWN) {
            at = at + 1 < n ? at + 1 : 0;
        } else if (key == KEY_LEFT || key == KEY_RIGHT) {
            at += key == KEY_LEFT ? -ROWS : ROWS;
        } else if (key == NG_LSOFT) {
            if (list_options(notes, file, title, &at)) {
                return;
            }
        } else if (is_ok(key) && n) {
            note_toggle(note_item(notes->b, at));
        } else if (key == NG_CLEAR && n) { /* the one on the line; Options have the whole list */
            if (sure_delete("Delete?")) {
                note_remove(note_item(notes->b, at));
            }
        } else if (is_back(key) || (!key && now)) { /* also when nothing was pressed for some time */
            if (now) {
                was = 1; /* with an error it is only said once */
                if (note_save(notes, file) && is_back(key)) {
                    continue;
                }
            }
            if (is_back(key)) {
                return;
            }
        }
    }
}

static void note_write(Notes *notes, const char *file)
{
    while (write_text(notes->b, "Save", NOTE_MAX, TEXT_LINES | TEXT_WORDS | TEXT_KEPT)) {
        if (!note_save(notes, file)) {
            return;
        }
    }
    note_load(notes, file); /* as it was */
}

/* A note: OK changes it. 1 if it is a list now. */
static int note_page(Notes *notes, const char *file)
{
    static List l;
    int top = 0, at;

    for (;;) {
        const char *p = notes->b, *start = p;
        char title[NAME];
        int lines = 0, n, key, y;

        for (; *p; lines++) {
            p = text_line(p, &n);
            start = lines + 1 == top ? p : start;
        }
        start = top ? start : notes->b;
        note_line(title, sizeof title, notes->b);
        frame(title, "Options", "Back");
        for (y = TOP + 2; *start && y + LINE <= NG_H_PX - BOTTOM; y += LINE) {
            p = text_line(start, &n);
            text_draw(y, NG_TEXT, start, n);
            start = p;
        }
        ng_show();
        key = ui_key(-1);
        if (key == KEY_UP || key == KEY_LEFT) {
            top -= key == KEY_UP ? 1 : LINES - 1;
        } else if (key == KEY_DOWN || key == KEY_RIGHT) {
            top += key == KEY_DOWN ? 1 : LINES - 1;
        } else if (key == NG_LSOFT) {
            at = l.n = 0;
            list_add(&l, "Change");
            list_add(&l, "Make it a list");
            list_add(&l, "Delete");
            switch (list_run_clear(title, &l, &at, "Choose", 0)) {
            case 0:
                note_write(notes, file);
                break;
            case 1:
                if (note_to_list(notes->b)) {
                    note_save(notes, file);
                    return 1;
                }
                message("Notes", "A line is too long for a list, or there is too much text.");
                break;
            case 2:
            case -3:
                if (note_delete(file, "Delete note?")) {
                    return 0;
                }
                break;
            default:
                break;
            }
        } else if (key == NG_CLEAR) {
            if (note_delete(file, "Delete note?")) {
                return 0;
            }
        } else if (is_ok(key)) {
            note_write(notes, file);
        } else if (is_back(key)) {
            return 0;
        }
        top = top > lines - LINES + 1 ? lines - LINES + 1 : top;
        top = top < 0 ? 0 : top;
    }
}

static void notes_app(void)
{
    Notes *notes = (Notes *)malloc(sizeof *notes);
    int i;

    if (!notes) {
        message("Notes", "There is not enough memory. End a program first: hold the menu key.");
        return;
    }
    notes->at = 0;
    for (;;) {
        char file[NOTE_FILE];
        int done;

        notes_look(notes);
        notes->l.n = 0;
        list_add(&notes->l, "Write a note");
        list_add(&notes->l, "Write a list");
        for (i = 0; i < notes->n; i++) {
            list_add(&notes->l, notes->f[i].title);
        }
        i = list_run_clear("Notes", &notes->l, &notes->at, "Open", 0);
        if (i == -3) {
            if (notes->at >= 2) {
                note_delete(notes->f[notes->at - 2].file, notes->f[notes->at - 2].title);
            }
            continue;
        }
        if (i < 0) {
            break;
        }
        if (i < 2) {
            notes->b[0] = 0;
            way.what = i ? "The title of the list" : NULL;
            done = write_text(notes->b, i ? "Next" : "Save", i ? NAME - 1 : NOTE_MAX, i ? TEXT_WORDS : TEXT_LINES | TEXT_WORDS);
            way.what = NULL;
            if (!done) {
                continue;
            }
            note_new_file(file);
            while (note_save(notes, file) && (done = !i && write_text(notes->b, "Save", NOTE_MAX, TEXT_LINES | TEXT_WORDS | TEXT_KEPT))) {
            }
            if (!done) {
                continue;
            }
            if (i) {
                note_more(notes, file);
            }
        } else {
            strcpy(file, notes->f[i - 2].file);
            if (!note_load(notes, file)) {
                message("Notes", "This file is too long to be a note here. Files can show it.");
                continue;
            }
        }
        if (i == 1 || note_count(notes->b, &done) || (i && note_page(notes, file))) {
            list_page(notes, file);
        }
        notes->at = 2; /* the last one is the first now */
    }
    free(notes);
}

/* The pencil key: to the notes from the home screen, Apps and every list, and back there */
static void notes_key(void)
{
    typeof(way) was = way;
    static int here;

    if (here) {
        return;
    }
    here = 1;
    memset(&way, 0, sizeof way);
    notes_app();
    way = was;
    here = 0;
}

/* --- the terminal: BusyBox's shell from the card; term.h knows what is on its screen --- */

#define BUSYBOX STORE "bin/busybox"
#define PROFILE STORE "bin/profile" /* the shell reads it at its start */

typedef struct Shell
{
    Term t;
    int fd, pid, small;
    int back;            /* lines scrolled back */
    int mode;            /* small letters, capitals, digits */
    const char *letters; /* of the key that was pressed last, and which it is so far */
    int at;
    unsigned int since;
} Shell;

static Shell *shell; /* it goes on when its page is left, until it ends */

static void shell_size(Shell *s)
{
    const NgFont *f = s->small ? &ng_tiny : &ng_small;
    struct winsize size;

    size.ws_col = (unsigned short)(NG_W / f->w);
    size.ws_row = (unsigned short)(AREA / f->h);
    size.ws_xpixel = size.ws_ypixel = 0;
    if (s->t.w) {
        term_size(&s->t, size.ws_col, size.ws_row);
    } else {
        term_start(&s->t, size.ws_col, size.ws_row);
    }
    ioctl(s->fd, TIOCSWINSZ, &size);
}

static int shell_open(void)
{
    char *argv[3], *envp[7], name[24];
    int lock = 0, n = 0;
    Shell *s = (Shell *)malloc(sizeof *s);

    mkdir("/dev/pts", 0755);
    mkdir("/tmp", 0755);
    mount("devpts", "/dev/pts", "devpts", 0, NULL); /* once is enough */
    if (!s) {
        return 0;
    }
    memset(s, 0, sizeof *s);
    s->fd = open("/dev/ptmx", O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (s->fd < 0 || ioctl(s->fd, TIOCSPTLCK, &lock) || ioctl(s->fd, TIOCGPTN, &n)) {
        close(s->fd);
        free(s);
        return 0;
    }
    shell_size(s);
    snprintf(name, sizeof name, "/dev/pts/%d", n);
    argv[0] = (char *)"-ash";
    argv[1] = NULL;
    envp[0] = (char *)"PATH=" STORE "bin:/bin:/apps";
    envp[1] = (char *)"TERM=linux";
    envp[2] = (char *)"HOME=/card";
    envp[3] = (char *)"ENV=" PROFILE;
    envp[4] = (char *)"TMPDIR=/tmp";
    envp[5] = (char *)"SHELL=" BUSYBOX;
    envp[6] = NULL;
    s->pid = fork();
    if (!s->pid) {
        int fd, i;

        setsid();
        fd = open(name, O_RDWR); /* it becomes the shell's own */
        ioctl(fd, TIOCSCTTY, 0);
        for (i = 0; i < 3; i++) {
            dup2(fd, i);
        }
        for (i = 3; i < 32; i++) {
            close(i);
        }
        chdir("/card");
        execve(BUSYBOX, argv, envp);
        exit(127);
    }
    if (s->pid < 0) {
        close(s->fd);
        free(s);
        return 0;
    }
    shell = s;
    return 1;
}

static void shell_close(void)
{
    int i;

    if (shell) {
        close(shell->fd); /* what runs in it gets a signal */
        kill(shell->pid, SIGHUP);
        for (i = 0; i < 10 && waitpid(shell->pid, NULL, WNOHANG) != shell->pid; i++) {
            poll(NULL, 0, 50);
        }
        if (i == 10) { /* it does not listen to that */
            kill(shell->pid, SIGKILL);
            waitpid(shell->pid, NULL, 0);
        }
        free(shell);
        shell = NULL;
    }
}

static void shell_send(const char *s)
{
    write(shell->fd, s, strlen(s));
    shell->back = 0;
}

/* The character that a key was pressed for: it counts now. */
static void shell_take(void)
{
    if (shell->letters) {
        char b[2] = { shell->letters[shell->at], 0 };

        shell->letters = NULL;
        if (shell->mode == 1) {
            b[0] = (char)toupper((unsigned char)b[0]);
        }
        shell_send(b);
    }
}

static void shell_draw(void)
{
    static const unsigned short colors[16] = { NG_BACK, 0xC33, 0x4B4, 0xC83, 0x57D, 0xB5B, 0x3BB, 0xCCC, 0x777, 0xF65, 0x7E7, 0xFE6, 0x8AF, 0xF8F, 0x6EE, 0xFFF };
    static const char *const modes[] = { "abc", "ABC", "123" };
    const NgFont *f = shell->small ? &ng_tiny : &ng_small;
    const Term *t = &shell->t;
    char title[32];
    int x, y;

    if (shell->back) {
        snprintf(title, sizeof title, "Terminal, %d back", shell->back);
    } else {
        snprintf(title, sizeof title, "Terminal %s", modes[shell->mode]);
    }
    frame(title, "Options", "Back");
    for (y = 0; y < t->h; y++) {
        const unsigned short *c = term_line(t, y, shell->back);

        for (x = 0; x < t->w; x++) {
            int back = c[x] >> 12 & 7, color = c[x] >> 8 & 15, here = !shell->back && y == t->y && x == t->x && !t->hidden;
            char b[2] = { (char)(c[x] & 255), 0 };

            if (here) {
                back = -1;
                color = 0;
                if (shell->letters) {
                    b[0] = shell->mode == 1 ? (char)toupper((unsigned char)shell->letters[shell->at]) : shell->letters[shell->at];
                }
            }
            if (back) {
                ng_rect(x * f->w, TOP + y * f->h, f->w, f->h, here ? NG_ACCENT : colors[back]);
            }
            if (b[0] != ' ') {
                ng_text(f, x * f->w, TOP + y * f->h, f->w, colors[color], b);
            }
        }
    }
    ng_show();
}

/* All that is on no key. Star is another one of them, OK takes it. */
static void shell_signs(void)
{
    static const char signs[] = "|><*~$&;=\"'`+-/_.,:!?@#%^\\()[]{}";
    static int at;
    int key, i, n = (int)sizeof signs - 1;

    do {
        frame("Signs", "Take", "Back");
        for (i = 0; i < n; i++) {
            char b[2] = { signs[i], 0 };
            int x = 8 + i % 7 * 23, y = TOP + 14 + i / 7 * 28;

            ng_rect(x, y, 21, 26, i == at ? NG_ACCENT : NG_PANEL);
            ng_text(&ng_large, x + 7, y + 5, 8, i == at ? NG_BACK : NG_TEXT, b);
        }
        ng_show();
        key = ui_key(-1);
        at += key == KEY_LEFT ? n - 1 : key == KEY_RIGHT || key == KEY_NUMERIC_STAR ? 1
                                    : key == KEY_UP                                 ? n - 7
                                    : key == KEY_DOWN                               ? 7
                                                                                    : 0;
        at %= n;
        if (is_ok(key)) {
            char b[2] = { signs[at], 0 };

            shell_send(b);
            return;
        }
    } while (!is_back(key));
}

/* 0 if the page is to be left */
static int shell_options(void)
{
    static List l;
    int at = 0;

    l.n = 0;
    list_add(&l, "Tab (the pencil key)");
    list_add(&l, "Ctrl+C (the green key)");
    list_add(&l, "Ctrl+D");
    list_add(&l, "Ctrl+Z");
    list_add(&l, "Esc");
    list_add(&l, "Scroll back");
    list_add(&l, shell->small ? "Larger letters" : "Smaller letters");
    list_add(&l, "The keys");
    list_add(&l, "End the shell");
    switch (list_run("Terminal", &l, &at, "Choose", 0)) {
    case 0:
        shell_send("\t");
        break;
    case 1:
        shell_send("\3");
        break;
    case 2:
        shell_send("\4");
        break;
    case 3:
        shell_send("\32");
        break;
    case 4:
        shell_send("\33");
        break;
    case 5:
        shell->back = shell->t.olds < shell->t.h - 1 ? shell->t.olds : shell->t.h - 1;
        break;
    case 6:
        shell->small = !shell->small;
        shell->back = 0;
        shell_size(shell);
        break;
    case 7:
        message("Terminal", "2 to 9: letters, 0: space, 1: - / . _\n*: other signs\n#: abc, ABC, 123\nOK: enter\nC: deletes\nRocker: arrows, up and down for the last commands\nPencil: completes a name\nGreen key: Ctrl+C\n\nThe card is read-only until you enter rw, and again after ro.\nbusybox lists the commands.");
        break;
    case 8:
        shell_close();
        return 0;
    default:
        break;
    }
    return 1;
}

static void shell_key(int key)
{
    static const char *const letters[10] = { " 0", "-/._1", "abc2", "def3", "ghi4", "jkl5", "mno6", "pqrs7", "tuv8", "wxyz9" };
    static const char *const arrows[4] = { "\33[A", "\33[B", "\33[C", "\33[D" }, *const other[4] = { "\33OA", "\33OB", "\33OC", "\33OD" };
    int d = digit(key), i;

    if (d >= '0' && d <= '9') {
        const char *now = letters[d - '0'];

        if (shell->mode == 2) {
            char b[2] = { (char)d, 0 };

            shell_send(b);
        } else if (shell->letters == now) { /* the next one on the key */
            shell->at = now[shell->at + 1] ? shell->at + 1 : 0;
        } else {
            shell_take();
            shell->letters = now;
            shell->at = 0;
            shell->back = 0;
        }
        shell->since = ng_ms();
        return;
    }
    if (key == NG_CLEAR && shell->letters) {
        shell->letters = NULL;
        return;
    }
    shell_take();
    i = key == KEY_UP ? 0 : key == KEY_DOWN ? 1
                        : key == KEY_RIGHT  ? 2
                        : key == KEY_LEFT   ? 3
                                            : -1;
    if (shell->back && i >= 0) {
        int by = i < 2 ? 1 : shell->t.h - 1;

        shell->back += i == 0 || i == 3 ? by : -by;
        shell->back = shell->back < 0 ? 0 : shell->back > shell->t.olds ? shell->t.olds
                                                                        : shell->back;
    } else if (i >= 0) {
        shell_send(shell->t.keys ? other[i] : arrows[i]);
    } else if (key == NG_OK) {
        shell_send("\r");
    } else if (key == NG_CLEAR) {
        shell_send("\177");
    } else if (key == NG_PENCIL) {
        shell_send("\t");
    } else if (key == KEY_SEND) {
        shell_send("\3");
    } else if (d == '#') {
        shell->mode = (shell->mode + 1) % 3;
    } else if (d == '*') {
        shell_signs();
    }
}

static void terminal(void)
{
    static char b[2048];
    int draw = 1, key, status;

    if (!shell && (!store_mounted || access(BUSYBOX, F_OK))) {
        message("Terminal", "This needs BusyBox: the folder nglinux/bin of nglinux.zip on the memory card.");
        return;
    }
    if (!shell && !shell_open()) {
        message("Terminal", "There is not enough memory. End a program first: hold the menu key.");
        return;
    }
    for (;;) {
        struct pollfd p[4] = { { shell->fd, POLLIN, 0 }, { ng_keys, POLLIN, 0 }, { ph.fd, POLLIN, 0 }, { arena.state != ARENA_OFF && tunnel.up ? tunnel.fd : -1, POLLIN, 0 } };
        int n = 0, all = 0;

        if (draw) {
            shell_draw();
            draw = 0;
        }
        poll(p, 4, shell->letters ? 100 : lit() ? 500
                                                : 5000);
        while (all < 16384 && poll(p, 1, 0) > 0 && (n = (int)read(shell->fd, b, sizeof b)) > 0) {
            shell->t.answer[0] = 0;
            term_write(&shell->t, b, n);
            if (shell->t.answer[0]) {
                write(shell->fd, shell->t.answer, strlen(shell->t.answer));
            }
            all += n;
            draw = 1;
        }
        if (n < 0 || waitpid(shell->pid, &status, WNOHANG) == shell->pid) { /* it has ended */
            shell_close();
            return;
        }
        if (shell->letters && ng_ms() - shell->since >= 1000) {
            shell_take();
        }
        key = ui_key(0);
        if (!key) {
            continue;
        }
        draw = 1;
        if (key == NG_RSOFT && shell->back) {
            shell->back = 0;
        } else if (key == NG_RSOFT || key == NG_HOME) {
            shell_take();
            return;
        } else if (key == NG_LSOFT) {
            shell_take();
            if (!shell_options()) {
                return;
            }
        } else if (key != UI_REDRAW) {
            shell_key(key);
        }
    }
}

/* --- music --- */

static void music_time(char *to, int size, int s) { snprintf(to, (size_t)size, "%d:%d%d", s / 60, s / 10 % 6, s % 10); }

/* -1 or the song that was chosen */
static int music_list(void)
{
    static List l;
    char name[NAME];
    int i, at = music->track;

    l.n = 0;
    l.is = music_plays() ? at + 1 : 0;
    for (i = 0; i < music->n; i++) {
        music_title(name, sizeof name, i);
        list_add(&l, name);
    }
    return list_run("Songs", &l, &at, "Play", 0);
}

/* --- radio --- */

#define RADIO_FILE STORE "radio.txt" /* the last station, then those that were kept: kHz, a space and the name */
#define RADIO_LOW  87500
#define RADIO_HIGH 108000
#define RADIO_MOST 30
#define RADIO_NAME 24

static int radio_kept[RADIO_MOST], radio_kept_n, radio_last;
static char radio_names[RADIO_MOST][RADIO_NAME]; /* empty without one */

static void radio_load(void)
{
    static Store s;
    static int done;
    char line[96], *name;
    int first = 1;

    if (done || !store_mounted) {
        return;
    }
    done = 1;
    if (store_read(&s, RADIO_FILE)) {
        return;
    }
    while (store_line(&s, line, sizeof line)) {
        int khz = atoi(line);

        if (khz < RADIO_LOW || khz > RADIO_HIGH) {
            khz = 0;
        }
        if (first) {
            radio_last = khz;
        } else if (khz && radio_kept_n < RADIO_MOST) {
            name = strchr(line, ' ');
            if (name) {
                text_from_utf8(++name);
                strlcpy(radio_names[radio_kept_n], name, RADIO_NAME);
            }
            radio_kept[radio_kept_n++] = khz;
        }
        first = 0;
    }
}

static int radio_save(void)
{
    static Store s;
    char line[16], utf[8];
    const char *p;
    int i;

    if (store_begin(&s)) {
        return -1;
    }
    for (i = -1; i < radio_kept_n; i++) {
        snprintf(line, sizeof line, "%d", i < 0 ? radio_last : radio_kept[i]);
        store_text(&s, line);
        if (i >= 0 && radio_names[i][0]) {
            store_char(&s, ' ');
            for (p = radio_names[i]; *p;) {
                p = letter_to_utf8(utf, p);
                store_text(&s, utf);
            }
        }
        store_text(&s, "\r\n");
    }
    return store_end(&s, RADIO_FILE, NULL);
}

static void radio_name(char *to, int size, int khz) { snprintf(to, (size_t)size, "%d.%d%d MHz", khz / 1000, khz / 100 % 10, khz / 10 % 10); }

static void radio_saves(void)
{
    if (radio_save()) {
        message("Radio", "The list could not be saved.");
    }
}

/* Where the station is in the list, or -1 */
static int radio_find(int khz)
{
    int i;

    for (i = 0; i < radio_kept_n && radio_kept[i] != khz; i++) {
    }
    return i < radio_kept_n ? i : -1;
}

static void radio_forget(int i)
{
    for (radio_kept_n--; i < radio_kept_n; i++) {
        radio_kept[i] = radio_kept[i + 1];
        strcpy(radio_names[i], radio_names[i + 1]);
    }
    radio_saves();
}

/* Keeps a station under a name, or gives it another */
static void radio_keep(int khz)
{
    static char name[RADIO_NAME];
    static char hint[40];
    char t[16];
    int i = radio_find(khz), k;

    if (i < 0 && radio_kept_n == RADIO_MOST) {
        message("Radio", "The list is full.");
        return;
    }
    strlcpy(name, i < 0 ? "" : radio_names[i], sizeof name);
    radio_name(t, sizeof t, khz);
    snprintf(hint, sizeof hint, "Name of %s", t);
    way.what = hint;
    k = write_text(name, "Save", RADIO_NAME - 1, TEXT_PLAIN | (i < 0 ? 0 : TEXT_KEPT));
    way.what = NULL;
    if (!k) {
        return;
    }
    if (i < 0) {
        for (i = radio_kept_n++; i && radio_kept[i - 1] > khz; i--) {
            radio_kept[i] = radio_kept[i - 1];
            strcpy(radio_names[i], radio_names[i - 1]);
        }
        radio_kept[i] = khz;
    }
    strcpy(radio_names[i], name);
    radio_saves();
}

/* A frequency that is typed: 1 0 1 3 is 101.3. 0 if none was. */
static int radio_type(void)
{
    char d[6] = "", t[8];
    int n = 0;

    for (;;) {
        int whole = d[0] == '1' ? 3 : 2, khz = 0, scale, i, key;

        for (i = 0; i < n && i < whole; i++) {
            khz = khz * 10 + d[i] - '0';
        }
        khz *= 1000;
        for (scale = 100; i < n; i++, scale /= 10) {
            khz += (d[i] - '0') * scale;
        }
        frame("Frequency", n >= whole ? "Listen" : "", "Back");
        strlcpy(t, d, sizeof t);
        if (n >= whole) {
            t[whole] = '.';
            strlcpy(t + whole + 1, d + whole, sizeof t - (size_t)whole - 1);
        }
        ng_text_mid(&ng_large, 0, TOP + 42, NG_W, NG_TEXT, n ? t : "...");
        ng_text_mid(&ng_small, 0, TOP + 64, NG_W, NG_DIM, "MHz, 87.5 to 108");
        ng_show();
        key = ui_key(-1);
        if (digit(key) >= '0' && digit(key) <= '9') {
            if (n < whole + 2 && (n || digit(key) == '1' || digit(key) == '8' || digit(key) == '9')) {
                d[n++] = digit(key);
                d[n] = 0;
            }
        } else if (key == NG_CLEAR && n) {
            d[--n] = 0;
        } else if ((key == NG_LSOFT || key == NG_OK) && n >= whole) {
            if (khz >= RADIO_LOW && khz <= RADIO_HIGH) {
                return khz;
            }
            message("Frequency", "The radio goes from 87.5 to 108 MHz.");
        } else if (is_back(key)) {
            return 0;
        }
    }
}

/* 0 or the station that was chosen */
static int radio_list(int khz)
{
    static List l;
    char name[NAME], t[16];
    int i, at = 0;

    l.n = l.is = 0;
    for (i = 0; i < radio_kept_n; i++) {
        radio_name(t, sizeof t, radio_kept[i]);
        if (radio_names[i][0]) { /* without the MHz */
            *strchr(t, ' ') = 0;
        }
        snprintf(name, sizeof name, "%s %s", t, radio_names[i]);
        list_add(&l, name);
        if (radio_kept[i] == khz) {
            l.is = i + 1;
            at = i;
        }
    }
    i = list_run("Stations", &l, &at, "Listen", 0);
    return i < 0 ? 0 : radio_kept[i];
}

static void music_volume(int y)
{
    int i;

    for (i = 0; i < MUSIC_LOUDEST; i++) {
        ng_rect(NG_W / 2 - 30 + i * 6, y - i, 4, 3 + i, i < music->volume ? NG_ACCENT : NG_SELECT);
    }
}

static void radio_begin(int khz)
{
    unsigned int since = ng_ms();

    ph.khz = 0;
    music_wish('r', khz);
    while (!radio_plays() && ng_ms() - since < 6000) { /* the DSP starts */
        frame("Radio", "", "");
        ng_text_mid(&ng_small, 0, 96, NG_W, NG_DIM, "One moment...");
        ng_show();
        ui_key(200);
        if (ng_ms() - since > 400 && music->state == MUSIC_STOPPED) {
            return; /* it did not */
        }
    }
}

static void radio_turn(int on, int khz)
{
    if (on) {
        radio_begin(khz);
    } else {
        music_wish('s', 0);
        poll(NULL, 0, 300);
    }
}

static void radio_go(int on, int khz)
{
    if (on) {
        music_wish('r', khz);
        poll(NULL, 0, 300);
    } else {
        radio_begin(khz);
    }
}

static void radio_leaves(int khz)
{
    if (radio_last != khz) {
        radio_last = khz;
        radio_save(); /* it does not matter much */
    }
}

/* Goes on when this page is left, as music does. 1: to the music */
static int radio(void)
{
    static List l;
    char t[24];
    int key, i, x, seeks = 0;
    unsigned int since = 0, tuned = 0;

    radio_load();
    if (!radio_plays()) {
        music->khz = radio_last ? radio_last : RADIO_LOW;
        radio_begin(music->khz);
        if (radio_plays() && !radio_last) { /* the first time */
            tuned = ph.tuned;
            since = ng_ms();
            seeks = 1;
            music_wish('u', 0);
        }
    }
    for (;;) {
        int on = radio_plays(), khz = music->khz, starts = music->state == MUSIC_STARTS || music->state == MUSIC_PAUSED; /* after a call */

        if (seeks && (ph.tuned != tuned || ng_ms() - since > 15000)) {
            seeks = 0;
        }
        frame("Radio", "Options", "Back");
        ng_icon(NG_W / 2 - 12, TOP + 10, ng_icon_boom_box, on ? NG_ACCENT : NG_SILVER);
        radio_name(t, sizeof t, khz);
        ng_text_mid(&ng_large, 0, TOP + 42, NG_W, on ? NG_TEXT : NG_DIM, t);
        ng_text_mid(&ng_small, 0, TOP + 64, NG_W, NG_ACCENT, seeks ? "Searching..." : starts                        ? "One moment..."
                                                                                  : !on && music->wrong             ? "The radio does not answer"
                                                                                  : !on                             ? "Off"
                                                                                  : radio_find(khz) < 0             ? ""
                                                                                  : radio_names[radio_find(khz)][0] ? radio_names[radio_find(khz)]
                                                                                                                    : "Kept");
        ng_rect(12, TOP + 90, NG_W - 24, 1, NG_DIM);
        for (i = 88; i <= 108; i += 2) {
            x = 12 + (NG_W - 25) * (i * 1000 - RADIO_LOW) / (RADIO_HIGH - RADIO_LOW);
            ng_rect(x, TOP + 84, 1, 6, NG_DIM);
        }
        for (i = 0; i < radio_kept_n; i++) {
            x = 12 + (NG_W - 25) * (radio_kept[i] - RADIO_LOW) / (RADIO_HIGH - RADIO_LOW);
            ng_rect(x - 1, TOP + 92, 3, 3, NG_SILVER);
        }
        x = 12 + (NG_W - 25) * (khz - RADIO_LOW) / (RADIO_HIGH - RADIO_LOW);
        ng_rect(x - 1, TOP + 78, 3, 14, NG_ACCENT);
        music_volume(TOP + 122);
        ng_show();
        key = ui_key(seeks || starts ? 300 : -1);
        khz = music->khz;
        if (is_back(key) || key == KEY_MP3) {
            radio_leaves(khz);
            return key == KEY_MP3;
        }
        if (key == NG_LSOFT) {
            l.n = l.is = i = 0;
            list_add(&l, "Stations");
            list_add(&l, "Frequency");
            list_add(&l, radio_find(khz) < 0 ? "Save this station" : "Rename this station");
            list_add(&l, music->headset ? "Use the loudspeaker" : "Use a headset");
            list_add(&l, "Music");
            list_add(&l, on ? "Turn off" : "Turn on");
            if (radio_find(khz) >= 0) {
                list_add(&l, "Forget this station");
            }
            key = list_run("Radio", &l, &i, "Choose", 0);
            if (!key) {
                khz = radio_kept_n ? radio_list(khz) : 0;
                if (khz) {
                    radio_go(on, khz);
                } else if (!radio_kept_n) {
                    message("Radio", "No station is saved yet. Find one with left and right or type its frequency, then choose Save this station.");
                }
            } else if (key == 1) {
                khz = radio_type();
                if (khz) {
                    radio_go(on, khz);
                }
            } else if (key == 2) {
                radio_keep(khz);
            } else if (key == 3) {
                music->headset = !music->headset;
                music_wish('v', 0);
            } else if (key == 4) {
                radio_leaves(khz);
                return 1;
            } else if (key == 5) {
                radio_turn(!on, khz);
            } else if (key == 6) {
                radio_forget(radio_find(khz));
            }
        } else if (is_ok(key)) {
            radio_turn(!on, khz);
        } else if ((key == KEY_LEFT || key == KEY_RIGHT) && on && !seeks) {
            tuned = ph.tuned;
            since = ng_ms();
            seeks = 1;
            music_wish(key == KEY_RIGHT ? 'u' : 'd', 0);
        } else if ((key == KEY_4 || key == KEY_6) && on && !seeks) { /* a little further */
            khz += key == KEY_6 ? 50 : -50;
            khz = khz < RADIO_LOW ? RADIO_HIGH : khz > RADIO_HIGH ? RADIO_LOW
                                                                  : khz;
            music_wish('r', khz);
            poll(NULL, 0, 100);
        } else if ((key == KEY_UP && music->volume < MUSIC_LOUDEST) || (key == KEY_DOWN && music->volume)) {
            music->volume += key == KEY_UP ? 1 : -1;
            music_wish('v', 0);
        }
    }
}

/* Goes on when this page is left, until a program starts. */
static void music_page(int key)
{
    static List l;
    char t[64];
    int i, w = NG_W - 24, y = TOP + 104;

    if (music_begin()) {
        message("Music", "Not enough memory.");
        return;
    }
    if ((key == KEY_RADIO || (!key && radio_plays())) && !radio()) {
        return;
    }
    if (key >= 0 && !music_plays() && music->state != MUSIC_PAUSED) {
        int was = music->n;

        frame("Music", "", "");
        ng_text_mid(&ng_small, 0, 96, NG_W, NG_DIM, "Looking for songs...");
        ng_show();
        music_find();
        if (music->n != was) {
            music->track = 0;
        }
    }
    for (;;) {
        int plays = music_plays(), on = plays || music->state == MUSIC_PAUSED, much = music->length;

        frame("Music", "Options", "Back");
        if (!music->n) {
            text_box(TOP + 6, NG_TEXT, "There are no songs on the memory card. Put MP3 files on it, in any folder.");
        } else {
            ng_icon(NG_W / 2 - 12, TOP + 14, ng_icon_boom_box, plays ? NG_ACCENT : NG_SILVER);
            music_title(t, sizeof t, music->track);
            ng_text_mid(&ng_small, 4, TOP + 50, NG_W - 8, NG_TEXT, t);
            snprintf(t, sizeof t, "%d of %d", music->track + 1, music->n);
            ng_text_mid(&ng_small, 0, TOP + 66, NG_W, NG_DIM, t);
            ng_text_mid(&ng_small, 0, TOP + 84, NG_W, NG_ACCENT, music->wrong > 0 && !on ? "This song cannot be played" : music->wrong && !on        ? music->wrong == -1 ? "The music DSP does not answer" : music_card_big() ? "No music from cards over 1 GB"
                                                                                                                                                                                                                               : "The DSP cannot read the card"
                                                                                                                      : music->state == MUSIC_PAUSED ? "Pause"
                                                                                                                      : music->state == MUSIC_WAITS  ? "Waits for the card"
                                                                                                                                                     : "");
            ng_rect(12, y, w, 4, NG_SELECT);
            if (on && much > 0) {
                i = music->seconds < much ? music->seconds : much;
                ng_rect(12, y, w * i / much, 4, NG_ACCENT);
                music_time(t, sizeof t, much);
                ng_text(&ng_small, NG_W - 12 - (int)strlen(t) * 6, y + 8, 60, NG_DIM, t);
            }
            if (on) {
                music_time(t, sizeof t, much > 0 && music->seconds > much ? much : music->seconds);
                ng_text(&ng_small, 12, y + 8, 60, NG_DIM, t);
            }
            music_volume(y + 44);
        }
        ng_show();
        key = ui_key(music->state == MUSIC_STARTS ? 200 : music->state == MUSIC_PLAYS || music->state == MUSIC_WAITS ? 1000
                                                                                                                     : -1);
        if (is_back(key) || (key == KEY_RADIO && !radio())) {
            return;
        }
        if (key == NG_LSOFT) {
            l.n = l.is = i = 0;
            list_add(&l, "Radio");
            if (music->n) {
                list_add(&l, "Songs");
                list_add(&l, music->headset ? "Use the loudspeaker" : "Use a headset");
                list_add(&l, "Stop");
            }
            key = list_run("Music", &l, &i, "Choose", 0);
            if (!key) {
                if (!radio()) {
                    return;
                }
            } else if (key == 1 && (i = music_list()) >= 0) {
                music_wish('p', i);
                poll(NULL, 0, 100);
            } else if (key == 2) {
                music->headset = !music->headset;
                music_wish('v', 0);
            } else if (key == 3) {
                music_wish('s', 0);
                poll(NULL, 0, 100);
            }
        } else if (!music->n) {
            continue;
        } else if (is_ok(key)) {
            if (on) {
                music_wish(' ', 0);
            } else {
                music_wish('p', music->track);
            }
            poll(NULL, 0, 100);
        } else if (key == KEY_LEFT || key == KEY_RIGHT) {
            i = key == KEY_RIGHT ? music->track + 1 : music->seconds > 3 ? music->track
                                                                         : music->track - 1;
            i = i < 0 ? music->n - 1 : i < music->n ? i
                                                    : 0;
            if (on) {
                music_wish('p', i);
                poll(NULL, 0, 100);
            } else {
                music->track = i;
            }
        } else if ((key == KEY_UP && music->volume < MUSIC_LOUDEST) || (key == KEY_DOWN && music->volume)) {
            music->volume += key == KEY_UP ? 1 : -1;
            music_wish('v', 0);
        }
    }
}

/* With the key that was pressed for it, 0 from the menu: then it is what plays, or -1 as a
 * song has just been chosen */
static void listen_to(int key)
{
    if (music_there()) {
        listening = 1;
        music_page(key);
        listening = 0;
    }
}

static void music_player(void) { listen_to(0); }

/* --- the Clock app --- */

/* Alarms and the calendar are of no use without the time: 1 if it is known */
static int clock_known(void)
{
    Date d;

    if (clock_now(&d) && clock_dated(&d)) {
        return 1;
    }
    message("Clock", "Set the date and the time first.");
    date_time();
    return clock_now(&d) && clock_dated(&d);
}

static void clock_text(char *to, unsigned int s) /* "07:00" */
{
    char b[DATE_TEXT];
    Date d = date_of(s);

    date_text(&d, b);
    strcpy(to, b + 11);
}

static int alarm_days_page(int days)
{
    static const char *const names[] = { "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday" };
    static const unsigned char usual[] = { 0, 127, 31, 96 };
    static List l;
    unsigned char on[7];
    int at = 4, i;

    l.n = 0;
    list_add(&l, "Once");
    list_add(&l, "Every day");
    list_add(&l, "Monday to Friday");
    list_add(&l, "Saturday and Sunday");
    list_add(&l, "Choose the days");
    for (i = 0; i < 4; i++) {
        at = days == usual[i] ? i : at;
    }
    l.is = at + 1;
    i = list_run("Days", &l, &at, "Choose", 0);
    l.is = 0;
    if (i < 0) {
        return days;
    }
    if (i < 4) {
        return usual[i];
    }
    l.n = at = 0;
    for (i = 0; i < 7; i++) {
        list_add(&l, names[i]);
    }
    for (;;) {
        for (i = 0; i < 7; i++) {
            on[i] = days >> i & 1;
        }
        way.stars = on;
        i = list_run("Days", &l, &at, "On or off", 0);
        way.stars = NULL;
        if (i == -1) {
            return days;
        }
        if (i >= 0 || i == -6) {
            days ^= 1 << at;
        }
    }
}

static int alarm_edit_time(Alarm *a)
{
    char b[8] = "00:00";

    date_put(b, a->hour, 2);
    date_put(b + 3, a->minute, 2);
    if (!type_digits("Alarm", "Hour and minute", b, good_time)) {
        return 0;
    }
    a->hour = (unsigned char)(alarm_time(b) / 60);
    a->minute = (unsigned char)(alarm_time(b) % 60);
    a->from = clock_local();
    a->on = 1;
    return 1;
}

static void alarms_page(void)
{
    static List l, what;
    int at = 0;

    while (clock_known()) {
        int i, k = 0;

        l.n = 0;
        for (i = 0; i < cl.alarms; i++) {
            char b[48] = "00:00 ";
            Alarm *a = &cl.alarm[i];

            date_put(b, a->hour, 2);
            date_put(b + 3, a->minute, 2);
            strlcat(b, a->on ? "" : "off, ", sizeof b);
            alarm_days(b + strlen(b), a->days);
            list_add(&l, b);
        }
        if (cl.alarms < ALARMS) {
            list_add(&l, "New alarm");
        }
        way.left = "Options";
        i = list_run_clear("Alarms", &l, &at, "", 0);
        way.left = NULL;
        if (i == -1) {
            return;
        }
        if (at >= cl.alarms) {
            Alarm new = { 7, 0, 0, 1, 0 };

            if ((i >= 0 || i == -4) && alarm_edit_time(&new)) {
                new.days = (unsigned char)alarm_days_page(0);
                cl.alarm[cl.alarms++] = new;
                kept(clock_save());
            }
            continue;
        }
        if (i == -4) {
            what.n = 0;
            list_add(&what, cl.alarm[at].on ? "Turn off" : "Turn on");
            list_add(&what, "Change time");
            list_add(&what, "Change days");
            list_add(&what, "Delete");
            k = list_run(l.name[at], &what, &k, "Choose", 0);
            i = k ? i : at;
            if (k == 1) {
                alarm_edit_time(&cl.alarm[at]);
            } else if (k == 2) {
                cl.alarm[at].days = (unsigned char)alarm_days_page(cl.alarm[at].days);
                cl.alarm[at].from = clock_local();
            }
        }
        if (i >= 0) {
            cl.alarm[at].on = !cl.alarm[at].on;
            cl.alarm[at].from = clock_local();
        } else if ((i == -3 || k == 3) && sure_delete(l.name[at])) {
            cl.alarms--;
            memmove(cl.alarm + at, cl.alarm + at + 1, (size_t)(cl.alarms - at) * sizeof cl.alarm[0]);
        } else if (k != 1 && k != 2) {
            continue;
        }
        kept(clock_save());
    }
}

static unsigned int timer_typed(const char *b) /* "00:05:00" */
{
    return (unsigned int)(date_get(b, 2) * 3600 + date_get(b + 3, 2) * 60 + date_get(b + 6, 2));
}

static int good_length(const char *b) { return timer_typed(b) > 0 && date_get(b + 3, 2) < 60 && date_get(b + 6, 2) < 60; }

/* 0 if it stays as it is */
static unsigned int timer_edit(unsigned int s)
{
    char b[12] = "00:00:00";

    date_put(b, (int)(s / 3600u), 2);
    date_put(b + 3, (int)(s / 60u % 60u), 2);
    date_put(b + 6, (int)(s % 60u), 2);
    return type_digits("Timer", "Hours, minutes, seconds", b, good_length) ? timer_typed(b) : 0;
}

static void timer_turn(Timer *t)
{
    if (t->end) {
        t->left = timer_left(t, clock_found());
        t->end = 0;
    } else {
        t->end = clock_found() + t->left;
    }
}

static void timers_page(void)
{
    static List l, what;
    int at = 0;

    for (;;) {
        int i, k = 0, runs = 0;
        unsigned int s;

        l.n = 0;
        for (i = 0; i < cl.timers; i++) {
            const Timer *t = &cl.timer[i];
            char b[48];

            alarm_length(b, timer_left(t, clock_found()));
            if (t->end || t->left != t->length) {
                strcpy(b + strlen(b), " of ");
                alarm_length(b + strlen(b), t->length);
                strcpy(b + strlen(b), t->end ? "" : ", stands");
            }
            runs |= t->end != 0;
            list_add(&l, b);
        }
        if (cl.timers < TIMERS) {
            list_add(&l, "New timer");
        }
        way.left = "Options";
        i = list_run_clear("Timers", &l, &at, "", runs ? 500 : 0);
        way.left = NULL;
        if (i == -1) {
            return;
        }
        if (i == -2) {
            continue;
        }
        if (at >= cl.timers) {
            if (i != -3 && (s = timer_edit(300))) {
                Timer new = { s, s, 0 };

                timer_turn(&new);
                cl.timer[cl.timers++] = new;
                kept(clock_save());
            }
            continue;
        }
        if (i == -4) {
            what.n = 0;
            list_add(&what, cl.timer[at].end ? "Stop" : "Start");
            list_add(&what, "From the beginning");
            list_add(&what, "Change");
            list_add(&what, "Delete");
            k = list_run("Timer", &what, &k, "Choose", 0);
            i = k ? i : at;
        }
        s = k == 1 ? cl.timer[at].length : k == 2 ? timer_edit(cl.timer[at].length)
                                                  : 0;
        if (i >= 0) {
            timer_turn(&cl.timer[at]);
        } else if (s) {
            cl.timer[at].length = cl.timer[at].left = s;
            cl.timer[at].end = 0;
            timer_turn(&cl.timer[at]);
        } else if ((i == -3 || k == 3) && sure_delete("Timer")) {
            cl.timers--;
            memmove(cl.timer + at, cl.timer + at + 1, (size_t)(cl.timers - at) * sizeof cl.timer[0]);
        } else {
            continue;
        }
        kept(clock_save());
    }
}

/* "1:02:03.4" */
static void stopwatch_text(char *to, unsigned int ms)
{
    int n;

    alarm_length(to, ms / 1000);
    n = (int)strlen(to);
    to[n] = '.';
    to[n + 1] = (char)('0' + ms / 100 % 10);
    to[n + 2] = 0;
}

#define LAPS 7 /* as many as the page has lines for */

/* It goes on when its page is left. */
static void stopwatch(void)
{
    static unsigned int start, kept_ms, lap[LAPS], last;
    static int runs, laps;

    for (;;) {
        unsigned int ms = kept_ms + (runs ? ng_ms() - start : 0);
        char t[32];
        int i, key;

        frame("Stopwatch", runs ? "Lap" : ms ? "Zero"
                                             : "",
              "Back");
        stopwatch_text(t, ms);
        ng_text_mid(&ng_large, 0, 36, NG_W, NG_ACCENT, t);
        for (i = 0; i < LAPS && i < laps; i++) { /* the last one first */
            snprintf(t, sizeof t, "%d", laps - i);
            ng_text(&ng_small, 30, 72 + i * 14, 40, NG_DIM, t);
            stopwatch_text(t, lap[(laps - 1 - i) % LAPS]);
            ng_text(&ng_small, 80, 72 + i * 14, 90, NG_TEXT, t);
        }
        if (!laps) {
            ng_text_mid(&ng_small, 0, 72, NG_W, NG_DIM, runs ? "Select stops it." : "Select starts it.");
        }
        ng_show();
        key = ui_key(runs ? 100 : -1);
        ms = kept_ms + (runs ? ng_ms() - start : 0);
        if (key == NG_OK || key == KEY_5) {
            kept_ms = ms;
            start = ng_ms();
            runs = !runs;
        } else if (key == NG_LSOFT && runs) {
            lap[laps++ % LAPS] = ms - last;
            last = ms;
        } else if (key == NG_LSOFT) {
            kept_ms = last = 0;
            laps = 0;
        } else if (is_back(key)) {
            return;
        }
    }
}

/* 0 if neither a server nor the time zone says what UTC is */
static unsigned int clock_universal(void)
{
    return clock_told ? clock_found() + clock_utc : clock_zone < 0 ? 0
                                                                   : clock_local() - (unsigned int)(zones[clock_zone].minutes * 60 + clock_summer * 3600);
}

static void city_add(void)
{
    static List l;
    int at = clock_zone < 0 ? 0 : clock_zone, i;

    l.n = 0;
    for (i = 0; i < ZONES; i++) {
        list_add(&l, zones[i].name);
    }
    i = list_run("Add a city", &l, &at, "Add", 0);
    if (i >= 0) {
        cl.city[cl.cities++] = (signed char)i;
        kept(clock_save());
    }
}

static void world_clock(void)
{
    static List l;
    int at = 0;

    if (!clock_known()) {
        return;
    }
    if (!clock_universal()) {
        message("World clock", "Choose the phone's own time zone first.");
        time_zone();
    }
    while (clock_universal()) {
        unsigned int utc = clock_universal();
        int i;

        l.n = 0;
        for (i = 0; i < cl.cities; i++) {
            int zone = cl.city[i], days;
            unsigned int there = utc + (unsigned int)(zones[zone].minutes * 60 + zone_summer(zone, utc) * 3600);
            char b[NAME + 24], *to;

            clock_text(b, there);
            strcpy(b + strlen(b), "  ");
            to = b + strlen(b);
            zone_name(to, zone);
            days = (int)(there / 86400u) - (int)(clock_local() / 86400u);
            strcpy(b + strlen(b), days > 0 ? ", tomorrow" : days < 0 ? ", yesterday"
                                                                     : "");
            list_add(&l, b);
        }
        if (cl.cities < CITIES) {
            list_add(&l, "Add a city");
        }
        i = list_run_clear("World clock", &l, &at, at < cl.cities ? "" : "Add", MOVES);
        if (i == -1) {
            return;
        }
        if (i >= cl.cities) {
            city_add();
        } else if (i == -3 && at < cl.cities && sure_delete(l.name[at] + 7)) {
            cl.cities--;
            memmove(cl.city + at, cl.city + at + 1, (size_t)(cl.cities - at));
            kept(clock_save());
        }
    }
}

/* A new one on this day, or another time or text for the one at i: 1 if something changed */
static int event_edit(unsigned int day, int i, int text_too)
{
    Event e = { day + 43200u, 1, 0, "" };
    char b[8];

    if (i >= 0) {
        e = cl.event[i];
    }
    if (i < 0 || !text_too) {
        clock_text(b, e.when);
        if (!type_digits(i < 0 ? "New entry" : "Time", "Hour and minute", b, good_time)) {
            return 0;
        }
        e.when = day + (unsigned int)alarm_time(b) * 60u;
    }
    if (text_too && (!write_text(e.text, "Save", EVENT_TEXT, TEXT_WORDS | (i < 0 ? 0 : TEXT_KEPT)) || !e.text[0])) {
        return 0;
    }
    if (i < 0) {
        e.rings = (unsigned char)sure("Ring then?", "No", "Yes");
    } else {
        event_remove(i);
    }
    event_add(e.when, e.rings, e.text);
    return 1;
}

static void day_page(unsigned int day)
{
    static List l, what;
    char title[DATE_TEXT];
    Date d = date_of(day);
    int at = 0;

    date_text(&d, title);
    title[10] = 0;
    for (;;) {
        int first = event_first(day), n = event_first(day + 86400u) - first, i, k = 0;

        l.n = 0;
        for (i = first; i < first + n; i++) {
            char b[NAME];

            clock_text(b, cl.event[i].when);
            b[5] = ' ';
            strlcpy(b + 6, cl.event[i].text, sizeof b - 6);
            list_add(&l, b);
        }
        if (cl.events < EVENTS) {
            list_add(&l, "New entry");
        }
        i = list_run_clear(title, &l, &at, "Choose", 0);
        if (i == -1) {
            return;
        }
        if (i >= n) {
            k = event_edit(day, -1, 1);
        } else if (i >= 0) {
            Event *e = &cl.event[first + i];

            what.n = 0;
            list_add(&what, e->rings ? "Rings: yes" : "Rings: no");
            list_add(&what, "Change text");
            list_add(&what, "Change time");
            list_add(&what, "Delete");
            k = list_run(e->text, &what, &k, "Choose", 0);
            i = k == 3 ? -3 : i;
            if (!k) {
                e->rings = !e->rings;
                k = 1;
            } else {
                k = k == 1 || k == 2 ? event_edit(day, first + i, k == 1) : 0;
            }
        }
        if (i == -3 && at < n && sure_delete(cl.event[first + at].text)) {
            event_remove(first + at);
            k = 1;
        }
        if (k) {
            kept(calendar_save());
        }
    }
}

/* The same day of another month, or its last one */
static unsigned int month_step(unsigned int day, int step)
{
    Date d = date_of(day);

    d.month += step;
    if (d.month < 1 || d.month > 12) {
        d.year += step;
        d.month = step < 0 ? 12 : 1;
    }
    if (d.year < DATE_FIRST || d.year > DATE_LAST) {
        return day;
    }
    d.day = d.day > date_days(d.year, d.month) ? date_days(d.year, d.month) : d.day;
    return date_seconds(&d);
}

static void calendar(void)
{
    static const char *const months[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
    static const char *const week[] = { "Mo", "Tu", "We", "Th", "Fr", "Sa", "Su" };
    unsigned int day;

    if (!clock_known()) {
        return;
    }
    day = clock_local() / 86400u * 86400u;
    for (;;) {
        Date d = date_of(day);
        unsigned int first = day - (unsigned int)(d.day - 1) * 86400u, today = clock_local() / 86400u * 86400u, next;
        int i, key, n;
        char t[NAME + 24];

        snprintf(t, sizeof t, "%s %d", months[d.month - 1], d.year);
        frame(t, "Open", "Back");
        for (i = 0; i < 7; i++) {
            ng_text_mid(&ng_small, 4 + i * 24, TOP + 4, 24, NG_DIM, week[i]);
        }
        for (i = 0; i < date_days(d.year, d.month); i++) {
            unsigned int s = first + (unsigned int)i * 86400u;
            int place = alarm_weekday(first) + i, x = 4 + place % 7 * 24, y = TOP + 18 + place / 7 * 20;

            if (s == day) {
                ng_rect(x, y, 24, 19, NG_ACCENT);
                ng_rect(x + 1, y + 1, 22, 17, NG_SELECT);
            }
            snprintf(t, sizeof t, "%d", i + 1);
            ng_text_mid(&ng_small, x, y + 3, 24, s == today ? NG_ACCENT : NG_TEXT, t);
            if (event_first(s) < event_first(s + 86400u)) {
                ng_rect(x + 7, y + 14, 10, 2, NG_ACCENT);
            }
        }
        i = event_first(day);
        n = event_first(day + 86400u) - i;
        if (n) {
            char more[8] = "";

            if (n > 1) {
                snprintf(more, sizeof more, "+%d", n - 1);
                ng_text(&ng_small, NG_W - 22, NG_H_PX - BOTTOM - 13, 20, NG_DIM, more);
            }
            clock_text(t, cl.event[i].when);
            strcpy(t + strlen(t), " ");
            strlcat(t, cl.event[i].text, sizeof t);
            ng_text(&ng_small, 6, NG_H_PX - BOTTOM - 13, NG_W - (n > 1 ? 32 : 10), NG_TEXT, t);
        }
        ng_show();
        key = ui_key(-1);
        next = key == KEY_LEFT ? day - 86400u : key == KEY_RIGHT       ? day + 86400u
                                            : key == KEY_UP            ? day - 7 * 86400u
                                            : key == KEY_DOWN          ? day + 7 * 86400u
                                            : key == KEY_NUMERIC_STAR  ? month_step(day, -1)
                                            : key == KEY_NUMERIC_POUND ? month_step(day, 1)
                                            : key == KEY_0             ? today
                                                                       : day;
        d = date_of(next);
        day = d.year < DATE_FIRST || d.year > DATE_LAST ? day : next;
        if (is_ok(key)) {
            day_page(day);
        } else if (is_back(key)) {
            return;
        }
    }
}

static void clock_app(void)
{
    static List l;
    int at = 0;

    card_look();
    l.n = 0;
    list_add(&l, "Alarms");
    list_add(&l, "Timers");
    list_add(&l, "Stopwatch");
    list_add(&l, "World clock");
    list_add(&l, "Calendar");
    for (;;) {
        switch (list_run("Clock", &l, &at, "Open", 0)) {
        case 0:
            alarms_page();
            break;
        case 1:
            timers_page();
            break;
        case 2:
            stopwatch();
            break;
        case 3:
            world_clock();
            break;
        case 4:
            calendar();
            break;
        case -1:
            return;
        }
    }
}

#define OWN_APPS 13 /* that are part of this program */

static void app_manager(void);

static const Tile own_apps[OWN_APPS] = {
    { "Calc", calculator, ng_icon_calculator },
    { "Clock", clock_app, ng_icon_calendar_clock },
    { "Notes", notes_key, ng_icon_notebook_pen },
    { "Pictures", pictures, ng_icon_image },
    { "Terminal", terminal, ng_icon_square_terminal },
    { "Saves", saves, ng_icon_save },
    { "GNUBoy", gameboy, ng_icon_gamepad_2 },
    { "Gamepad", controller, ng_icon_gamepad },
    { "Java", java, ng_icon_coffee },
    { "Link", phantom_link, ng_icon_ghost },
    { "Repair", repair, ng_icon_mop_sparkles },
    { "Manager", app_manager, ng_icon_package },
    { "Music", music_player, ng_icon_boom_box }, /* the last one: a QD has none */
};
static int own_apps_n;

#define APPS_FILE STORE "apps.txt"

static List app_list;  /* the programs: the system's, then the card's */
static List app_place; /* as the owner of the phone has put them; empty: by name */
static unsigned short app_order[OWN_APPS + ITEMS];

static const char *app_name(int i) { return i < own_apps_n ? own_apps[i].name : app_list.name[i - own_apps_n]; }

static int system_apps; /* so many of app_list are in /apps */

/* As it calls itself, or its file */
static const char *app_title(const AppKnown *k, const char *file) { return k && k->label.name[0] ? k->label.name : file; }

/* NULL for what is part of this program */
static const AppKnown *app_of(int i)
{
    char path[sizeof CARD_APPS + NAME];

    if (i < own_apps_n) {
        return NULL;
    }
    snprintf(path, sizeof path, "%s/%s", i - own_apps_n < system_apps ? "/apps" : CARD_APPS, app_name(i));
    return app_known(path);
}

static const char *app_shown(int i) { return app_title(app_of(i), app_name(i)); }

/* One that came after they were moved has no place yet, so it is behind them. */
static int app_rank(int i)
{
    int k;

    for (k = 0; k < app_place.n && strcmp(app_place.name[k], app_name(i)); k++) {
    }
    return k;
}

static void apps_sort(int n)
{
    int i, k;

    for (i = 0; i < n; i++) {
        int rank = app_rank(i);

        for (k = i; k; k--) {
            int other = app_rank(app_order[k - 1]);

            if (other < rank || (other == rank && !later(app_shown(app_order[k - 1]), app_shown(i)))) {
                break;
            }
            app_order[k] = app_order[k - 1];
        }
        app_order[k] = (unsigned short)i;
    }
}

static void apps_load(void)
{
    static int done;
    static Store s;
    char name[NAME];

    if (done || !store_mounted) {
        return;
    }
    done = 1;
    if (!store_read(&s, APPS_FILE)) {
        while (store_line(&s, name, sizeof name)) {
            if (name[0]) {
                list_add(&app_place, name);
            }
        }
    }
}

static int apps_save(void)
{
    static Store s;
    int i;

    if (store_begin(&s)) {
        return -1;
    }
    for (i = 0; i < app_place.n; i++) {
        store_text(&s, app_place.name[i]);
        store_text(&s, "\r\n");
    }
    return store_end(&s, APPS_FILE, NULL);
}

/* Only what is used: the rest of a list takes no memory */
static void places_copy(List *to, const List *from)
{
    to->n = from->n;
    memcpy(to->name, from->name, (size_t)from->n * NAME);
}

/* The tile at one place goes to another, and those between move up. */
static void app_move(int from, int to)
{
    char name[NAME];
    int step = from < to ? 1 : -1;

    memcpy(name, app_place.name[from], NAME);
    for (; from != to; from += step) {
        memcpy(app_place.name[from], app_place.name[from + step], NAME);
    }
    memcpy(app_place.name[to], name, NAME);
}

/* --- the programs of others, on the card --- */

static void app_path(char *path, int size, const char *file)
{
    snprintf(path, (size_t)size, "%s/%s", CARD_APPS, file);
}

static void app_details(const char *path, const char *file)
{
    const AppKnown *k = app_known(path);

    if (!k) {
        return;
    }
    snprintf(text, sizeof text, "%s%s%s%s%s%s%s%s%s\n%d KB, the file is\n%s", k->label.about, k->label.about[0] ? "\n\n" : "",
             k->label.version[0] ? "Version " : "", k->label.version, k->label.version[0] ? "\n" : "",
             k->label.author[0] ? "By " : "", k->label.author, k->label.author[0] ? "\n" : "", is_nga(path) ? "With its source code" : "Without source code", (k->size + 1023) / 1024, path + 6);
    view(app_title(k, file));
}

/* What people have put into nglinux/apps */
static void app_manager(void)
{
    static List files, l, what;
    static unsigned short order[ITEMS];
    int at = 0;

    for (;;) {
        char path[sizeof CARD_APPS + NAME];
        int i, k, key;

        list_dir(CARD_APPS, &files);
        for (i = l.n = l.is = 0; i < files.n; i++) { /* by title */
            const char *title;

            app_path(path, sizeof path, files.name[i]);
            title = app_title(app_known(path), files.name[i]);
            for (k = l.n++; k && later(l.name[k - 1], title); k--) {
                memcpy(l.name[k], l.name[k - 1], NAME);
                order[k] = order[k - 1];
            }
            strlcpy(l.name[k], title, NAME);
            order[k] = (unsigned short)i;
        }
        if (!l.n) {
            message("Manager", "There are no apps on the memory card yet. Their files go into nglinux/apps there. The README of PhantomOS says how to write one.");
            return;
        }
        at = at < l.n ? at : l.n - 1;
        i = list_run_clear("Manager", &l, &at, "Choose", 0);
        if (i == -1) {
            return;
        }
        if (i != -3 && i < 0) {
            continue;
        }
        app_path(path, sizeof path, files.name[order[at]]);
        if (i == -3) {
            files_ask_delete(path);
            continue;
        }
        what.n = what.is = key = 0;
        list_add(&what, "Open");
        list_add(&what, "Details");
        list_add(&what, "Delete");
        if (is_nga(path)) { /* others cannot be sent */
            list_add(&what, "Send with Arena");
            list_add(&what, "Source code");
        }
        key = list_run(l.name[at], &what, &key, "Choose", 0);
        if (!key) {
            run_with(l.name[at], path, NULL);
        } else if (key == 1) {
            app_details(path, files.name[order[at]]);
        } else if (key == 2) {
            files_ask_delete(path);
        } else if (key == 3) {
            share_send('a', path, l.name[at]);
        } else if (key == 4) {
            nga_page(path, l.name[at]);
        }
    }
}

/* The calculator, the system's programs and the card's */
static void apps(void)
{
    static List l, before;
    static int at;
    static char chosen[NAME]; /* it stays chosen when the card's come */
    int moving = 0;

    own_apps_n = OWN_APPS - !music_there();
    for (;;) {
        int n, i, key, was;

        card_look();
        apps_load();
        list_dir("/apps", &app_list);
        system_apps = app_list.n;
        list_more(CARD_APPS, &app_list);
        n = own_apps_n + app_list.n;
        apps_sort(n);
        for (i = 0; i < n; i++) {
            at = strcmp(app_name(app_order[i]), chosen) ? at : i;
        }
        at = tile_move(0, at, n);
        frame(moving ? "Move" : "Apps", moving ? "Done" : "Options", moving ? "Cancel" : "Back");
        tile_scroll(at, n);
        for (i = 0; i < n; i++) {
            const AppKnown *k = app_of(app_order[i]);

            tile(i, at, app_title(k, app_name(app_order[i])), k ? (k->has_icon ? k->label.icon : NULL) : app_order[i] < own_apps_n ? own_apps[app_order[i]].icon
                                                                                                                                   : NULL);
        }
        ng_show();
        key = ui_key(card_tries ? 1000 : -1);
        was = at;
        at = tile_move(key, at, n);
        if (moving) {
            if (key == NG_LSOFT || is_ok(key)) {
                moving = 0;
                kept(apps_save());
            } else if (is_back(key)) {
                moving = 0;
                places_copy(&app_place, &before);
            } else if (at != was) {
                app_move(was, at);
            }
            continue;
        }
        strlcpy(chosen, app_name(app_order[at]), sizeof chosen);
        if (is_back(key)) {
            return;
        }
        i = app_order[at];
        if (key == NG_PENCIL) {
            notes_key();
        } else if (key == NG_LSOFT) {
            l.n = key = 0;
            list_add(&l, "Move");
            if (app_place.n) {
                list_add(&l, "Sort by name");
            }
            key = list_run(app_shown(i), &l, &key, "Choose", 0);
            if (!key) {
                places_copy(&before, &app_place);
                app_place.n = 0;
                for (i = 0; i < n; i++) {
                    list_add(&app_place, app_name(app_order[i]));
                }
                moving = app_place.n == n;
            } else if (key == 1) {
                app_place.n = 0;
                kept(apps_save());
            }
        } else if (is_ok(key) && i < own_apps_n) {
            own_apps[i].open();
        } else if (is_ok(key)) {
            char path[sizeof CARD_APPS + NAME];

            snprintf(path, sizeof path, "%s/%s", i - own_apps_n < system_apps ? "/apps" : CARD_APPS, app_name(i));
            run_with(app_shown(i), path, NULL);
        }
    }
}

#define TEL 2 /* tiles that need a telephone: the first ones */

static const Tile tiles[] = {
    { "Phone", phone, ng_icon_phone },
    { "Messages", messages, ng_icon_mail },
    { "Contacts", contact_list, ng_icon_users },
    { "Symbian", games, ng_icon_circle_letter_s },
    { "Apps", apps, ng_icon_layout_grid },
    { "Files", files, ng_icon_folder },
    { "Arena", arena_app, ng_icon_users_round_collaboration },
    { "Settings", settings, ng_icon_settings },
    { "System", system_info, ng_icon_cpu },
};
#define TILES ((int)(sizeof tiles / sizeof tiles[0]))

/* The keypad lock, on and off as in Nokia's software: left softkey, then star
 * soon after it. Calls still come through. */
#define LOCK_MS    1500
#define LOCK_LIGHT 3 /* seconds: there is little to see */

static int star(void)
{
    unsigned int start = ng_ms();
    int past;

    while ((past = (int)(ng_ms() - start)) < LOCK_MS) {
        int key = ui_key(LOCK_MS - past);

        if (key != UI_REDRAW) {
            return key == KEY_NUMERIC_STAR;
        }
    }
    return 0;
}

static void lock_page(const char *softkey, const char *text)
{
    frame("N-GAGE", softkey, "");
    ng_icon((NG_W - 24) / 2, 66, ng_icon_lock, NG_ACCENT);
    ng_text_mid(&ng_small, 0, 102, NG_W, NG_TEXT, text);
    ng_show();
}

/* The only key that turns the light on; 0: any does. */
static void light_key(int key)
{
    char b[8];
    int fd = open("/sys/module/keypad/parameters/light_key", O_WRONLY);

    if (fd >= 0) {
        snprintf(b, sizeof b, "%d", key);
        write(fd, b, strlen(b));
        close(fd);
    }
}

static void lock(void)
{
    int asked = 0;

    locked = 1;
    light_for(LOCK_LIGHT);
    light_key(NG_LSOFT);
    no_tasks++;
    no_power++;
    for (;;) {
        int key;

        lock_page("Unlock", asked ? "Now press *" : "Keypad locked");
        if (asked) {
            if (star()) {
                no_tasks--;
                no_power--;
                locked = 0;
                light_key(0);
                light_for(set.light);
                return;
            }
            asked = 0;
            continue;
        }
        key = ui_key(-1); /* the phone lies like this for hours */
        asked = key == NG_LSOFT;
    }
}

static void home(void)
{
    static int at, asked;

    for (;;) {
        int i, key, unread, tel = ph.fd >= 0;
        const char *name;
        char first[2] = "";
        const Tile *t = tel ? tiles : tiles + TEL;
        int n = tel ? TILES : TILES - TEL;

        leaving = 0;
        card_look();
        if (ph.code != PH_NO_CODE && !asked) {
            asked = 1; /* once: the Phone tile asks again */
            sim_code();
        }
        name = registered() && ph.network[0] ? ph.network : "N-GAGE";
        frame(name, "Lock", "");
        first[0] = name[0];
        if (isalpha((unsigned char)first[0]) && name[1] == '-') { /* as in N-Gage, and E-Plus */
            ng_text(&ng_small, tel ? 19 : 4, 3, 6, NG_RED, first);
        }
        tile_scroll(at, n);
        for (i = 0; i < n; i++) {
            tile(i, at, t[i].name, t[i].icon);
            unread = t[i].open == arena_app ? arena_unread(NULL) : t[i].open == messages ? sms_unread()
                                                                                         : 0;
            if (unread) {
                unread_sign(i % COLS * CELL_W + 42, TOP + 5 + i / COLS * CELL_H, unread);
            }
        }
        ng_show();
        key = ui_key(card_tries ? 1000 : -1);
        at = tile_move(key, at, n);
        if (tel && (digit(key) || key == KEY_SEND)) {
            if (key == KEY_SEND && ph.code == PH_NO_CODE) {
                call_list();
            } else if (ph.code == PH_NO_CODE) {
                dial(digit(key));
            } else {
                sim_code();
            }
        } else if (key == NG_LSOFT) {
            lock_page("", "Now press * to lock");
            if (star()) {
                lock();
            }
        } else if (key == NG_PENCIL) {
            notes_key();
        } else if (key == NG_OK && is_qd() && select_held()) {
            game_favourite();
        } else if (is_ok(key)) {
            t[at].open();
        }
    }
}

int main(void)
{
    int tty = open("/dev/tty0", O_RDWR);

    if (ng_open()) {
        return 1;
    }
    /* The screen and the keys are ours, not the console's. */
    if (tty >= 0) {
        ioctl(tty, KDSETMODE, KD_GRAPHICS);
        ioctl(tty, KDSKBMODE, K_OFF);
    }
    light_key(0); /* it was started again while the keys were locked */
    ph_open();
    set_deep(ph.fd >= 0); /* a QD has none */
    home();
    return 0;
}

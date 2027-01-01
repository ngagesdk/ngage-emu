/* What the owner of the phone chose, in nglinux/settings.txt on the memory
 * card: a name, a tab and a value on each line. The light's time is kept by
 * the kernel. */
#ifndef SETTINGS_H
#define SETTINGS_H

#include "../symbian/strength.h"
#include "clock.h"
#include "store.h"

#define SET_LOUDEST 5
#define SET_NAME    40

static struct
{
    char tune[SET_NAME]; /* of ring.h, or a file in nglinux/tones; empty: the first */
    int volume;          /* 0 is off */
    int message;         /* the same for a message's sound */
    int light;           /* seconds */
    int bright;          /* the light, 1 to 5 */
    int mhz;             /* the processor's clock while a game runs */
    char words[8];       /* the language to write in, a file in nglinux/words; empty: none */
    char words2[8];      /* another one to write at the same time; empty: none */
    int t9;              /* writing begins with WRITE_T9 of words.h */
    int screen;          /* seconds after the light until the screen goes off as well; -1: never */
    int lock;            /* minutes without a key until the keypad locks; 0: never */
    int fps;             /* games show their pictures per second; symbian/screen.h reads this one */
    int vibration;       /* of games, 0 (off) to VIBRATION_MOST; symbian/vibra.h reads this one */
    int deep;            /* the processor's deep sleep, see set_deep() */
    int logs;            /* the log is kept on the card, see log_keep() */
    int quiet;           /* do not disturb: only alarms make a sound by themselves */
} set = { "", SET_LOUDEST, SET_LOUDEST, 15, 5, 104, "en", "", 0, 60, 0, 0, VIBRATION_USUAL, 0, 0, 0 };

/* Turns it on, too. */
static void light_for(int seconds)
{
    char b[12];
    int fd = open(NG_LIGHT, O_WRONLY);

    if (fd >= 0) {
        write(fd, b, snprintf(b, sizeof b, "%d", seconds));
        close(fd);
    }
}

static void set_light(int seconds)
{
    set.light = seconds;
    light_for(seconds);
}

/* Of uem.c's 15 levels, each of which takes some 7 mA. Turns it on, too. */
static void set_bright(int n)
{
    char b[12];
    int fd = open("/sys/module/uem/parameters/brightness", O_WRONLY);

    set.bright = n;
    if (fd >= 0) {
        write(fd, b, snprintf(b, sizeof b, "%d", n * 3));
        close(fd);
    }
}

/* The screen's time, see uem.c. A game that is played without a key keeps its picture. */
static void screen_for(int seconds)
{
    static int now = -1;
    char b[12];
    int fd;

    if (seconds == now) {
        return;
    }
    fd = open("/sys/module/uem/parameters/screen", O_WRONLY);
    if (fd >= 0) {
        write(fd, b, snprintf(b, sizeof b, "%d", seconds));
        close(fd);
    }
    now = seconds;
}

/* Only games get another clock: whatever it does, the menu is there at the next start. */
static void set_speed(int mhz)
{
    char b[12];
    int fd = open("/sys/module/speed/parameters/mhz", O_WRONLY);

    if (fd >= 0) {
        write(fd, b, snprintf(b, sizeof b, "%d", mhz));
        close(fd);
    }
}

#define SET_DEPTH "/sys/module/idle/parameters/depth"

/* Whether the phone sleeps without its 26 MHz clock while nobody needs it, see idle.c */
static void set_deep(int on)
{
    int fd = open(SET_DEPTH, O_WRONLY);

    set.deep = on;
    if (fd >= 0) {
        write(fd, on ? "3" : "0", 1);
        close(fd);
    }
}

/* For the owner to feel it */
static void vibrate_once(int strength)
{
    char b[12];
    int fd = open("/sys/module/uem/parameters/vibrate", O_WRONLY);

    if (fd >= 0) {
        write(fd, b, snprintf(b, sizeof b, "%d %d", strength ? 400 : 0, strength));
        close(fd);
    }
}

static void set_load(void)
{
    static Store s;
    char line[80];

    if (store_read(&s, STORE "settings.txt")) {
        return;
    }
    while (store_line(&s, line, sizeof line)) {
        char *value = line, *name = store_field(&value);
        int n = atoi(value);

        if (!strcmp(name, "ringtone")) {
            strlcpy(set.tune, value, sizeof set.tune);
        } else if (!strcmp(name, "volume") && n >= 0 && n <= SET_LOUDEST) {
            set.volume = set.message = n; /* a file from before there were two has only this one */
        } else if (!strcmp(name, "messages") && n >= 0 && n <= SET_LOUDEST) {
            set.message = n;
        } else if (!strcmp(name, "light") && n >= 5 && n <= 600) {
            set_light(n);
        } else if (!strcmp(name, "bright") && n >= 1 && n <= 5) {
            set_bright(n);
        } else if (!strcmp(name, "screen") && n >= -1 && n <= 3600) {
            set.screen = n;
        } else if (!strcmp(name, "lock") && n >= 0 && n <= 60) {
            set.lock = n;
        } else if (!strcmp(name, "speed") && (n == 123 || n == 130 || n == 147)) {
            set.mhz = n;
        } else if (!strcmp(name, "fps")) {
            set.fps = n == 1;
        } else if (!strcmp(name, "vibration") && n >= 0 && n <= VIBRATION_MOST) {
            set.vibration = n;
        } else if (!strcmp(name, "deep")) { /* "deepsleep" is from when it was off at first */
            set_deep(n == 1);
        } else if (!strcmp(name, "logs")) {
            set.logs = n == 1;
        } else if (!strcmp(name, "quiet")) {
            set.quiet = n == 1;
        } else if (!strcmp(name, "words")) {
            strlcpy(set.words, strchr(value, '/') ? "" : value, sizeof set.words);
        } else if (!strcmp(name, "words2")) {
            strlcpy(set.words2, strchr(value, '/') ? "" : value, sizeof set.words2);
        } else if (!strcmp(name, "t9")) {
            set.t9 = n == 1;
        } else if (!strcmp(name, "zone")) {
            clock_zone = zone_find(value);
        } else if (!strcmp(name, "summer")) {
            clock_summer = n == 1;
        } else if (!strcmp(name, "clock")) {
            clock_set((unsigned int)n);
        }
    }
}

/* -1 without a card that can be written: they last until the restart then. */
static int set_save(void)
{
    static Store s;
    char b[240];

    if (store_begin(&s)) {
        return -1;
    }
    store_text(&s, "ringtone\t");
    store_text(&s, set.tune);
    store_text(&s, "\r\nwords\t");
    store_text(&s, set.words);
    store_text(&s, "\r\nwords2\t");
    store_text(&s, set.words2);
    if (clock_zone >= 0) {
        zone_name(b, clock_zone);
        store_text(&s, "\r\nzone\t");
        store_text(&s, b);
        store_text(&s, clock_summer ? "\r\nsummer\t1" : "\r\nsummer\t0");
    }
    snprintf(b, sizeof b, "\r\nt9\t%d\r\nvolume\t%d\r\nmessages\t%d\r\nlight\t%d\r\nbright\t%d\r\nscreen\t%d\r\nlock\t%d\r\nspeed\t%d\r\nfps\t%d\r\nvibration\t%d\r\ndeep\t%d\r\nlogs\t%d\r\nquiet\t%d\r\nclock\t%d\r\n", set.t9, set.volume, set.message, set.light, set.bright, set.screen, set.lock, set.mhz, set.fps, set.vibration, set.deep, set.logs, set.quiet, (int)clock_change);
    store_text(&s, b);
    return store_end(&s, STORE "settings.txt", NULL);
}

#endif

/* What the owner of the phone chose, in nglinux/settings.txt on the memory
 * card: a name, a tab and a value on each line. The light's time is kept by
 * the kernel. */
#ifndef SETTINGS_H
#define SETTINGS_H

#include "clock.h"
#include "store.h"

#define SET_LOUDEST 5
#define SET_NAME    40

static struct
{
    char tune[SET_NAME]; /* of ring.h, or a file in nglinux/tones; empty: the first */
    int volume;          /* 0 is off */
    int light;           /* seconds */
    int mhz;             /* the processor's clock while a game runs */
    char words[8];       /* the language to write in, a file in nglinux/words; empty: none */
    char words2[8];      /* another one to write at the same time; empty: none */
    int fps;             /* games show their pictures per second; symbian/screen.h reads this one */
} set = { "", SET_LOUDEST, 15, 104, "en", "", 0 };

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
            set.volume = n;
        } else if (!strcmp(name, "light") && n >= 5 && n <= 600) {
            set_light(n);
        } else if (!strcmp(name, "speed") && (n == 123 || n == 130 || n == 147)) {
            set.mhz = n;
        } else if (!strcmp(name, "fps")) {
            set.fps = n == 1;
        } else if (!strcmp(name, "words")) {
            strlcpy(set.words, strchr(value, '/') ? "" : value, sizeof set.words);
        } else if (!strcmp(name, "words2")) {
            strlcpy(set.words2, strchr(value, '/') ? "" : value, sizeof set.words2);
        } else if (!strcmp(name, "clock")) {
            clock_set((unsigned int)n);
        }
    }
}

/* -1 without a card that can be written: they last until the restart then. */
static int set_save(void)
{
    static Store s;
    char b[80];

    if (store_begin(&s)) {
        return -1;
    }
    store_text(&s, "ringtone\t");
    store_text(&s, set.tune);
    store_text(&s, "\r\nwords\t");
    store_text(&s, set.words);
    store_text(&s, "\r\nwords2\t");
    store_text(&s, set.words2);
    snprintf(b, sizeof b, "\r\nvolume\t%d\r\nlight\t%d\r\nspeed\t%d\r\nfps\t%d\r\nclock\t%d\r\n", set.volume, set.light, set.mhz, set.fps, (int)clock_change);
    store_text(&s, b);
    return store_end(&s, STORE "settings.txt", NULL);
}

#endif

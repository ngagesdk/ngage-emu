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
} set = { "", SET_LOUDEST, 15 };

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
    snprintf(b, sizeof b, "\r\nvolume\t%d\r\nlight\t%d\r\nclock\t%d\r\n", set.volume, set.light, (int)clock_change);
    store_text(&s, b);
    return store_end(&s, STORE "settings.txt", NULL);
}

#endif

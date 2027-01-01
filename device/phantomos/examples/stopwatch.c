/* A stopwatch, as an example of a program for PhantomOS. Copy it and change it:
 *
 *     python phantomos.py --app examples/stopwatch.c --run
 *
 * These lines are for Apps and its Manager; the options --name, --icon and so on do the
 * same. The icon is a name from https://lucide.dev/icons or an SVG file.
 *
 * @name Stopwatch
 * @icon timer
 * @version 1.1
 * @author PhantomOS
 * @about Measures time, and keeps the best one on the memory card.
 *
 * Select starts and stops, the left softkey sets it to zero, and the right
 * softkey ends it. ui/ng.h has the screen, the text and the keys. */
#define STORE_WAITS /* the user interface mounts the card */
#include "ng.h"
#include "store.h"
#include <stdio.h>
#include <string.h>

#define FILE_NAME STORE "stopwatch.txt"

static Store file; /* too big for the stack */

static unsigned int best_load(void)
{
    char line[16];

    if (!store_open() || store_read(&file, FILE_NAME) || !store_line(&file, line, sizeof line)) {
        return 0;
    }
    return (unsigned int)atoi(line);
}

static void best_save(unsigned int ms)
{
    char line[16];

    if (store_begin(&file)) { /* no card, or it is write-protected */
        return;
    }
    snprintf(line, sizeof line, "%u\r\n", ms);
    store_text(&file, line);
    store_end(&file, FILE_NAME, NULL);
}

/* nolibc's printf does not know %02u */
static void time_text(char *t, int size, unsigned int ms)
{
    snprintf(t, (size_t)size, "%u:%u%u.%u", ms / 60000, ms / 10000 % 6, ms / 1000 % 10, ms / 100 % 10);
}

static void draw(unsigned int ms, int runs, unsigned int best)
{
    char t[32] = "Best ";
    int hand = (int)(ms / 100 % 600) * NG_W / 600; /* across in a minute */

    ng_rect(0, 0, NG_W, NG_H_PX, NG_BACK);
    ng_bar(0, 16);
    ng_text(&ng_small, 4, 3, NG_W, NG_TEXT, "Stopwatch");

    if (best) {
        time_text(t + 5, sizeof t - 5, best);
        ng_text_mid(&ng_small, 0, 130, NG_W, NG_DIM, t);
    }
    time_text(t, sizeof t, ms);
    ng_text_mid(&ng_large, 0, 84, NG_W, runs ? NG_ACCENT : NG_TEXT, t);
    ng_rect(0, 110, NG_W, 2, NG_SELECT);
    ng_rect(0, 110, hand, 2, NG_ACCENT);

    ng_bar(NG_H_PX - 16, 16);
    ng_text(&ng_small, 4, NG_H_PX - 13, 80, NG_TEXT, "Zero");
    ng_text(&ng_small, NG_W - 28, NG_H_PX - 13, 28, NG_TEXT, "Exit");
    ng_show();
}

int main(void)
{
    unsigned int start = 0, kept = 0, best;
    int runs = 0;

    if (ng_open()) {
        return 1;
    }
    best = best_load();
    for (;;) {
        draw(kept + (runs ? ng_ms() - start : 0), runs, best);
        switch (ng_key(runs ? 100 : -1)) { /* 0 after 100 ms without a key */
        case NG_OK:
            if (runs) {
                kept += ng_ms() - start;
                if (!best || kept < best) {
                    best = kept;
                    best_save(best);
                }
            }
            start = ng_ms();
            runs = !runs;
            break;
        case NG_LSOFT:
            kept = 0;
            start = ng_ms();
            break;
        case NG_RSOFT:
            return 0;
        }
    }
}

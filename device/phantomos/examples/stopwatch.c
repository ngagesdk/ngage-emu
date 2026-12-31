/* A stopwatch, as an example of a program for the N-Gage's Linux:
 *
 *     python phantomos.py --app examples/stopwatch.c --run
 *
 * Select starts and stops, the left softkey sets it to zero, and the right
 * softkey ends it. ui/ng.h has the screen, the text and the keys. */
#include "ng.h"
#include <stdio.h>
#include <string.h>

static void draw(unsigned int ms, int runs)
{
    char t[16];
    int hand = (int)(ms / 100 % 600) * NG_W / 600; /* across in a minute */

    ng_rect(0, 0, NG_W, NG_H_PX, NG_BACK);
    ng_bar(0, 16);
    ng_text(&ng_small, 4, 3, NG_W, NG_TEXT, "Stopwatch");

    /* nolibc's printf does not know %02u */
    snprintf(t, sizeof t, "%u:%u%u.%u", ms / 60000, ms / 10000 % 6, ms / 1000 % 10, ms / 100 % 10);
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
    unsigned int start = 0, kept = 0;
    int runs = 0;

    if (ng_open()) {
        return 1;
    }
    for (;;) {
        draw(kept + (runs ? ng_ms() - start : 0), runs);
        switch (ng_key(runs ? 100 : -1)) { /* 0 after 100 ms without a key */
        case NG_OK:
            if (runs) {
                kept += ng_ms() - start;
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

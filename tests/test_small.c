/* Pictures made small for the Arena (device/phantomos/ui/small.h). */
#include "../device/phantomos/ui/small.h"
#include "test.h"

#define CHECK(what) CHECK_EQ("small: " #what, what, 1)

static Small s;
static unsigned short px[SMALL_MOST_W * SMALL_MOST_H], was[SMALL_MOST_W * SMALL_MOST_H], back[SMALL_MOST_W * SMALL_MOST_H];
static unsigned char b[90000], again[90000];
static char t[120000];

static unsigned int next(void)
{
    static unsigned int v = 1;

    v = v * 1103515245 + 12345;
    return v >> 16;
}

/* There and back, also as text: its size, 0 if something has changed */
static int same(int w, int h)
{
    int n, i, w2, h2;

    memcpy(was, px, sizeof was);
    n = small_make(&s, px, w, h, b, sizeof b);
    small_to_text(t, b, n);
    i = small_from_text(again, sizeof again, t);
    return n > 0 && i == (n + 3) / 4 * 4 && !memcmp(b, again, (size_t)n) && small_read(&s, again, i, back, &w2, &h2) && w2 == w && h2 == h && !memcmp(back, was, sizeof *px * (size_t)(w * h)) && !memcmp(px, was, sizeof px) ? n : 0;
}

void test_small(void)
{
    int i, n, w, h;

    CHECK(strlen(small_letters) == 85);
    memset(px, 0, sizeof px);
    n = same(176, 208);
    CHECK(n > 0 && n < 100);
    for (i = 0; i < 176 * 208; i++) { /* the worst there is */
        px[i] = (unsigned short)(next() & 0xFFF);
    }
    n = same(176, 208);
    CHECK(n > 54000 && n < 64000);
    CHECK(!small_make(&s, px, 176, 208, b, 50000));
    CHECK(same(1, 1) > 0 && same(1, 208) > 0 && same(176, 1) > 0 && same(3, 5) > 0);
    CHECK(!small_make(&s, px, 177, 1, b, sizeof b) && !small_make(&s, px, 0, 1, b, sizeof b));
    for (i = 0; i < 176 * 208; i++) { /* a soft one with some noise */
        px[i] = (unsigned short)((i / 176 / 14) << 8 | (i % 176 / 11) << 4 | (next() % 9 ? 5 : 6));
    }
    n = same(176, 208);
    CHECK(n > 0 && n < 9000);

    /* what comes may be anything */
    for (i = 0; i < 40; i++) {
        again[i] = (unsigned char)next();
    }
    again[0] = SMALL_KIND;
    again[1] = 176;
    again[2] = 208;
    CHECK(small_read(&s, again, 40, back, &w, &h));
    CHECK(!small_read(&s, again, 6, back, &w, &h));
    again[1] = 177;
    CHECK(!small_read(&s, again, 40, back, &w, &h));
    CHECK(small_from_text(again, 8, "0000") == -1 && small_from_text(again, 8, "000<0") == -1 && small_from_text(again, 8, "~~~~~") == -1);
    CHECK(small_from_text(again, 8, "000000000000000") == -1 && small_from_text(again, 8, "0000000000") == 8 && small_from_text(again, 8, "") == 0);
}

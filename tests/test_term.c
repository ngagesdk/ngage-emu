/* The terminal in the Linux user interface (device/phantomos/ui/term.h) */
#include "test.h"

#include "../device/phantomos/ui/term.h"

#define CHECK(x) CHECK_EQ(#x, !(x), 0)

static Term t;

static void print(const char *s) { term_write(&t, s, (int)strlen(s)); }

/* The line as text, without the spaces at its end */
static const char *line(int y, int back)
{
    static char b[TERM_W + 1];
    const unsigned short *c = term_line(&t, y, back);
    int i, n = 0;

    for (i = 0; i < t.w; i++) {
        b[i] = (char)(c[i] & 255);
        n = b[i] == ' ' ? n : i + 1;
    }
    b[n] = 0;
    return b;
}

void test_term(void)
{
    unsigned int seed = 1;
    int i;

    (void)letter_key; /* the keyboard uses these */
    (void)letter_capital;
    (void)text_from_utf8;
    (void)text_to_utf8;

    term_start(&t, 10, 4);
    print("one\r\ntwo\r\n0123456789AB");
    CHECK(!strcmp(line(0, 0), "one") && !strcmp(line(2, 0), "0123456789") && !strcmp(line(3, 0), "AB"));
    CHECK(t.x == 2 && t.y == 3);
    print("\r\nfive");
    CHECK(!strcmp(line(0, 0), "two") && t.olds == 1 && !strcmp(line(0, 1), "one") && !strcmp(line(1, 1), "two"));

    print("\033[2J\033[H\033[1;31mr\033[7ms\033[0mt");
    CHECK(t.c[0][0] == TERM_CELL('r', 9, 0) && t.c[0][1] == TERM_CELL('s', 0, 1) && t.c[0][2] == TERM_CELL('t', 7, 0));
    print("\033[3;4Hx\033[6n");
    CHECK((t.c[2][3] & 255) == 'x' && !strcmp(t.answer, "\033[3;5R"));
    print("\033[Habcdef\033[1;3H\033[2P");
    CHECK(!strcmp(line(0, 0), "abef"));
    print("\033[2@");
    CHECK(!strcmp(line(0, 0), "ab  ef"));
    print("\033[K");
    CHECK(!strcmp(line(0, 0), "ab"));

    print("\033[2J\033[H1\r\n2\r\n3\r\n4\033[2;3r\033[3;1H\n"); /* only the lines 2 and 3 move */
    CHECK(!strcmp(line(0, 0), "1") && !strcmp(line(1, 0), "3") && !strcmp(line(2, 0), "") && !strcmp(line(3, 0), "4"));
    print("\033[2;1H\033M");
    CHECK(!strcmp(line(1, 0), "") && !strcmp(line(2, 0), "3"));
    print("\033[r\033[2;1H\033[M");
    CHECK(!strcmp(line(1, 0), "3") && !strcmp(line(2, 0), "4"));

    print("\033[4;2H\033[?1049h\033[Hvi\033[?1049l");
    CHECK(!strcmp(line(0, 0), "1") && t.x == 1 && t.y == 3);
    print("\033[?25l\033[?1h\033]0;title\007");
    CHECK(t.hidden && t.keys && t.x == 1);

    print("\033c\303\244\320\226\342\202\254\360\237\230\200\tz");
    CHECK((t.c[0][0] & 255) == 0xE4 && (t.c[0][1] & 255) == 0x86 && (t.c[0][2] & 255) == 0x14 && (t.c[0][3] & 255) == '?' && (t.c[0][8] & 255) == 'z');

    print("\033c1\r\n2\r\n3\r\n4");
    term_size(&t, 6, 2);
    CHECK(!strcmp(line(0, 0), "3") && !strcmp(line(1, 0), "4") && t.y == 1 && t.olds == 2 && !strcmp(line(0, 2), "1"));

    for (i = 0; i < 300000; i++) { /* anything at all */
        static const char often[] = "\033\033[[;;?0123456789ABCDHJKLMPXSTr@mhlsu\n";
        char c;

        seed = seed * 1103515245u + 12345u;
        c = seed >> 16 & 1 ? often[(seed >> 20) % (sizeof often - 1)] : (char)(seed >> 20);
        term_write(&t, &c, 1);
        if (!(i % 5000)) {
            term_size(&t, i / 5000 % 2 ? TERM_W : 29, i / 5000 % 2 ? TERM_H_ : 17);
        }
        if (t.x < 0 || t.x >= t.w || t.y < 0 || t.y >= t.h || t.top < 0 || t.bottom >= t.h || t.top >= t.bottom) {
            check_eq(__FILE__, __LINE__, "the cursor is inside", 0, 1);
            break;
        }
    }
}

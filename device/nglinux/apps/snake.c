/* Snake. Rocker or 2, 4, 6 and 8 to steer; right softkey ends it. */
#include "ng.h"

#define SIZE 8
#define COLS (NG_W / SIZE)
#define ROWS 24
#define TOP  16
#define MAX  (COLS * ROWS)

static unsigned char field[MAX]; /* 1 snake */
static unsigned short body[MAX]; /* a ring, from tail to head */
static unsigned int seed;

static int food_place(void)
{
    int at;

    do {
        seed = seed * 1103515245u + 12345u;
        at = (int)((seed >> 8) % MAX);
    } while (field[at]);
    return at;
}

static void draw(int food, int head, int score, int over)
{
    char b[24];
    int i;

    ng_rect(0, 0, NG_W, TOP, 0x135);
    snprintf(b, sizeof b, "Snake  %d", score);
    ng_text(&ng_small, 4, 3, NG_W, 0xEEF, b);
    ng_rect(0, TOP, NG_W, NG_H_PX - TOP, 0x012);
    for (i = 0; i < MAX; i++) {
        if (field[i] || i == food) {
            ng_rect(i % COLS * SIZE, TOP + i / COLS * SIZE, SIZE - 1, SIZE - 1,
                    i == food ? 0xF44 : i == head ? 0xFF6
                                                  : 0x7E7);
        }
    }
    if (over) {
        ng_rect(18, 84, NG_W - 36, 46, 0x357);
        ng_text_mid(&ng_large, 18, 90, NG_W - 36, 0xEEF, "Game over");
        ng_text_mid(&ng_small, 18, 112, NG_W - 36, 0xEEF, "Select: again");
    }
    ng_show();
}

static int play(void)
{
    int tail = 0, len = 3, dir = 1, next = 1, head, food, i, score = 0;

    memset(field, 0, sizeof field);
    for (i = 0; i < len; i++) {
        body[i] = (unsigned short)(MAX / 2 + 2 + i);
        field[body[i]] = 1;
    }
    head = body[len - 1];
    food = food_place();
    for (;;) {
        unsigned int end = ng_ms() + (score < 30 ? 180 - score * 4 : 60);
        int left, x, y;

        draw(food, head, score, 0);
        while ((left = (int)(end - ng_ms())) > 0) {
            int key = ng_key(left);

            if (key == NG_RSOFT) {
                return 0;
            }
            if ((key == KEY_LEFT || key == KEY_4) && dir != 1) {
                next = -1;
            } else if ((key == KEY_RIGHT || key == KEY_6) && dir != -1) {
                next = 1;
            } else if ((key == KEY_UP || key == KEY_2) && dir != COLS) {
                next = -COLS;
            } else if ((key == KEY_DOWN || key == KEY_8) && dir != -COLS) {
                next = COLS;
            }
        }
        dir = next;
        x = head % COLS + (dir == 1) - (dir == -1);
        y = head / COLS + (dir == COLS) - (dir == -COLS);
        if (x < 0 || y < 0 || x >= COLS || y >= ROWS) {
            break;
        }
        head = y * COLS + x;
        if (head != food) {
            field[body[tail]] = 0;
            tail = (tail + 1) % MAX;
            len--;
        }
        if (field[head]) {
            break;
        }
        field[head] = 1;
        body[(tail + len++) % MAX] = (unsigned short)head;
        if (head == food) {
            score++;
            if (len == MAX) {
                break;
            }
            food = food_place();
        }
    }
    draw(food, head, score, 1);
    for (;;) {
        int key = ng_key(-1);

        if (key == NG_RSOFT || key == NG_CLEAR) {
            return 0;
        }
        if (key == NG_SELECT || key == NG_LSOFT) {
            return 1;
        }
    }
}

int main(void)
{
    if (ng_open()) {
        return 1;
    }
    seed = ng_ms();
    while (play()) {
    }
    return 0;
}

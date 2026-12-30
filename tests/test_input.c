/* Keyboard, gamepad and fullscreen layout tests: no window, no devices. */
#include "input.h"
#include "layout.h"

#include <stdio.h>
#include <string.h>

static int failures, checks;

void test_card(int *checks, int *failures);
void test_modem(int *checks, int *failures);
void test_modemnet(int *checks, int *failures);
void test_bthost(int *checks, int *failures);
void test_netgw(int *checks, int *failures);
void test_pad(int *checks, int *failures);
void test_gui(int *checks, int *failures);

#define CHECK(name, got, want)                                               \
    do {                                                                     \
        unsigned long g_ = (unsigned long)(got), w_ = (unsigned long)(want); \
        checks++;                                                            \
        if (g_ != w_) {                                                      \
            failures++;                                                      \
            printf("FAIL %s: got %lX, want %lX\n", name, g_, w_);            \
        }                                                                    \
    } while (0)

static void key(NgInput *in, SDL_Scancode sc, int down, int repeat)
{
    SDL_Event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    ev.key.scancode = sc;
    ev.key.down = down != 0;
    ev.key.repeat = repeat != 0;
    ng_input_event(in, &ev);
}

int main(int argc, char **argv)
{
    NgInput in;
    SDL_Event ev;
    (void)argc;
    (void)argv;

    /* The numpad is flipped into the phone's order. */
    CHECK("kp7", ng_input_scancode_key(SDL_SCANCODE_KP_7), NG_KEY_1);
    CHECK("kp8", ng_input_scancode_key(SDL_SCANCODE_KP_8), NG_KEY_2);
    CHECK("kp9", ng_input_scancode_key(SDL_SCANCODE_KP_9), NG_KEY_3);
    CHECK("kp5", ng_input_scancode_key(SDL_SCANCODE_KP_5), NG_KEY_5);
    CHECK("kp1", ng_input_scancode_key(SDL_SCANCODE_KP_1), NG_KEY_7);
    CHECK("kp3", ng_input_scancode_key(SDL_SCANCODE_KP_3), NG_KEY_9);
    CHECK("kp0", ng_input_scancode_key(SDL_SCANCODE_KP_0), NG_KEY_0);
    CHECK("w", ng_input_scancode_key(SDL_SCANCODE_W), NG_KEY_UP);
    CHECK("right", ng_input_scancode_key(SDL_SCANCODE_RIGHT), NG_KEY_RIGHT);
    CHECK("space", ng_input_scancode_key(SDL_SCANCODE_SPACE), NG_KEY_SELECT);
    CHECK("enter", ng_input_scancode_key(SDL_SCANCODE_RETURN), NG_KEY_SELECT);
    CHECK("q", ng_input_scancode_key(SDL_SCANCODE_Q), NG_KEY_LSOFT);
    CHECK("e", ng_input_scancode_key(SDL_SCANCODE_E), NG_KEY_RSOFT);
    CHECK("unmapped", ng_input_scancode_key(SDL_SCANCODE_Z), NG_KEY_COUNT);
    CHECK("pad south", ng_input_button_key(SDL_GAMEPAD_BUTTON_SOUTH), NG_KEY_5);
    CHECK("pad east", ng_input_button_key(SDL_GAMEPAD_BUTTON_EAST), NG_KEY_7);
    CHECK("pad lb", ng_input_button_key(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER), NG_KEY_LSOFT);

    /* Two keyboard keys on one N-Gage key: it stays down until both are up. */
    ng_input_init(&in);
    key(&in, SDL_SCANCODE_W, 1, 0);
    key(&in, SDL_SCANCODE_UP, 1, 0);
    CHECK("both held", ng_input_keys(&in), NG_KEY_BIT(NG_KEY_UP));
    key(&in, SDL_SCANCODE_W, 0, 0);
    CHECK("one released", ng_input_keys(&in), NG_KEY_BIT(NG_KEY_UP));
    key(&in, SDL_SCANCODE_UP, 0, 0);
    CHECK("both released", ng_input_keys(&in), 0);

    /* Several keys at once; auto-repeat changes nothing. */
    key(&in, SDL_SCANCODE_D, 1, 0);
    key(&in, SDL_SCANCODE_KP_9, 1, 0);
    key(&in, SDL_SCANCODE_KP_9, 1, 1);
    CHECK("chord", ng_input_keys(&in), NG_KEY_BIT(NG_KEY_RIGHT) | NG_KEY_BIT(NG_KEY_3));

    /* Losing focus releases everything. */
    memset(&ev, 0, sizeof ev);
    ev.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    ng_input_event(&in, &ev);
    CHECK("focus lost", ng_input_keys(&in), 0);

    {
        SDL_FRect opening = { 232, 136, 176, 208 }, frame, screen;
        ng_fullscreen_layout(1920, 1080, &opening, &frame, &screen);
        CHECK("fullscreen screen position", screen.x == 520.0f && screen.y == 20.0f, 1);
        CHECK("fullscreen screen size", screen.w == 880.0f && screen.h == 1040.0f, 1);
        CHECK("fullscreen frame position", frame.x == -640.0f && frame.y == -660.0f, 1);
        CHECK("fullscreen frame size", frame.w == 3200.0f && frame.h == 2400.0f, 1);

        ng_fullscreen_layout(600, 1600, &opening, &frame, &screen);
        CHECK("portrait screen position", screen.x == 36.0f && screen.y == 488.0f, 1);
        CHECK("portrait screen size", screen.w == 528.0f && screen.h == 624.0f, 1);
        CHECK("portrait frame position", frame.x == -660.0f && frame.y == 80.0f, 1);

        ng_fullscreen_layout(88, 104, &opening, &frame, &screen);
        CHECK("small screen size", screen.w == 88.0f && screen.h == 104.0f, 1);
        CHECK("small screen centered", screen.x == 0.0f && screen.y == 0.0f, 1);
    }

    /* Stick hysteresis: on at 50%, off below 37.5%. */
    CHECK("axis rest", ng_input_axis_on(0, 1, 0), 0);
    CHECK("axis 45% off", ng_input_axis_on(14745, 1, 0), 0);
    CHECK("axis 50% on", ng_input_axis_on(16384, 1, 0), 1);
    CHECK("axis 45% stays on", ng_input_axis_on(14745, 1, 1), 1);
    CHECK("axis 30% releases", ng_input_axis_on(9830, 1, 1), 0);
    CHECK("axis negative", ng_input_axis_on(-32768, 0, 0), 1);
    CHECK("axis wrong side", ng_input_axis_on(-32768, 1, 0), 0);

    test_card(&checks, &failures);
    test_modem(&checks, &failures);
    test_modemnet(&checks, &failures);
    test_bthost(&checks, &failures);
    test_netgw(&checks, &failures);
    test_pad(&checks, &failures);
    test_gui(&checks, &failures);
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}

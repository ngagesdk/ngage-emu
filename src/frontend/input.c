/* ngage-emu: keyboard and gamepad input.
 *
 * Keyboard (scancodes, so the layout is the same on any keyboard language):
 *   navigation     W A S D  and the arrow keys
 *   rocker press   Space, Enter, numpad Enter
 *   number keys    the numpad, turned to phone order (numpad 7 8 9 are
 *                  the phone's 1 2 3 and numpad 1 2 3 its 7 8 9); also the
 *                  number row. Numpad / and * are the phone's * and #.
 *   softkeys       Q and E (left and right of W, like on the phone), F1 F2
 *   green / red    F3 / F4, Escape is red too
 *   menu           Tab        C (clear)   Backspace
 *   edit (pencil)  Shift      power       F12
 *
 * Gamepad (SDL's standard layout; on a PlayStation pad South is Cross):
 *   navigation     D-pad, left stick       rocker press  West, left stick click
 *   5 and 7        South and East: the N-Gage's own game buttons
 *   0              North                   * and #       left / right trigger
 *   softkeys       left / right shoulder   2 4 6 8       right stick
 *   menu           Guide                   C             Back
 *   left softkey   Start (most games pause there)
 */
#include "input.h"

#include <stdio.h>
#include <string.h>

typedef struct KeyMap
{
    SDL_Scancode sc;
    NgKey key;
} KeyMap;
typedef struct PadMap
{
    SDL_GamepadButton b;
    NgKey key;
    const char *name;
} PadMap;
typedef struct AxisMap
{
    SDL_GamepadAxis axis;
    int positive;
    NgKey key;
    const char *name;
} AxisMap;

static const KeyMap key_map[] = {
    { SDL_SCANCODE_W, NG_KEY_UP },
    { SDL_SCANCODE_UP, NG_KEY_UP },
    { SDL_SCANCODE_S, NG_KEY_DOWN },
    { SDL_SCANCODE_DOWN, NG_KEY_DOWN },
    { SDL_SCANCODE_A, NG_KEY_LEFT },
    { SDL_SCANCODE_LEFT, NG_KEY_LEFT },
    { SDL_SCANCODE_D, NG_KEY_RIGHT },
    { SDL_SCANCODE_RIGHT, NG_KEY_RIGHT },
    { SDL_SCANCODE_SPACE, NG_KEY_SELECT },
    { SDL_SCANCODE_RETURN, NG_KEY_SELECT },
    { SDL_SCANCODE_KP_ENTER, NG_KEY_SELECT },

    { SDL_SCANCODE_Q, NG_KEY_LSOFT },
    { SDL_SCANCODE_F1, NG_KEY_LSOFT },
    { SDL_SCANCODE_E, NG_KEY_RSOFT },
    { SDL_SCANCODE_F2, NG_KEY_RSOFT },
    { SDL_SCANCODE_F3, NG_KEY_SEND },
    { SDL_SCANCODE_F4, NG_KEY_END },
    { SDL_SCANCODE_ESCAPE, NG_KEY_END },
    { SDL_SCANCODE_TAB, NG_KEY_MENU },
    { SDL_SCANCODE_BACKSPACE, NG_KEY_CLEAR },
    { SDL_SCANCODE_LSHIFT, NG_KEY_EDIT },
    { SDL_SCANCODE_RSHIFT, NG_KEY_EDIT },
    { SDL_SCANCODE_F7, NG_KEY_RADIO },
    { SDL_SCANCODE_F8, NG_KEY_MUSIC },
    { SDL_SCANCODE_F12, NG_KEY_POWER },

    /* Numpad, flipped vertically into the phone's order. */
    { SDL_SCANCODE_KP_7, NG_KEY_1 },
    { SDL_SCANCODE_KP_8, NG_KEY_2 },
    { SDL_SCANCODE_KP_9, NG_KEY_3 },
    { SDL_SCANCODE_KP_4, NG_KEY_4 },
    { SDL_SCANCODE_KP_5, NG_KEY_5 },
    { SDL_SCANCODE_KP_6, NG_KEY_6 },
    { SDL_SCANCODE_KP_1, NG_KEY_7 },
    { SDL_SCANCODE_KP_2, NG_KEY_8 },
    { SDL_SCANCODE_KP_3, NG_KEY_9 },
    { SDL_SCANCODE_KP_0, NG_KEY_0 },
    { SDL_SCANCODE_KP_DIVIDE, NG_KEY_STAR },
    { SDL_SCANCODE_KP_MULTIPLY, NG_KEY_HASH },

    /* Number row, for keyboards without a numpad. */
    { SDL_SCANCODE_1, NG_KEY_1 },
    { SDL_SCANCODE_2, NG_KEY_2 },
    { SDL_SCANCODE_3, NG_KEY_3 },
    { SDL_SCANCODE_4, NG_KEY_4 },
    { SDL_SCANCODE_5, NG_KEY_5 },
    { SDL_SCANCODE_6, NG_KEY_6 },
    { SDL_SCANCODE_7, NG_KEY_7 },
    { SDL_SCANCODE_8, NG_KEY_8 },
    { SDL_SCANCODE_9, NG_KEY_9 },
    { SDL_SCANCODE_0, NG_KEY_0 },
};

static const PadMap pad_map[] = {
    { SDL_GAMEPAD_BUTTON_DPAD_UP, NG_KEY_UP, "D-pad" },
    { SDL_GAMEPAD_BUTTON_DPAD_DOWN, NG_KEY_DOWN, "D-pad" },
    { SDL_GAMEPAD_BUTTON_DPAD_LEFT, NG_KEY_LEFT, "D-pad" },
    { SDL_GAMEPAD_BUTTON_DPAD_RIGHT, NG_KEY_RIGHT, "D-pad" },
    { SDL_GAMEPAD_BUTTON_SOUTH, NG_KEY_5, "A / Cross" },
    { SDL_GAMEPAD_BUTTON_EAST, NG_KEY_7, "B / Circle" },
    { SDL_GAMEPAD_BUTTON_WEST, NG_KEY_SELECT, "X / Square" },
    { SDL_GAMEPAD_BUTTON_NORTH, NG_KEY_0, "Y / Triangle" },
    { SDL_GAMEPAD_BUTTON_LEFT_STICK, NG_KEY_SELECT, "left stick click" },
    { SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, NG_KEY_LSOFT, "left shoulder" },
    { SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, NG_KEY_RSOFT, "right shoulder" },
    { SDL_GAMEPAD_BUTTON_START, NG_KEY_LSOFT, "Start" },
    { SDL_GAMEPAD_BUTTON_BACK, NG_KEY_CLEAR, "Back / Select" },
    { SDL_GAMEPAD_BUTTON_GUIDE, NG_KEY_MENU, "Guide / Home" },
};

/* At most 32 entries: one bit each in NgInputPad.analog. */
static const AxisMap axis_map[] = {
    { SDL_GAMEPAD_AXIS_LEFTY, 0, NG_KEY_UP, "left stick" },
    { SDL_GAMEPAD_AXIS_LEFTY, 1, NG_KEY_DOWN, "left stick" },
    { SDL_GAMEPAD_AXIS_LEFTX, 0, NG_KEY_LEFT, "left stick" },
    { SDL_GAMEPAD_AXIS_LEFTX, 1, NG_KEY_RIGHT, "left stick" },
    { SDL_GAMEPAD_AXIS_RIGHTY, 0, NG_KEY_2, "right stick up" },
    { SDL_GAMEPAD_AXIS_RIGHTY, 1, NG_KEY_8, "right stick down" },
    { SDL_GAMEPAD_AXIS_RIGHTX, 0, NG_KEY_4, "right stick left" },
    { SDL_GAMEPAD_AXIS_RIGHTX, 1, NG_KEY_6, "right stick right" },
    { SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 1, NG_KEY_STAR, "left trigger" },
    { SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 1, NG_KEY_HASH, "right trigger" },
};

#define COUNT(a) (sizeof(a) / sizeof(a)[0])
#define AXIS_ON  16384 /* 50% */
#define AXIS_OFF 12288 /* 37.5% */

NgKey ng_input_scancode_key(SDL_Scancode sc)
{
    size_t i;
    for (i = 0; i < COUNT(key_map); i++) {
        if (key_map[i].sc == sc) {
            return key_map[i].key;
        }
    }
    return NG_KEY_COUNT;
}

NgKey ng_input_button_key(SDL_GamepadButton b)
{
    size_t i;
    for (i = 0; i < COUNT(pad_map); i++) {
        if (pad_map[i].b == b) {
            return pad_map[i].key;
        }
    }
    return NG_KEY_COUNT;
}

int ng_input_axis_on(Sint16 value, int positive, int was)
{
    int v = positive ? value : -(int)value;
    return v >= (was ? AXIS_OFF : AXIS_ON);
}

void ng_input_init(NgInput *in)
{
    memset(in, 0, sizeof *in);
}

static void open_pad(NgInput *in, SDL_JoystickID id)
{
    int i;
    for (i = 0; i < NG_INPUT_MAX_PADS; i++) {
        if (in->pads[i].pad && in->pads[i].id == id) {
            return;
        }
    }
    for (i = 0; i < NG_INPUT_MAX_PADS; i++) {
        if (!in->pads[i].pad) {
            SDL_Gamepad *p = SDL_OpenGamepad(id);
            if (!p) {
                return;
            }
            in->pads[i].pad = p;
            in->pads[i].id = id;
            in->pads[i].analog = 0;
            SDL_Log("gamepad connected: %s", SDL_GetGamepadName(p));
            return;
        }
    }
}

static void close_pad(NgInput *in, SDL_JoystickID id)
{
    int i;
    for (i = 0; i < NG_INPUT_MAX_PADS; i++) {
        if (in->pads[i].pad && in->pads[i].id == id) {
            SDL_Log("gamepad disconnected: %s", SDL_GetGamepadName(in->pads[i].pad));
            SDL_CloseGamepad(in->pads[i].pad);
            memset(&in->pads[i], 0, sizeof in->pads[i]);
        }
    }
}

void ng_input_quit(NgInput *in)
{
    int i;
    for (i = 0; i < NG_INPUT_MAX_PADS; i++) {
        if (in->pads[i].pad) {
            SDL_CloseGamepad(in->pads[i].pad);
        }
    }
    memset(in, 0, sizeof *in);
}

void ng_input_event(NgInput *in, const SDL_Event *ev)
{
    switch (ev->type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        /* Auto-repeat is the guest's business, so repeats are ignored. */
        if (!ev->key.repeat && (unsigned)ev->key.scancode < SDL_SCANCODE_COUNT) {
            in->held[ev->key.scancode] = ev->type == SDL_EVENT_KEY_DOWN;
        }
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        /* Releases happening in another window would never arrive. */
        memset(in->held, 0, sizeof in->held);
        break;
    case SDL_EVENT_GAMEPAD_ADDED:
        open_pad(in, ev->gdevice.which);
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        close_pad(in, ev->gdevice.which);
        break;
    default:
        break;
    }
}

u32 ng_input_keys(NgInput *in)
{
    u32 keys = 0;
    size_t i;
    int p;
    for (i = 0; i < COUNT(key_map); i++) {
        if (in->held[key_map[i].sc]) {
            keys |= NG_KEY_BIT(key_map[i].key);
        }
    }
    for (p = 0; p < NG_INPUT_MAX_PADS; p++) {
        NgInputPad *pad = &in->pads[p];
        if (!pad->pad) {
            continue;
        }
        for (i = 0; i < COUNT(pad_map); i++) {
            if (SDL_GetGamepadButton(pad->pad, pad_map[i].b)) {
                keys |= NG_KEY_BIT(pad_map[i].key);
            }
        }
        for (i = 0; i < COUNT(axis_map); i++) {
            u32 bit = 1u << i;
            int on = ng_input_axis_on(SDL_GetGamepadAxis(pad->pad, axis_map[i].axis),
                                      axis_map[i].positive, (pad->analog & bit) != 0);
            pad->analog = on ? pad->analog | bit : pad->analog & ~bit;
            if (on) {
                keys |= NG_KEY_BIT(axis_map[i].key);
            }
        }
    }
    return keys;
}

static void print_key_row(NgKey k)
{
    char kbd[160] = "", pad[160] = "";
    size_t i;
    for (i = 0; i < COUNT(key_map); i++) {
        if (key_map[i].key != k) {
            continue;
        }
        if (kbd[0]) {
            SDL_strlcat(kbd, ", ", sizeof kbd);
        }
        SDL_strlcat(kbd, SDL_GetScancodeName(key_map[i].sc), sizeof kbd);
    }
    for (i = 0; i < COUNT(pad_map); i++) {
        if (pad_map[i].key != k) {
            continue;
        }
        if (pad[0]) {
            SDL_strlcat(pad, ", ", sizeof pad);
        }
        SDL_strlcat(pad, pad_map[i].name, sizeof pad);
    }
    for (i = 0; i < COUNT(axis_map); i++) {
        if (axis_map[i].key != k) {
            continue;
        }
        if (pad[0]) {
            SDL_strlcat(pad, ", ", sizeof pad);
        }
        SDL_strlcat(pad, axis_map[i].name, sizeof pad);
    }
    printf("  %-14s %-34s %s\n", ng_key_name(k), kbd, pad);
}

void ng_input_print_layout(void)
{
    static const NgKey order[] = {
        NG_KEY_UP, NG_KEY_DOWN, NG_KEY_LEFT, NG_KEY_RIGHT, NG_KEY_SELECT,
        NG_KEY_LSOFT, NG_KEY_RSOFT, NG_KEY_SEND, NG_KEY_END, NG_KEY_MENU,
        NG_KEY_CLEAR, NG_KEY_EDIT, NG_KEY_POWER,
        NG_KEY_1, NG_KEY_2, NG_KEY_3, NG_KEY_4, NG_KEY_5, NG_KEY_6,
        NG_KEY_7, NG_KEY_8, NG_KEY_9, NG_KEY_STAR, NG_KEY_0, NG_KEY_HASH,
        NG_KEY_RADIO, NG_KEY_MUSIC
    };
    size_t i;
    printf("  %-14s %-34s %s\n", "N-Gage key", "keyboard", "gamepad");
    for (i = 0; i < COUNT(order); i++) {
        print_key_row(order[i]);
    }
    printf("\n  Gamepad buttons go by position, so Xbox, PlayStation and Switch pads match.\n"
           "  5 and 7 are the N-Gage's own game buttons.\n");
}

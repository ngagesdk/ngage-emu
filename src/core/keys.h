/* ngage-emu: the N-Gage's physical keys.
 *
 * The host reports which keys are held as a bit mask; asic.c wires them
 * into the keypad matrix and the rocker lines the way the phone's keys
 * are wired, so the guest's own scan reads them (ghosting included). */
#ifndef NG_KEYS_H
#define NG_KEYS_H

typedef enum NgKey
{
    NG_KEY_UP,
    NG_KEY_DOWN,
    NG_KEY_LEFT,
    NG_KEY_RIGHT,
    NG_KEY_SELECT, /* pressing the navigation rocker */
    NG_KEY_LSOFT,
    NG_KEY_RSOFT,
    NG_KEY_SEND, /* green */
    NG_KEY_END,  /* red */
    NG_KEY_MENU,
    NG_KEY_CLEAR, /* C */
    NG_KEY_EDIT,  /* pencil */
    NG_KEY_POWER,
    NG_KEY_0,
    NG_KEY_1,
    NG_KEY_2,
    NG_KEY_3,
    NG_KEY_4,
    NG_KEY_5,
    NG_KEY_6,
    NG_KEY_7,
    NG_KEY_8,
    NG_KEY_9,
    NG_KEY_STAR,
    NG_KEY_HASH,
    NG_KEY_RADIO, /* these two on the NEM-4 only */
    NG_KEY_MUSIC,
    NG_KEY_COUNT
} NgKey;

#define NG_KEY_BIT(k) (1u << (k))

/* Short name for logs and the key list, e.g. "5", "left softkey". */
const char *ng_key_name(NgKey k);

#endif

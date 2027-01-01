/* The phone as a controller for ngage-emu on a paired computer: every key goes over
 * Bluetooth as long as the page in ui.c is open. The computer connects to the RFCOMM
 * channel PAD_CHANNEL, which is only there then, so ngage-link's stays free. It gets
 * "NGP1" and the keys that are down, 32 bits with the lowest byte first, with the
 * numbers of src/core/keys.h: at each change, and every PAD_BEAT ms so that it can tell
 * when the phone is gone. src/frontend/pad.c is the other side. */
#ifndef PAD_H
#define PAD_H

#include "keys.h"
#include "link.h"

#define PAD_CHANNEL 2 /* 1 is ngage-link's */
#define PAD_BEAT    250
#define PAD_LEAVE   1000 /* both softkeys, held for so long, close the page */

static struct
{
    int wait, computer;  /* sockets, or -1 */
    unsigned int keys;   /* that are down */
    unsigned int sent;   /* when, ng_ms() */
    unsigned int leaves; /* since when both softkeys are down, or 0 */
} pad = { -1, -1, 0, 0, 0 };

/* Linux' key as ngage-emu's bit, or 0 */
static unsigned int pad_bit(int code)
{
    static const struct
    {
        unsigned short code;
        unsigned char key;
    } keys[] = { { KEY_UP, NG_KEY_UP }, { KEY_DOWN, NG_KEY_DOWN }, { KEY_LEFT, NG_KEY_LEFT }, { KEY_RIGHT, NG_KEY_RIGHT }, { NG_OK, NG_KEY_SELECT }, { NG_LSOFT, NG_KEY_LSOFT }, { NG_RSOFT, NG_KEY_RSOFT }, { KEY_SEND, NG_KEY_SEND }, { KEY_END, NG_KEY_END }, { KEY_MENU, NG_KEY_MENU }, { NG_CLEAR, NG_KEY_CLEAR }, { NG_PENCIL, NG_KEY_EDIT }, { KEY_POWER, NG_KEY_POWER }, { KEY_0, NG_KEY_0 }, { KEY_NUMERIC_STAR, NG_KEY_STAR }, { KEY_NUMERIC_POUND, NG_KEY_HASH }, { KEY_RADIO, NG_KEY_RADIO }, { KEY_MP3, NG_KEY_MUSIC } };
    unsigned int i;

    if (code >= KEY_1 && code <= KEY_9) {
        return NG_KEY_BIT(NG_KEY_1 + code - KEY_1);
    }
    for (i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        if (keys[i].code == code) {
            return NG_KEY_BIT(keys[i].key);
        }
    }
    return 0;
}

/* Waits for a computer. Only paired ones get in, over an encrypted link. 0 or -1 */
static int pad_open(void)
{
    static const unsigned char here[10] = { 31 /* AF_BLUETOOTH */, 0, 0, 0, 0, 0, 0, 0, PAD_CHANNEL }, medium[2] = { 2, 0 };

    pad.keys = pad.leaves = 0;
    pad.computer = -1;
    pad.wait = __sysret(my_syscall3(__NR_socket, 31, 1 /* SOCK_STREAM */ | O_NONBLOCK, 3 /* BTPROTO_RFCOMM */));
    if (pad.wait < 0) {
        return -1;
    }
    if (my_syscall5(__NR_setsockopt, pad.wait, 274 /* SOL_BLUETOOTH */, 4 /* BT_SECURITY */, medium, 2) < 0 ||
        my_syscall3(__NR_bind, pad.wait, here, sizeof here) < 0 || my_syscall2(__NR_listen, pad.wait, 1) < 0) {
        close(pad.wait);
        pad.wait = -1;
        return -1;
    }
    return 0;
}

static void pad_lost(void)
{
    if (pad.computer >= 0) {
        close(pad.computer);
        pad.computer = -1;
    }
}

/* PhantomLink's bridge is paired by a PIN that everybody knows: not that one */
static int pad_is_bridge(const unsigned char *address)
{
    char b[12];
    int fd = open(BRIDGE_FILE, O_RDONLY), n = fd < 0 ? 0 : (int)read(fd, b, sizeof b), i;

    if (fd >= 0) {
        close(fd);
    }
    for (i = 0; i < n; i++) { /* the highest byte is first in the file, and last here */
        int c = b[i] | 32;

        if ((c >= 'a' ? c - 'a' + 10 : c - '0') != (address[5 - i / 2] >> (i & 1 ? 0 : 4) & 15)) {
            return 0;
        }
    }
    return n == (int)sizeof b;
}

static void pad_send(void)
{
    unsigned char m[8] = { 'N', 'G', 'P', '1', (unsigned char)pad.keys, (unsigned char)(pad.keys >> 8), (unsigned char)(pad.keys >> 16), (unsigned char)(pad.keys >> 24) };

    pad.sent = ng_ms();
    if (pad.computer >= 0 && write(pad.computer, m, sizeof m) < 0 && errno != EAGAIN) {
        pad_lost();
    }
}

/* Somebody has connected: the last one counts */
static void pad_come(void)
{
    unsigned char from[10]; /* struct sockaddr_rc: family, address, channel */
    int size = sizeof from, fd = __sysret(my_syscall4(__NR_accept4, pad.wait, 0, 0, O_NONBLOCK));

    if (fd < 0) {
        return;
    }
    if (my_syscall3(__NR_getpeername, fd, from, &size) < 0 || pad_is_bridge(from + 2)) {
        close(fd);
        return;
    }
    pad_lost();
    pad.computer = fd;
    pad_send();
}

/* An event of the keys: 1 if it was a change */
static int pad_event(const NgEvent *e)
{
    unsigned int bit = e->type == EV_KEY && e->value != 2 ? pad_bit(e->code) : 0, both = NG_KEY_BIT(NG_KEY_LSOFT) | NG_KEY_BIT(NG_KEY_RSOFT);

    if (!bit) {
        return 0;
    }
    pad.keys = e->value ? pad.keys | bit : pad.keys & ~bit;
    pad.leaves = (pad.keys & both) != both ? 0 : pad.leaves ? pad.leaves
                                                            : ng_ms() | 1;
    pad_send();
    return 1;
}

static int pad_leaves(void) { return pad.leaves && (int)(ng_ms() - pad.leaves) >= PAD_LEAVE; }

static void pad_close(void)
{
    pad.keys = 0;
    pad_send();
    pad_lost();
    if (pad.wait >= 0) {
        close(pad.wait);
        pad.wait = -1;
    }
}

#endif

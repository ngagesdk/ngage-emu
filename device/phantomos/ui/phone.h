/* The telephone: PhoNet messages to and from ENOS, Nokia's cellular
 * software, through /dev/phonet. What they mean was read off Symbian's own
 * traffic (docs/LINUX.md, "Messages"). There is no such device, and so no
 * telephone, in a kernel without ENOS. */
#ifndef PHONE_H
#define PHONE_H

#include "ng.h"

#define PH_DIGITS 20

typedef enum PhCall
{
    PH_NONE,
    PH_DIALLING,
    PH_RINGING, /* at the other side */
    PH_INCOMING,
    PH_ACTIVE
} PhCall;

typedef enum PhCode /* what the SIM card asks for; ENOS's numbers */
{
    PH_NO_CODE = 0,
    PH_PIN = 2,
    PH_PUK = 3
} PhCode;

static struct
{
    int fd;           /* -1: no telephone */
    int status;       /* registration: 0 at home, 1 roaming, more: none; -1 not known */
    char network[24]; /* its name */
    int signal;       /* percent, -1 not known */
    int dbm;
    PhCode code;
    int code_answer; /* to the one sent: 1 right, -1 wrong, 0 none yet */
    PhCall call;
    int id; /* ENOS's number for the call */
    char number[PH_DIGITS + 1];
    unsigned int since; /* ng_ms when it was answered */
    unsigned char tx;
    unsigned char audio, owner;       /* the request that opened a call's sound, and what came, see ph_volume */
    unsigned char music, music_owner; /* the same for music, see music.h */
    int khz;                          /* the station that the radio has come to */
    unsigned int tuned;               /* how often it said one, or that there is none */
    unsigned int radio;               /* how often it started */
} ph = { .fd = -1, .status = -1, .signal = -1 };

#define PH_CALL    0x01 /* resources */
#define PH_SMS     0x02
#define PH_SIM     0x08
#define PH_NETWORK 0x0A
#define PH_AUDIO   0x0B
#define PH_POWER   0x15
#define PH_TONE    0x1F
#define PH_RADIO   0x3E

/* A request: the transaction number is put in at the front. */
static int ph_send(int channel, int object, int resource, const unsigned char *m, int n)
{
    unsigned char b[256] = { 0 };
    int i;

    if (n > (int)sizeof b - 10) {
        return -1;
    }
    b[0] = (unsigned char)channel;
    b[4] = (unsigned char)resource;
    b[5] = (unsigned char)(n + 3);
    b[8] = (unsigned char)object;
    b[9] = ph.tx++;
    for (i = 0; i < n; i++) {
        b[10 + i] = m[i];
    }
    return write(ph.fd, b, 10 + n) == 10 + n ? 0 : -1;
}

static int ph_call_send(const unsigned char *m, int n)
{
    return ph_send(2, 0x37, PH_CALL, m, n);
}

/* Texts have two bytes a character, the high one first. */
static void ph_text(char *to, int max, const unsigned char *s, int n)
{
    int i;

    for (i = 0; i < n && i < max - 1; i++) {
        to[i] = s[2 * i] || s[2 * i + 1] < ' ' || s[2 * i + 1] > 126 ? '?' : (char)s[2 * i + 1];
    }
    to[i] = 0;
}

static void ph_open(void)
{
    static const unsigned char on[] = { 0x01, 0x01, 0x00 };
    static const unsigned char channels[] = { 10, 2, 7 };
    int i;

    ph.fd = open("/dev/phonet", O_RDWR | O_NONBLOCK);
    if (ph.fd < 0) {
        return;
    }
    for (i = 0; i < (int)sizeof channels; i++) {
        write(ph.fd, &channels[i], 1);
    }
    ph_send(10, 0x53, PH_POWER, on, sizeof on);
}

static int ph_dial(const char *number)
{
    static const unsigned char end[] = { 0x05, 0x01, 0x01, 0x05, 0x80, 0x00, 0x00, 0x00, 0x01 }; /* as Symbian */
    unsigned char m[2 + 2 * PH_DIGITS + sizeof end] = { 0x01 };
    int n = (int)strlen(number), i;

    if (!n || n > PH_DIGITS || ph.call != PH_NONE) {
        return -1;
    }
    m[1] = (unsigned char)n;
    for (i = 0; i < n; i++) {
        m[3 + 2 * i] = (unsigned char)number[i];
    }
    memcpy(m + 2 + 2 * n, end, sizeof end);
    if (ph_call_send(m, 2 + 2 * n + (int)sizeof end)) {
        return -1;
    }
    strlcpy(ph.number, number, sizeof ph.number);
    ph.call = PH_DIALLING;
    ph.id = 1;
    return 0;
}

/* The PIN, or the PUK and a new PIN; digits, 8 at most [HYP: where the new
 * PIN goes; the emulator's card takes it so]. */
static int ph_code(PhCode what, const char *code, const char *pin)
{
    unsigned char m[2 + 2 * 11] = { 0x07 };

    m[1] = (unsigned char)what;
    strlcpy((char *)m + 2, code, 9);
    strlcpy((char *)m + 13, pin, 9);
    ph.code_answer = 0;
    return ph_send(2, 0x37, PH_SIM, m, sizeof m);
}

#define PH_LOUDEST 9

/* ENOS's audio server takes a wish for each setting from everybody who has opened
 * it, and the most important one counts: 0x14 has the owner, the setting (1 the
 * volume, 6 the way out) and the value in the 13th byte, 0x19 takes it back, 0x11
 * asks what counts. ph.owner is the number that it gave us for the call, 0: none. */
static void ph_volume(int volume)
{
    unsigned char m[] = { 0x14, (unsigned char)ph.owner, 0x01, 0xFF, 0xFF, 0xFF, 0x01, 0x03, 0x08, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF };
    static const unsigned char end[] = { 0x11, 0x01, 0x00 };

    if (!ph.owner) {
        return;
    }
    m[12] = (unsigned char)volume;
    ph_send(2, 0x37, PH_AUDIO, m, sizeof m);
    ph_send(2, 0x37, PH_AUDIO, end, sizeof end);
}

/* In the first call, once the two are connected. ph.owner comes with the answer and
 * is good for all calls after it, too: Symbian asks once. */
static void ph_voice(void)
{
    static const unsigned char m[] = { 0x00, 0x01, 0x00 };

    ph.audio = ph.tx;
    ph_send(2, 0x37, PH_AUDIO, m, sizeof m);
}

/* The other side's voice from the loudspeaker, or the earpiece again. Byte by byte
 * as Symbian does it during a call, and then it sets the volume. */
static void ph_loud(int on, int volume)
{
    const unsigned char loud[] = { 0x14, (unsigned char)ph.owner, 0x06, 0xFF, 0xFF, 0xFF, 0x01, 0x03, 0x08, 0x01, 0x00, 0x00, 0x0D, 0xFF, 0xFF };
    const unsigned char ear[] = { 0x19, (unsigned char)ph.owner, 0x06, 0x01, 0x00, 0x00, 0x00 }, change[] = { 0x11, 0x06, 0x01 };

    ph_send(2, 0x37, PH_AUDIO, on ? loud : ear, on ? (int)sizeof loud : (int)sizeof ear);
    ph_send(2, 0x37, PH_AUDIO, change, sizeof change);
    if (!on) {
        ph_send(2, 0x37, PH_AUDIO, ear, sizeof ear);
    }
    ph_volume(volume);
}

static void ph_answer(void)
{
    static const unsigned char m[] = { 0x06, 0x00, 0x00 };

    ph_call_send(m, sizeof m);
}

/* Ends or rejects it. */
static void ph_hang_up(void)
{
    unsigned char m[] = { 0x08, 0x00, 0x85 };

    m[1] = (unsigned char)ph.id;
    ph_call_send(m, sizeof m);
}

/* The sound of ringing at the other side, on or off: 425 Hz, one second of
 * every five, from ENOS's tone server. The message is Symbian's. */
static void ph_ringing(int on)
{
    static const unsigned char start[] = { 0x01, 0x7F, 0xFD, 0x0D, 0xFF, 0x50, 0xF0, 0x03, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0x01, 0x02, 0xFF, 0x00, 0x18, 0x00, 0x11, 0x00, 0x11, 0x06, 0x05, 0xFF, 0x4E, 0x64, 0x40, 0x64, 0x40, 0x64, 0x40, 0x64, 0x40, 0x64, 0x06, 0x0B };
    static const unsigned char stop[] = { 0x04, 0x00, 0x00, 0x00 };
    static int is;

    if (on != is) {
        ph_send(5, 0x4E, PH_TONE, on ? start : stop, on ? (int)sizeof start : (int)sizeof stop);
        is = on;
    }
}

static void ph_sim(const unsigned char *m)
{
    if (m[1] == 0x08) { /* the code was right */
        ph.code = PH_NO_CODE;
        ph.code_answer = 1;
    } else if (m[1] == 0x09) {
        ph.code = m[2] == 0x08 ? PH_PUK : ph.code; /* the last try for the PIN */
        ph.code_answer = -1;
    } else if (m[1] == 0x10 && m[2] == 0x01 && (m[3] == PH_PIN || m[3] == PH_PUK)) {
        ph.code = (PhCode)m[3];
    }
}

static void ph_network(const unsigned char *m, int n)
{
    if (m[1] == 0x02 && n >= 10 && !m[4] && m[5] >= 6) { /* registration, its first block */
        int len = m[9];

        ph.status = m[6];
        ph.network[0] = 0;
        if (10 + 2 * len <= n) {
            ph_text(ph.network, sizeof ph.network, m + 10, len);
        }
    } else if (m[1] == 0x1E && n >= 4) {
        ph.signal = m[2];
        ph.dbm = -m[3];
    }
}

static void ph_event(const unsigned char *m, int n)
{
    switch (m[1]) {
    case 0x05: /* a call for the phone */
        if (n >= 5) {
            ph.call = PH_INCOMING;
            ph.id = m[2];
            ph_text(ph.number, sizeof ph.number, m + 5, 2 * m[4] <= n - 5 ? m[4] : 0);
        }
        break;
    case 0x53: /* dialled */
        ph.id = m[2];
        break;
    case 0x02:
        if (ph.call == PH_DIALLING) {
            ph.call = PH_RINGING;
        }
        break;
    case 0x07: /* answered here; 03 follows */
    case 0x03: /* the two are connected */
        if (ph.call != PH_ACTIVE) {
            ph.call = PH_ACTIVE;
            ph.since = ng_ms();
        }
        break;
    case 0x04: /* over: by the other side or the network, or by us */
    case 0x09:
    case 0x0A:
    case 0x54:
        ph.call = PH_NONE;
        break;
    default:
        break;
    }
    ph_ringing(ph.call == PH_RINGING);
}

#include "sms.h"

/* Takes what has arrived; returns whether something changed. */
static int ph_read(void)
{
    static unsigned char b[1100];
    int n, changed = 0;

    while ((n = read(ph.fd, b, sizeof b)) > 0) {
        /* The channel, then six bytes of header, two objects, the message */
        if (n >= 13 && b[0] == 7) {
            sms_read(b[4], b + 9, n - 9);
            changed = 1;
        }
        if (n >= 12 && b[0] == 24 && b[4] == PH_AUDIO && b[9] == ph.music && b[10] == 0x01) {
            ph.music_owner = b[11];
            changed = 1;
        }
        if (n >= 12 && b[0] == 24 && b[4] == PH_RADIO && (b[10] == 0x09 || (b[10] == 0x16 && b[11] == 0x08))) {
            if (b[10] == 0x09 && n >= 25) {
                ph.khz = b[22] << 16 | b[23] << 8 | b[24];
            }
            ph.tuned++;
            changed = 1;
        }
        if (n >= 12 && b[0] == 24 && b[4] == PH_RADIO && b[10] == 0x15 && !b[11]) {
            ph.radio++;
            changed = 1;
        }
        if (n < 13 || b[0] != 2) {
            continue;
        }
        if (b[4] == PH_NETWORK) {
            ph_network(b + 9, n - 9);
            if (ph.status == 0 || ph.status == 1) {
                sms_ask_centre();
            }
            changed = 1;
        } else if (b[4] == PH_SIM) {
            ph_sim(b + 9);
            changed = 1;
        } else if (b[4] == PH_AUDIO && b[9] == ph.audio && b[10] == 0x01) {
            ph.owner = b[11];
            changed = 1;
        } else if (b[4] == PH_CALL) {
            ph_event(b + 9, n - 9);
            changed = 1;
        }
    }
    return changed;
}

#endif

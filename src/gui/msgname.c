/* ngage-emu-gui: messages in words. cell.c and asic.c ("DSP stand-in") say
 * where each of these is known from. The names of the network's messages
 * are those of 3GPP TS 44.018, 24.008 and 44.006. */
#include "msgname.h"

#include <SDL3/SDL.h>

#define HEAD 10 /* frame header, objects, transaction and message id */

typedef struct Name
{
    u8 id, sub; /* protocol discriminator and type for the network's */
    const char *text;
} Name;

static const char *find(const Name *t, size_t n, int id, int sub)
{
    size_t i;
    for (i = 0; i < n; i++) {
        if (t[i].id == id && t[i].sub == sub) {
            return t[i].text;
        }
    }
    return NULL;
}

/* A message of the network's layer 3. */
static void layer3(const u8 *m, int n, char *out, size_t cap)
{
    static const Name names[] = {
        { 6, 0x19, "system information 1" },
        { 6, 0x1A, "system information 2" },
        { 6, 0x1B, "system information 3" },
        { 6, 0x1C, "system information 4" },
        { 6, 0x00, "system information 13" },
        { 6, 0x21, "paging request 1" },
        { 6, 0x22, "paging request 2" },
        { 6, 0x24, "paging request 3" },
        { 6, 0x27, "paging response" },
        { 6, 0x3F, "immediate assignment" },
        { 6, 0x3A, "immediate assignment reject" },
        { 6, 0x0D, "channel release" },
        { 6, 0x16, "classmark change" },
        { 5, 0x08, "location updating request" },
        { 5, 0x02, "location updating accept" },
        { 5, 0x04, "location updating reject" },
        { 5, 0x01, "IMSI detach" },
        { 5, 0x12, "authentication request" },
        { 5, 0x14, "authentication response" },
        { 5, 0x18, "identity request" },
        { 5, 0x19, "identity response" },
        { 5, 0x1B, "TMSI reallocation complete" },
        { 5, 0x24, "CM service request" },
        { 3, 0x05, "call setup" },
        { 3, 0x08, "call confirmed" },
        { 3, 0x01, "call alerting" },
        { 3, 0x07, "call connect" },
        { 3, 0x25, "call disconnect" },
        { 3, 0x2D, "call release" },
    };
    const char *s = NULL;
    if (n >= 2) {
        /* Bit 6 of the type is a sequence number, but not in RR's. */
        s = find(names, SDL_arraysize(names), m[0] & 15, (m[0] & 15) == 6 ? m[1] : m[1] & 0x3F);
    }
    if (s) {
        SDL_strlcpy(out, s, cap);
    } else if (n >= 2) {
        SDL_snprintf(out, cap, "protocol %d, type %02X", m[0] & 15, m[1]);
    } else {
        SDL_strlcpy(out, "empty", cap);
    }
}

/* A LAPDm frame of 23 bytes: address, control, length, information. */
static void lapdm(const u8 *f, char *out, size_t cap)
{
    static const Name names[] = { { 0x2F, 0, "link set-up (SABM)" }, { 0x43, 0, "link end (DISC)" }, { 0x63, 0, "acknowledged (UA)" }, { 0x0F, 0, "no link (DM)" }, { 0x03, 0, "" } };
    const int ctrl = f[1], len = f[2] >> 2;
    const char *s = (ctrl & 3) == 3 ? find(names, SDL_arraysize(names), ctrl & 0xEF, 0) : (ctrl & 3) == 1 ? "acknowledged (RR)"
                                                                                                          : "";
    char inner[64] = "";
    if (len) {
        layer3(f + 3, SDL_min(len, 20), inner, sizeof inner);
    }
    if (!s) {
        SDL_snprintf(out, cap, "frame, control %02X", (unsigned)ctrl);
    } else if (!len && !*s) {
        SDL_strlcpy(out, "nothing to send", cap);
    } else {
        SDL_snprintf(out, cap, "%s%s%s", s, *s && len ? ", " : "", inner);
    }
}

/* What the DSP received: message 0x80. */
static void block(const u8 *p, int n, char *out, size_t cap)
{
    char inner[96] = "";
    const char *kind = "Block";
    if (p[0] == 0x40) {
        SDL_snprintf(out, cap, n >= 8 && !(p[2] & 1) ? "Synchronised to carrier %d" : "No synchronisation to carrier %d", n >= 8 ? p[6] << 8 | p[7] : 0);
        return;
    }
    if (p[0] > 0x90 && p[0] <= 0x94) {
        SDL_snprintf(out, cap, "Packet data block, CS-%d%s", p[0] - 0x90, n > 2 && (p[2] & 1) ? ", not decoded" : "");
        return;
    }
    if (n >= 33) {
        if (p[0] == 0x80) {
            kind = "From the network";
            lapdm(p + 10, inner, sizeof inner);
        } else {
            kind = p[0] == 0x50 ? "Broadcast" : p[0] == 0x60 ? "Paging channel"
                                                             : kind;
            layer3(p + 11, 22, inner, sizeof inner);
        }
    }
    SDL_snprintf(out, cap, "%s: %s%s", kind, inner, n > 2 && (p[2] & 1) ? ", not decoded" : "");
}

static void layer1_to_phone(int obj, int id, const u8 *p, int n, char *out, size_t cap)
{
    if (id == 0x80 && n >= 1) {
        block(p, n, out, cap);
    } else if (id == 0x81) {
        SDL_strlcpy(out, "Asks for a packet data block", cap);
    } else if (id == 0x82 && obj == 0x25) {
        SDL_strlcpy(out, "Packet data starts", cap);
    } else if (id == 0x82) {
        SDL_strlcpy(out, "Quality of the channel", cap);
    } else if (id == 0x84 && n >= 1) {
        SDL_snprintf(out, cap, "Access burst sent, value %02X", p[0]);
    } else if (id == 0x86) {
        SDL_strlcpy(out, "Asks for a block to send", cap);
    } else if (id == 0x89) {
        SDL_strlcpy(out, "Cell set-up done", cap);
    } else if (id == 0x8B && n >= 6) {
        int i;
        for (i = 0; 2 + 4 * i + 4 <= n && (s8)p[2 + 4 * i + 3] >= -104; i++) {
        }
        SDL_snprintf(out, cap, "Band scan done, carriers found: %d", i);
    } else if (id == 0xA0 && n >= 4) {
        SDL_snprintf(out, cap, "Signal level %d dBm", (int)(s8)p[3]);
    }
}

static void layer1_from_phone(int id, const u8 *p, int n, char *out, size_t cap)
{
    if (id == 0x56 && n >= 4) {
        SDL_snprintf(out, cap, "Synchronise to carrier %d", p[2] << 8 | p[3]);
    } else if (id == 0x02 && n >= 9) {
        SDL_snprintf(out, cap, "Cell set-up: %s", p[8] == 0x50 ? "broadcast channel" : p[8] == 0x60 ? "paging channel"
                                                                                   : p[8] == 0x80   ? "signalling channel"
                                                                                   : p[8] == 0x91   ? "packet data channel"
                                                                                                    : "other channel");
    } else if (id == 0x57 && n >= 1) {
        SDL_snprintf(out, cap, "Scan the bands%s%s%s", p[0] & 1 ? " 900" : "", p[0] & 2 ? " 1800" : "", p[0] & 4 ? " 1900" : "");
    } else if (id == 0x1F && n >= 3) {
        char ta[24] = "", power[24] = "";
        if (p[1] & 1) {
            SDL_snprintf(ta, sizeof ta, ", timing advance %d", p[0]);
        }
        if (p[1] & 4) {
            SDL_snprintf(power, sizeof power, ", power level %d", p[2]);
        }
        SDL_snprintf(out, cap, "Transmitter set-up%s%s", ta, power);
    } else if (id == 0x0C && n >= 3) {
        SDL_snprintf(out, cap, "Send an access burst, value %02X%s", p[2], p[1] ? ", again" : "");
    } else if (id == 0x1B && n >= 27) {
        char inner[96];
        if (p[1] == 0x80) {
            lapdm(p + 4, inner, sizeof inner);
            SDL_snprintf(out, cap, "To the network: %s", inner);
        } else {
            SDL_strlcpy(out, "Answer to a poll", cap);
        }
    } else if (id == 0x24) {
        SDL_strlcpy(out, "Asks for the channel's quality", cap);
    }
}

static void sound(int id, const u8 *p, int n, char *out, size_t cap)
{
    static const Name names[] = {
        { 0x20, 0, "Sound: open" },
        { 0x23, 0, "Sound: start" },
        { 0x26, 0, "Sound: asks for samples" },
        { 0x27, 0, "Sound: samples are there" },
        { 0x28, 0, "Sound: stop" },
        { 0x2A, 0, "Sound: close" },
        { 0x21, 0, "Sound: opened" },
        { 0x24, 0, "Sound: started" },
        { 0x29, 0, "Sound: stopped" },
        { 0x2B, 0, "Sound: closed" },
    };
    const char *s = find(names, SDL_arraysize(names), id, 0);
    (void)p;
    (void)n;
    if (s) {
        SDL_strlcpy(out, s, cap);
    }
}

void gui_msg_name(const u8 *b, int n, int from_phone, char *out, size_t cap)
{
    const int res = n > 3 ? b[3] : -1;
    SDL_strlcpy(out, "(not known)", cap);
    if (res == 0xD0 && n >= 7) {
        if (b[6] == 0x04 || b[6] == 0x05) {
            SDL_strlcpy(out, b[6] == 0x04 ? "Registers with the phone" : "Registration accepted", cap);
        }
        return;
    }
    if (n < HEAD) {
        return;
    }
    if (res == 0xF0) {
        if (from_phone) {
            layer1_from_phone(b[9], b + HEAD, n - HEAD, out, cap);
        } else {
            layer1_to_phone(b[6], b[9], b + HEAD, n - HEAD, out, cap);
        }
    } else if (res == 0xFD && b[9] == 0x01 && n >= HEAD + 2) {
        SDL_snprintf(out, cap, "Packet data block to send, CS-%d", b[11] - 0x90);
    } else if (res == 0xDA) {
        SDL_strlcpy(out, from_phone ? "Are you there?" : "Still there", cap);
    } else if (res == 0xE8) {
        sound(b[9], b + HEAD, n - HEAD, out, cap);
    } else if (res == 0xF3 && b[7] == 0x29 && b[9] == 0 && n >= 18) {
        const int f1 = b[14] << 8 | b[15], f2 = b[16] << 8 | b[17]; /* quarter hertz */
        if (!(b[11] & 1)) {
            SDL_strlcpy(out, "Tone off", cap);
        } else if (f2) {
            SDL_snprintf(out, cap, "Tone on, %d + %d Hz", f1 / 4, f2 / 4);
        } else {
            SDL_snprintf(out, cap, "Tone on, %d Hz", f1 / 4);
        }
    } else if (res == 0xF3 && b[7] == 0x29 && b[9] == 1 && n >= 14) {
        SDL_snprintf(out, cap, "Volume %d, %d", b[12], b[13]);
    }
}

int gui_msg_routine(const u8 *b, int n, int from_phone)
{
    static const u8 nobody[] = { 0x15, 0x06, 0x21, 0x00, 0x01, 0xF0 }; /* paging request 1, no identity */
    if (from_phone || n < HEAD + 1 || b[3] != 0xF0) {
        return 0;
    }
    if (b[9] == 0xA0) {
        return 1;
    }
    if (b[9] != 0x80 || n < HEAD + 33 || (b[12] & 1)) {
        return 0;
    }
    return b[10] == 0x50 || (b[10] == 0x60 && !SDL_memcmp(b + HEAD + 10, nobody, sizeof nobody));
}

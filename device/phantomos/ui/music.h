/* Music from the memory card on the N-Gage's second DSP (adsp.c), which reads the card, decodes
 * and plays by itself: a process of its own tells it what, so that it goes on behind other pages.
 * The messages are those of Symbian's Music player, see docs/LINUX.md.
 *
 * The DSP and Linux cannot have the card at the same time. When something else wants it the
 * music makes a pause, and goes on a moment later.
 *
 * The FM radio is here, too: ENOS has the receiver, and its sound goes through the DSP's codec. */
#ifndef MUSIC_H
#define MUSIC_H

#include "mp3.h"
#include "phone.h"

#define MUSIC_DEVICE  "/dev/adsp"
#define MUSIC_CARD    0x4101 /* ioctls */
#define MUSIC_CODEC   0x4102
#define MUSIC_MOST    500
#define MUSIC_PATH    120 /* characters */
#define MUSIC_LOUDEST 10

typedef enum MusicState
{
    MUSIC_STOPPED,
    MUSIC_STARTS,
    MUSIC_PLAYS,
    MUSIC_WAITS, /* somebody wants the card */
    MUSIC_PAUSED,
    MUSIC_RADIO
} MusicState;

/* What the two processes share */
typedef struct Music
{
    volatile int state, track, seconds, length;
    volatile int volume, headset;
    volatile int wrong;           /* the last one could not be played */
    volatile int owner;           /* our number at ENOS's audio server */
    volatile int khz;             /* the radio's station */
    volatile unsigned int starts; /* of the radio's receiver, as ENOS says */
    int n;
    unsigned int at[MUSIC_MOST]; /* in names: paths on the card, UTF-8 */
    char names[48 * 1024];
} Music;

static Music *music;
static int music_process, music_pipe = -1;

/* What the pipe brings: the letter and a number */
typedef struct MusicWish
{
    int what, n; /* 'p' plays track n, ' ' pauses or goes on, 'h' holds (n) or goes on, 'v' volume or way out, 's' stops,
                  * 'r' the radio on or to another station (n kHz), 'u' and 'd' search up and down */
} MusicWish;

/* --- frames --- */

static struct
{
    int fd, n;
    unsigned char in[256];
    unsigned int seq, trans;
    int ready, ended, refused;
    unsigned char answer[64];
    int want, size; /* of the answer: its message and how long it was */
    int acked;      /* the number of ours that came back; -1: none */
} dsp;

static void dsp_frame(int resource, const unsigned char *m, int n)
{
    unsigned char b[2 + 6 + 2 * MUSIC_PATH + 24] = { 0x55, 0x55, 0x20, 0x78, 0x00 }, *f = b + 2;
    int i, k = 6 + n;

    f[3] = (unsigned char)resource;
    f[4] = (unsigned char)(n >> 8);
    f[5] = (unsigned char)n;
    memcpy(f + 6, m, (size_t)n);
    if (k & 1) {
        f[k++] = 0;
    }
    f[k] = f[k + 1] = 0;
    for (i = 0; i < k; i++) {
        f[k + (i & 1)] ^= f[i];
    }
    write(dsp.fd, b, (size_t)k + 4);
}

static void dsp_take(const unsigned char *f, int n)
{
    const unsigned char *m = f + 6;

    if (f[3] == 0x7F) {
        dsp.acked = m[1] & 7;
        return;
    }
    if (n >= 2) { /* its last byte is the number */
        unsigned char ack[2] = { f[3], m[n - 1] & 7 };

        dsp_frame(0x7F, ack, 2);
    }
    if (f[3] == 0xD0) {
        dsp.ready |= m[0] == 0x04;
    } else if (f[3] == 0x82 && n >= 8) {
        if (m[3] == 0xE2 && m[6] == 0x80) { /* the song is over */
            dsp.ended = 1;
        } else if (dsp.want && m[2] == (dsp.trans & 0xFF) && m[3] == dsp.want) {
            dsp.size = n - 2 < (int)sizeof dsp.answer ? n - 2 : (int)sizeof dsp.answer;
            memcpy(dsp.answer, m, (size_t)dsp.size);
            dsp.want = 0;
        }
    }
}

/* Reads what is there, for ms at most; 1 if Linux wants the card */
static int dsp_read(int ms)
{
    struct pollfd p = { dsp.fd, POLLIN | POLLPRI, 0 };
    int n, k;

    if (poll(&p, 1, ms) <= 0) {
        return 0;
    }
    if (p.revents & POLLIN) {
        n = (int)read(dsp.fd, dsp.in + dsp.n, sizeof dsp.in - (size_t)dsp.n);
        dsp.n += n > 0 ? n : 0;
    }
    for (;;) { /* a stray byte follows each of its frames */
        for (k = 0; k < dsp.n && !(dsp.in[k] == 0x20 && (k + 1 >= dsp.n || !dsp.in[k + 1]) && (k + 2 >= dsp.n || dsp.in[k + 2] == 0x78)); k++) {
        }
        memmove(dsp.in, dsp.in + k, (size_t)(dsp.n -= k));
        if (dsp.n < 6) {
            break;
        }
        n = dsp.in[4] << 8 | dsp.in[5];
        k = 6 + n + (n & 1) + 2;
        if (k <= (int)sizeof dsp.in && dsp.n < k) {
            break;
        }
        if (k <= (int)sizeof dsp.in) {
            unsigned char x[2] = { 0, 0 };
            int i;

            for (i = 0; i < k; i++) {
                x[i & 1] ^= dsp.in[i];
            }
            if (!x[0] && !x[1]) {
                dsp_take(dsp.in, n);
                memmove(dsp.in, dsp.in + k, (size_t)(dsp.n -= k));
                continue;
            }
        }
        memmove(dsp.in, dsp.in + 1, (size_t)--dsp.n); /* not one after all */
    }
    return p.revents & POLLPRI ? 1 : 0;
}

/* Sends m, which has room for two more bytes, until the DSP has it */
static int dsp_send(int resource, unsigned char *m, int n)
{
    int tries, number = (int)(dsp.seq++ & 7);
    unsigned int since;

    m[n] = 1; /* fragments */
    m[n + 1] = (unsigned char)(0x40 | number);
    for (tries = 0; tries < 4; tries++) {
        dsp.acked = -1;
        dsp_frame(resource, m, n + 2);
        for (since = ng_ms(); ng_ms() - since < 300;) {
            dsp_read(50);
            if (dsp.acked == number) {
                return 0;
            }
        }
    }
    return -1;
}

/* A request and its answer, whose message is 0x60 higher; 0xE0 has none. -1: nothing came */
static int dsp_ask(int what, const unsigned char *m, int n)
{
    unsigned char b[2 * MUSIC_PATH + 16] = { 0, 0 };
    unsigned int since;

    dsp.trans = dsp.trans % 0x3F + 1;
    b[2] = (unsigned char)dsp.trans;
    b[3] = (unsigned char)what;
    memcpy(b + 4, m, (size_t)n);
    dsp.size = 0;
    dsp.want = what == 0xE0 ? 0 : what + 0x60;
    if (dsp_send(0x82, b, 4 + n)) {
        return -1;
    }
    for (since = ng_ms(); dsp.want && ng_ms() - since < 3000;) {
        dsp_read(50);
    }
    return dsp.want ? -1 : 0;
}

#define DSP_ASK(what, ...) dsp_ask(what, (const unsigned char[]){ __VA_ARGS__ }, (int)sizeof((const unsigned char[]){ __VA_ARGS__ }))

static unsigned int dsp_number(int at)
{
    const unsigned char *a = dsp.answer + at;

    return dsp.size >= at + 4 ? (unsigned int)a[0] << 24 | (unsigned int)a[1] << 16 | (unsigned int)a[2] << 8 | a[3] : 0;
}

/* --- the process --- */

static struct
{
    unsigned int file; /* as the DSP calls it */
    unsigned int from; /* the byte it goes on from */
    int lent, sounds;
    int radio; /* it is this, not a song */
} song;

/* Nokia's ten steps of the radio, for a headset and for the loudspeaker */
static const unsigned char radio_ear[] = { 0, 0x55, 0x5E, 0x65, 0x6B, 0x71, 0x76, 0x79, 0x7B, 0x7D, 0x7D };
static const unsigned char radio_loud[] = { 0, 0, 2, 4, 6, 8, 10, 12, 13, 14, 15 };

/* ENOS has the loudspeaker. What Symbian wishes there for its Music player: 6 the way out,
 * 1 the volume and two more; and afterwards it takes all back. */
static void music_speaker(int on)
{
    static const unsigned char wishes[3][2] = { { 6, 0x14 }, { 1, 0x0E }, { 0, 2 } };
    const unsigned char owner = (unsigned char)music->owner;
    unsigned char use[] = { 0x24, owner, 0 };
    unsigned char m[10 + 48] = { 0x14, owner, 0, 0xFF, 0xFF, 0xFF, 1, 3, 8, 1, 0, 0, 0, 0xFF, 0xFF };
    static const unsigned char tones[] = { 0, 2, 3, 6, 7, 8 }, back[] = { 5, 0, 6, 7, 1 };
    int i;

    if (!owner || (on == song.sounds && !(on && song.radio))) { /* the radio's volume is here */
        return;
    }
    song.sounds = on;
    use[2] = (unsigned char)on;
    if (!on) {
        for (i = 0; i < (int)sizeof back; i++) {
            const unsigned char end[] = { 0x19, owner, back[i], 0x0D, 0, 0, 0 };

            ph_send(24, 0x3E, PH_AUDIO, end, sizeof end);
        }
        ph_send(24, 0x3E, PH_AUDIO, use, sizeof use);
        return;
    }
    ph_send(24, 0x3E, PH_AUDIO, use, sizeof use);
    for (i = 0; i < 3; i++) {
        m[2] = wishes[i][0];
        m[12] = i == 1 && song.radio ? radio_loud[music->volume] : wishes[i][1];
        ph_send(24, 0x3E, PH_AUDIO, m, 15);
    }
    m[2] = 5;
    m[6] = sizeof tones;
    for (i = 0; i < (int)sizeof tones; i++) {
        const unsigned char one[] = { 3, 8, tones[i], 0, 0, 1, 0xFF, 0xFF };

        memcpy(m + 7 + 8 * i, one, sizeof one);
    }
    ph_send(24, 0x3E, PH_AUDIO, m, 7 + 8 * (int)sizeof tones);
}

static void dsp_volume(void)
{
    int v = music->volume, less = !v ? 0x37 : (music->headset ? 0x23 : 0x1B) - 2 * v;

    if (song.radio) {
        DSP_ASK(0x17, 0, 3, 0, 3, 0, !v ? 0 : music->headset ? radio_ear[v]
                                                             : 1);
        return;
    }
    DSP_ASK(0x18, 0, 3, 0, 3, 0, (unsigned char)less, 0, 0x14);
    DSP_ASK(0x17, 0, 3, 0, 3, 0, !v ? 0 : music->headset ? 0x7B
                                                         : 1);
}

/* A pause: the DSP says at which byte */
static void song_stands(void)
{
    if (!DSP_ASK(0x10, 0, 1, 0, 2, (unsigned char)(song.file >> 8), (unsigned char)song.file, 0, 0, 0, 0, 0, 0) && dsp.size >= 16) {
        song.from = dsp_number(12);
    }
}

/* The card goes back to Linux. With still the DSP stops first and says where it was. */
static void song_leaves(int still)
{
    if (still && song.lent) {
        song_stands();
    }
    DSP_ASK(0x17, 0, 3, 0, 3, 0, 0);
    DSP_ASK(0x4B, 0, 3, 0, 0);
    music_speaker(0);
    if (song.lent) {
        ioctl(dsp.fd, MUSIC_CARD, 0);
    }
    song.lent = 0;
}

static void dsp_end(void)
{
    if (dsp.fd < 0) {
        return;
    }
    if (song.lent) {
        song_leaves(0);
    }
    DSP_ASK(0x4B, 0, 3, 0, 1); /* as Symbian before it switches the DSP off */
    close(dsp.fd);
    dsp.fd = -1;
}

static int dsp_begin(void)
{
    unsigned char hello[3] = { 5 };
    unsigned int since;

    if (dsp.fd >= 0) {
        return 0;
    }
    memset(&dsp, 0, sizeof dsp);
    dsp.fd = open(MUSIC_DEVICE, O_RDWR | O_NONBLOCK);
    if (dsp.fd < 0) {
        return -1;
    }
    for (since = ng_ms(); !dsp.ready && ng_ms() - since < 3000;) {
        dsp_read(50);
    }
    if (!dsp.ready || dsp_send(0xD0, hello, 1) || DSP_ASK(0x1C, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)) {
        close(dsp.fd);
        dsp.fd = -1;
        return -1;
    }
    return 0;
}

/* The path as the DSP wants it: from the root, backslashes, two bytes a character */
static int dsp_open(const char *path)
{
    unsigned char m[6 + 2 * MUSIC_PATH + 4] = { 0, 4, 0, 0x0F };
    const unsigned char *p = (const unsigned char *)path;
    int n = 0;

    for (; *p && n < MUSIC_PATH; n++) {
        unsigned int c = *p++;

        if (c >= 0xE0 && p[0] && p[1]) {
            c = (c & 15) << 12 | (p[0] & 63u) << 6 | (p[1] & 63u);
            p += 2;
        } else if (c >= 0xC0 && p[0]) {
            c = (c & 31) << 6 | (*p++ & 63u);
        }
        c = c == '/' ? '\\' : c;
        m[6 + 2 * n] = (unsigned char)(c >> 8);
        m[7 + 2 * n] = (unsigned char)c;
    }
    m[5] = (unsigned char)(n + 1); /* with the 0 */
    if (dsp_ask(0x1F, m, 6 + 2 * (n + 1)) || dsp.size < 12 || dsp.answer[8] || dsp.answer[9]) {
        return -1;
    }
    song.file = (unsigned int)dsp.answer[10] << 8 | dsp.answer[11];
    return 0;
}

/* From song.from; -1 without the DSP, -2 if it cannot read the card, 1 if only this one cannot
 * be played */
static int song_get(void *from, unsigned int at, unsigned char *b, int n)
{
    int fd = *(int *)from;

    n = lseek(fd, (off_t)at, SEEK_SET) < 0 ? 0 : (int)read(fd, b, (size_t)n);
    return n < 0 ? 0 : n;
}

/* All of it, in seconds, as long as Linux has the card; 0 if that is unknown: the DSP guesses */
static int song_length(void)
{
    char path[MUSIC_PATH + 8] = "/card";
    struct stat st;
    int fd, n = 0;

    strlcpy(path + 5, music->names + music->at[music->track], sizeof path - 5);
    fd = open(path, O_RDONLY);
    if (fd >= 0) {
        n = fstat(fd, &st) ? 0 : mp3_seconds(song_get, &fd, (unsigned int)st.st_size);
        close(fd);
    }
    return n;
}

static int song_plays(void)
{
    const unsigned char *f = dsp.answer;
    unsigned char play[12] = { 0, 1, 0, 1 };

    if (dsp_begin()) {
        return -1;
    }
    if (!music->length && !song.lent) {
        music->length = song_length();
    }
    syscall(__NR_sync); /* the DSP sees only what is on the card */
    ioctl(dsp.fd, MUSIC_CODEC, 1);
    DSP_ASK(0x17, 0, 3, 0, 3, 0, 0);
    if (ioctl(dsp.fd, MUSIC_CARD, 1)) {
        return -1;
    }
    song.lent = 1;
    if (DSP_ASK(0x4D, 0, 0x0B, 0, 0) || DSP_ASK(0x1F, 0, 4, 0, 0) || f[8] || f[9]) {
        int silent = dsp.want;

        song_leaves(0);
        return silent ? -1 : -2;
    }
    if (dsp_open(music->names + music->at[music->track])) {
        return 1;
    }
    DSP_ASK(0xE0, 0, 3, 0, 2, 0, 1);
    DSP_ASK(0xE0, 0, 3, 0, 1, 0, 0x40);
    DSP_ASK(0x4B, 0, 3, 0, 2);
    if (!music->headset) {
        music_speaker(1);
    }
    dsp_volume();
    DSP_ASK(0x1C, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    dsp.ended = 0;
    play[4] = (unsigned char)(song.file >> 8);
    play[5] = (unsigned char)song.file;
    play[6] = (unsigned char)(song.from >> 24);
    play[7] = (unsigned char)(song.from >> 16);
    play[8] = (unsigned char)(song.from >> 8);
    play[9] = (unsigned char)song.from;
    if (dsp_ask(0x10, play, sizeof play) || f[6] || f[7]) {
        return 1;
    }
    return 0;
}

static void radio_tell(const unsigned char *m, int n) { ph_send(24, 0x3E, PH_RADIO, m, n); }

/* To a station, or with khz 0 to the next one: up 1, down -1 */
static void radio_tune(int khz, int way)
{
    const unsigned char m[] = { 0x08, khz ? 0x08 : way > 0 ? 0x04
                                                           : 0x05,
                                khz ? 0x11 : 0x12, 0, (unsigned char)(khz >> 16), (unsigned char)(khz >> 8), (unsigned char)khz };

    radio_tell(m, sizeof m);
}

/* 0E is "off, and forget the station": with 0D ENOS goes back to it at the next start, and when
 * it has none yet it takes 0 kHz and restarts the phone. */
static void radio_off(void)
{
    static const unsigned char off[] = { 0x01, 0x0E, 0 };

    DSP_ASK(0x17, 0, 3, 0, 3, 0, 0);
    DSP_ASK(0x4B, 0, 3, 0, 0);
    music_speaker(0);
    radio_tell(off, sizeof off);
}

static int radio_on(void)
{
    static const unsigned char off[] = { 0x01, 0x0E, 0 }, start[11] = { 0 }; /* without asking for a headset */

    unsigned int starts = music->starts, since;

    if (dsp_begin()) {
        return -1;
    }
    ioctl(dsp.fd, MUSIC_CODEC, 1);
    DSP_ASK(0x17, 0, 3, 0, 3, 0, 0);
    radio_tell(off, sizeof off);
    radio_tell(start, sizeof start);
    for (since = ng_ms(); music->starts == starts && ng_ms() - since < 2000;) { /* before that it hears nothing */
        dsp_read(20);
    }
    radio_tune(music->khz, 0);
    if (DSP_ASK(0x4B, 0, 3, 0, 4)) { /* the codec passes on what the receiver gives it */
        radio_off();
        return -1;
    }
    music_speaker(!music->headset && music->volume);
    dsp_volume();
    return 0;
}

/* In seconds: 1 what has been played, 2 all of it */
static int song_time(int what)
{
    if (DSP_ASK(0x1B, 0, 1, 0, (unsigned char)what, (unsigned char)(song.file >> 8), (unsigned char)song.file, 0, 0) || dsp.size < 16) {
        return -1;
    }
    return (int)dsp_number(12);
}

static void music_run(int wishes)
{
    int fails = 0, held = 0, again = 1500; /* ms until it tries to have the card again */
    unsigned int since = 0, asked = 0, still = 0, tick = 0;
    unsigned int played = 0; /* ms of the song: the DSP's own time goes by the first frame's bitrate, too */

    dsp.fd = -1;
    for (;;) {
        struct pollfd p[2] = { { wishes, POLLIN, 0 }, { dsp.fd, POLLIN | POLLPRI, 0 } };
        int next = -1, go = 0, over = 0, n, state = music->state;

        poll(p, dsp.fd >= 0 ? 2 : 1, state == MUSIC_PLAYS ? 500 : state == MUSIC_WAITS || dsp.fd >= 0 ? 100
                                                                                                      : -1);
        if (state == MUSIC_PLAYS) {
            played += ng_ms() - tick;
            music->seconds = (int)(played / 1000);
        }
        tick = ng_ms();
        if (dsp.fd >= 0 && dsp_read(0) && song.lent) {
            song_leaves(1);
            if (state == MUSIC_PLAYS) {
                again = ng_ms() - since > 20000 ? 1500 : again < 12000 ? again * 2
                                                                       : again;
                music->state = MUSIC_WAITS;
                since = ng_ms();
            }
        } else if (state == MUSIC_WAITS && !held && (int)(ng_ms() - since) > again) {
            go = 1;
        }
        if (p[0].revents) {
            MusicWish w;

            if (read(wishes, &w, sizeof w) != sizeof w) { /* the menu wants no more */
                if (music->state == MUSIC_RADIO) {
                    radio_off();
                }
                dsp_end();
                _exit(0);
            }
            state = music->state;
            if (w.what == 'p') {
                if (state == MUSIC_RADIO) {
                    radio_off();
                }
                song.radio = 0;
                next = w.n;
                fails = 0;
            } else if (w.what == 'r') {
                music->khz = w.n;
                if (state == MUSIC_RADIO) {
                    radio_tune(w.n, 0);
                } else {
                    if (song.lent) {
                        song_leaves(1);
                    }
                    song.radio = go = 1;
                    held = 0;
                    song.from = 0;
                    music->seconds = 0;
                    played = 0;
                }
            } else if (w.what == 'u' || w.what == 'd') {
                if (state == MUSIC_RADIO) {
                    radio_tune(0, w.what == 'u' ? 1 : -1);
                }
            } else if (w.what == 'v' && (state == MUSIC_PLAYS || state == MUSIC_RADIO)) {
                music_speaker(!music->headset && (music->volume || !song.radio));
                dsp_volume();
            } else if (w.what == 's') {
                if (song.lent) {
                    song_leaves(1);
                } else if (state == MUSIC_RADIO) {
                    radio_off();
                }
                song.radio = 0;
                music->state = MUSIC_STOPPED;
                song.from = 0;
                music->seconds = 0;
                played = 0;
            } else if (w.what == 'h' && w.n && state == MUSIC_RADIO) {
                radio_off();
                held = 1;
                music->state = MUSIC_PAUSED;
            } else if ((w.what == ' ' || (w.what == 'h' && w.n)) && state == MUSIC_PLAYS) {
                song_leaves(1);
                held = w.what == 'h';
                music->state = MUSIC_PAUSED;
            } else if (w.what == ' ' && state != MUSIC_PLAYS && state != MUSIC_RADIO) {
                held = 0;
                go = 1;
            } else if (w.what == 'h' && state == MUSIC_WAITS && w.n) {
                held = 1;
                music->state = MUSIC_PAUSED;
            } else if (w.what == 'h' && !w.n && held) {
                held = 0;
                go = 1;
            }
            still = ng_ms();
        }
        if (music->state == MUSIC_PLAYS && dsp.ended) {
            over = 1;
            next = music->track + 1;
            fails = 0;
            if (next >= music->n) {
                song_leaves(0);
                music->state = MUSIC_STOPPED;
                music->track = 0;
                music->seconds = 0;
                played = 0;
                song.from = 0;
                still = ng_ms();
                next = -1;
            }
            dsp.ended = 0;
        }
        while (next >= 0 || go) {
            int r;

            if (next >= 0) {
                if (song.lent) { /* song_length() reads the card; and the DSP would keep the old one's time */
                    song_leaves(!over);
                }
                over = 0;
                music->track = next;
                music->seconds = music->length = 0;
                played = 0;
                song.from = 0;
                held = 0;
            }
            music->state = MUSIC_STARTS;
            r = song.radio ? radio_on() : song_plays();
            music->state = r ? MUSIC_STOPPED : song.radio ? MUSIC_RADIO
                                                          : MUSIC_PLAYS;
            since = still = tick = ng_ms();
            asked = 0;
            music->wrong = r;
            next = -1;
            go = 0;
            if (r > 0 && ++fails < 5 && music->track + 1 < music->n) {
                next = music->track + 1;
            } else if (r && song.lent) {
                song_leaves(0);
            }
        }
        if (music->state == MUSIC_PLAYS && ng_ms() - asked > 900) {
            asked = ng_ms();
            n = song_time(1);
            n = music->length || n <= 0 ? 0 : song_time(2); /* it does not know at once */
            music->length = n > 0 ? n : music->length;
        }
        if (dsp.fd >= 0 && (music->state == MUSIC_STOPPED || music->state == MUSIC_PAUSED) && ng_ms() - still > 10000) {
            dsp_end(); /* it takes current */
        }
    }
}

/* --- for the menu --- */

/* The DSP's own program reads no card of more than 1 GB. */
static int music_card_big(void)
{
    char b[16];
    int fd = open("/sys/block/mmcblk0/size", O_RDONLY), n = fd < 0 ? 0 : (int)read(fd, b, sizeof b - 1);

    if (fd >= 0) {
        close(fd);
    }
    b[n > 0 ? n : 0] = 0;
    return atoi(b) > 2097152; /* sectors */
}

static int music_there(void) { return !access(MUSIC_DEVICE, F_OK); }

/* Songs or the radio */
static int radio_plays(void) { return music_process > 0 && music->state == MUSIC_RADIO; }

static void music_wish(int what, int n)
{
    MusicWish w = { what, n };

    if (music_process > 0) {
        write(music_pipe, &w, sizeof w);
    }
}

static int music_plays(void)
{
    return music_process > 0 && (music->state == MUSIC_PLAYS || music->state == MUSIC_STARTS || music->state == MUSIC_WAITS);
}

/* Before the phone goes off, or Symbian starts */
static void music_end(void)
{
    if (music_process > 0) {
        unsigned int since = ng_ms();

        close(music_pipe); /* then it ends */
        while (waitpid(music_process, NULL, WNOHANG) != music_process) {
            if (ng_ms() - since > 3000) { /* the driver takes the card back then */
                kill(music_process, SIGKILL);
            }
            poll(NULL, 0, 20);
        }
        music_process = 0;
        music->state = MUSIC_STOPPED;
    }
}

/* Once; -1 without memory for it */
static int music_begin(void)
{
    static const unsigned char me[] = { 0x00, 0x0B };
    int ends[2], fd;

    if (!music) {
        void *p = mmap(NULL, sizeof *music, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);

        if (p == MAP_FAILED) {
            return -1;
        }
        music = p;
        music->volume = 5;
        ph.music = ph.tx;
        ph_send(24, 0x3E, PH_AUDIO, me, sizeof me);
    }
    if (music_process > 0 && waitpid(music_process, NULL, WNOHANG) != music_process) {
        return 0;
    }
    if (music_process > 0) { /* it has ended */
        close(music_pipe);
        music->state = MUSIC_STOPPED;
    }
    if (pipe(ends)) {
        return -1;
    }
    music_process = fork();
    if (!music_process) {
        for (fd = 3; fd < 32; fd++) {
            if (fd != ends[0] && fd != ph.fd) {
                close(fd);
            }
        }
        music_run(ends[0]);
        _exit(0);
    }
    close(ends[0]);
    music_pipe = ends[1];
    return music_process > 0 ? 0 : -1;
}

static int music_is(const char *name)
{
    int n = (int)strlen(name);

    return n > 4 && name[0] != '.' && name[n - 4] == '.' &&
           (((name[n - 3] | 32) == 'm' && (name[n - 2] | 32) == 'p' && name[n - 1] == '3') ||
            ((name[n - 3] | 32) == 'a' && (name[n - 2] | 32) == 'a' && (name[n - 1] | 32) == 'c'));
}

/* Folders that belong to Symbian and to us, without songs but with many files */
static int music_not_in(const char *name)
{
    return !later(name, "system") == !later("system", name) || !strcmp(name, "nglinux") || !strcmp(name, "ngboot");
}

/* Collects what is in a folder and those in it. path has the room for it. */
static void music_look(char *path, int size, int deep, unsigned int *used)
{
    DIR *d = opendir(path);
    struct dirent e, *p;
    int n = (int)strlen(path), pass;

    for (pass = 0; d && pass < 2; pass++) { /* the files first */
        while (music->n < MUSIC_MOST && !readdir_r(d, &e, &p) && p) {
            struct stat st;
            unsigned int length = (unsigned int)(n + (int)strlen(e.d_name)) - 5 + 2; /* without /card */

            if (e.d_name[0] == '.' || (!pass && !music_is(e.d_name)) || n + 2 + (int)strlen(e.d_name) >= size) {
                continue;
            }
            if (pass && (music_is(e.d_name) || deep >= 4 || music_not_in(e.d_name))) {
                continue;
            }
            path[n] = '/';
            strlcpy(path + n + 1, e.d_name, (size_t)(size - n - 1));
            if (pass) {
                if (!stat(path, &st) && S_ISDIR(st.st_mode)) {
                    music_look(path, size, deep + 1, used);
                }
            } else if (*used + length <= sizeof music->names && length <= MUSIC_PATH) {
                unsigned int at = *used;
                int i, first = music->n;

                strlcpy(music->names + at, path + 5, length);
                *used += length;
                while (first && !strncmp(music->names + music->at[first - 1], path + 5, (size_t)(n - 4)) && !strchr(music->names + music->at[first - 1] + n - 4, '/')) {
                    first--;
                }
                for (i = music->n++; i > first && later(music->names + music->at[i - 1], music->names + at); i--) {
                    music->at[i] = music->at[i - 1];
                }
                music->at[i] = at;
            }
            path[n] = 0;
        }
        closedir(d);
        d = pass ? NULL : opendir(path);
    }
}

/* How much of names they take */
static unsigned int music_find(void)
{
    static char path[256];
    unsigned int used = 0;

    music->n = 0;
    strlcpy(path, "/card", sizeof path);
    music_look(path, sizeof path, 0, &used);
    return used;
}

/* The number of one that was chosen elsewhere, also in a folder that is left out above; -1:
 * its name is too long */
static int music_number(const char *path)
{
    unsigned int used = music_find(), length = (unsigned int)strlen(path) - 5 + 1;
    int i;

    for (i = 0; i < music->n; i++) {
        if (!strcmp(music->names + music->at[i], path + 5)) {
            return i;
        }
    }
    if (length > MUSIC_PATH || used + length > sizeof music->names || music->n == MUSIC_MOST) {
        return -1;
    }
    strlcpy(music->names + used, path + 5, length);
    music->at[i] = used;
    return music->n++;
}

/* The file's name without folder and ending, in the letters of the fonts */
static void music_title(char *to, int size, int track)
{
    const char *path = music->names + music->at[track], *name = strrchr(path, '/');
    char *dot;

    strlcpy(to, name ? name + 1 : path, (size_t)size);
    dot = strrchr(to, '.');
    if (dot) {
        *dot = 0;
    }
    text_from_utf8(to);
}

#endif

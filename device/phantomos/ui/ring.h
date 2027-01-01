/* The ring tones: some made here, and WAV files from the memory card. They are
 * played through /dev/sound by a process of its own, so that the menu does not
 * wait for it. No device, no sound. */
#ifndef RING_H
#define RING_H

#include "settings.h"

#define RING_RATE  16000 /* samples a second */
#define RING_BLOCK 800
#define RING_NOTES 32
#define RING_STEP  268435u /* one hertz: 2^32 / RING_RATE */
#define RING_DIR   STORE "tones/"

typedef struct RingTune
{
    const char *name;
    int blocks; /* of 50 ms for a note */
    int n;
    unsigned short note[RING_NOTES]; /* in hertz; 0 is a rest, in which the last note dies away */
} RingTune;

static const RingTune ring_tunes[] = {
    { "Arpeggio", 3, 16, { 784, 988, 1175, 1568, 0, 1175, 1568, 0, 880, 1047, 1319, 1760, 0, 0, 0, 0 } },
    { "Bell", 1, 32, { 1319, 1568, 1319, 1568, 1319, 1568, 1319, 1568, 1319, 1568, 1319, 1568, 1319, 1568, 0, 0 } },
    { "Minuet", 5, 24, { 1175, 0, 784, 880, 988, 1047, 1175, 0, 784, 0, 784, 0, 1319, 0, 1047, 1175, 1319, 1480, 1568, 0, 784, 0, 784, 0 } },
    { "Two tones", 6, 8, { 1047, 784, 1047, 784, 0, 0, 0, 0 } },
};
#define RING_TUNES ((int)(sizeof ring_tunes / sizeof ring_tunes[0]))

static int ring_process;
static int ring_volume; /* of the sound that plays: 0 to SET_LOUDEST */

/* Nearly a sine wave, out of parabolas; 2^32 is a turn. */
static int ring_wave(unsigned int phase)
{
    int x = phase >> 17 & 0x3FFF, y = x * (0x4000 - x) >> 13; /* 0 to 8192 */

    return phase >> 31 ? -y : y;
}

/* A block at the volume chosen: each step is half as loud. */
static int ring_write(int fd, short *b)
{
    int i;

    for (i = 0; i < RING_BLOCK; i++) { /* half as loud as games at most, as on Symbian */
        b[i] = (short)(ring_volume ? b[i] >> (SET_LOUDEST + 1 - ring_volume) : 0);
    }
    return write(fd, b, RING_BLOCK * 2) < 0;
}

/* For ever, or only the first notes. */
static void ring_play(int fd, const RingTune *t, int notes)
{
    static short b[RING_BLOCK];
    unsigned int phase = 0, step = 0;
    int i = 0, k, n, loud = 0;

    for (; notes; notes -= notes > 0) {
        if (t->note[i]) {
            step = t->note[i] * RING_STEP;
            loud = 20000 << 8;
        }
        for (k = 0; k < t->blocks; k++) {
            for (n = 0; n < RING_BLOCK; n++) {
                phase += step;
                b[n] = (short)(((ring_wave(phase) * 3 + ring_wave(phase * 2)) >> 2) * (loud >> 8) >> 13);
                loud -= loud >> 12;
            }
            if (ring_write(fd, b)) {
                return;
            }
        }
        i = i + 1 < t->n ? i + 1 : 0;
    }
}

/* Three chords of two bells, as the first polyphonic ring tones had them, for a message in
 * Arena. A bell is a sine wave whose phase another one, two octaves higher, shakes: less and
 * less, so that only its beginning is bright. */
static void ring_chords(int fd)
{
    static const struct
    {
        int from;          /* sample */
        int high, low;     /* hertz */
        int fades, softer; /* how slowly the sound and its brightness go: by 1/2^n a sample */
    } chords[] = {
        { 0, 1047, 659, 10, 8 },
        { 1440, 1175, 784, 10, 8 },
        { 2880, 1568, 988, 11, 9 },
    };
    static short b[RING_BLOCK];
    unsigned int phase[3][2] = { { 0 } };
    int loud[3], bright[3], i, k, n, all = 10 * RING_BLOCK;

    for (k = 0; k < 3; k++) {
        loud[k] = 10000 << 8;
        bright[k] = 100000; /* 1.2 radians, times ring_wave() */
    }
    for (i = n = 0; i < all; i++) {
        int v = 0;

        for (k = 0; k < 3 && i >= chords[k].from; k++) {
            int at = i - chords[k].from, l = loud[k] >> 8;
            unsigned int *p = phase[k];

            p[0] += (unsigned int)chords[k].high * RING_STEP;
            p[1] += (unsigned int)chords[k].low * RING_STEP;
            l = at < 32 ? l * at / 32 : l; /* no click */
            v += (ring_wave(p[0] + (unsigned int)(ring_wave(p[0] * 4) * bright[k])) + ring_wave(p[1] + (unsigned int)(ring_wave(p[1] * 4) * bright[k]))) * l >> 13;
            loud[k] -= loud[k] >> chords[k].fades;
            bright[k] -= bright[k] >> chords[k].softer;
        }
        v = i > all - 400 ? v * (all - i) / 400 : v;
        b[n++] = (short)(v > 32767 ? 32767 : v < -32767 ? -32767
                                                        : v);
        if (n == RING_BLOCK) {
            n = 0;
            if (ring_write(fd, b)) {
                return;
            }
        }
    }
}

/* --- WAV files --- */

typedef struct RingFile
{
    int fd, n, at;
    unsigned int left; /* bytes of sound not read yet */
    unsigned int rate;
    int channels, bytes; /* of a sample */
    unsigned char b[4096];
} RingFile;

static unsigned int ring_le(const unsigned char *b, int n)
{
    unsigned int v = 0;

    while (n--) {
        v = v << 8 | b[n];
    }
    return v;
}

/* 0, with the file at the first sample, or -1 for one that cannot be played:
 * only PCM, 8 or 16 bits, one or two channels. */
static int ring_open(RingFile *f, const char *path)
{
    unsigned char h[16];
    int known = 0;

    f->fd = open(path, O_RDONLY);
    if (f->fd < 0) {
        return -1;
    }
    f->n = f->at = 0;
    if (read(f->fd, h, 12) == 12 && !memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVE", 4)) {
        while (read(f->fd, h, 8) == 8) {
            unsigned int size = ring_le(h + 4, 4);

            if (!memcmp(h, "data", 4)) {
                f->left = size;
                if (known) {
                    return 0;
                }
                break;
            }
            if (!memcmp(h, "fmt ", 4)) {
                if (size < 16 || read(f->fd, h, 16) != 16) {
                    break;
                }
                size -= 16;
                f->channels = h[2];
                f->rate = ring_le(h + 4, 4);
                f->bytes = h[14] / 8;
                known = h[0] == 1 && !h[1] && (h[2] == 1 || h[2] == 2) && (h[14] == 8 || h[14] == 16) &&
                        f->rate >= 4000 && f->rate <= 48000;
            }
            if (size > 0x7FFFFFFEu || lseek(f->fd, (off_t)(size + (size & 1)), SEEK_CUR) < 0) {
                break;
            }
        }
    }
    close(f->fd);
    return -1;
}

static int ring_playable(const char *path)
{
    static RingFile f;

    if (ring_open(&f, path)) {
        return 0;
    }
    close(f.fd);
    return 1;
}

/* The next sample, both channels as one; 0 after the last one. */
static int ring_sample(RingFile *f, int *v)
{
    int i, sum = 0;

    for (i = 0; i < f->channels; i++) {
        if (f->at + f->bytes > f->n) { /* the buffer's size suits all four kinds */
            f->n = f->left ? (int)read(f->fd, f->b, f->left < sizeof f->b ? f->left : sizeof f->b) : 0;
            f->at = 0;
            if (f->n < f->bytes) {
                return 0;
            }
            f->left -= (unsigned int)f->n;
        }
        sum += f->bytes == 1 ? (f->b[f->at] - 128) * 256 : (short)ring_le(f->b + f->at, 2);
        f->at += f->bytes;
    }
    *v = f->channels == 2 ? sum / 2 : sum;
    return 1;
}

/* Once; 0, or -1 if it cannot be played. */
static int ring_play_file(int fd, const char *path)
{
    static RingFile f;
    static short b[RING_BLOCK];
    unsigned int at = 0; /* between two samples, of RING_RATE */
    int last = 0, next = 0, n = 0, any = 0;

    if (ring_open(&f, path)) {
        return -1;
    }
    while (ring_sample(&f, &next)) {
        any = 1;
        for (; at < RING_RATE; at += f.rate) {
            b[n++] = (short)(last + (next - last) * (int)(at >> 4) / (RING_RATE >> 4));
            if (n == RING_BLOCK) {
                n = 0;
                if (ring_write(fd, b)) {
                    close(f.fd);
                    return -1;
                }
            }
        }
        at -= RING_RATE;
        last = next;
    }
    close(f.fd);
    if (n) {
        memset(b + n, 0, (size_t)(RING_BLOCK - n) * 2);
        any = !ring_write(fd, b);
    }
    return any ? 0 : -1;
}

/* --- the process --- */

static void ring_stop(void)
{
    if (ring_process > 0) {
        kill(ring_process, SIGKILL);
        waitpid(ring_process, NULL, 0);
    }
    ring_process = 0;
}

enum
{
    RING_CALL, /* the tone chosen, for ever */
    RING_ONCE,
    RING_SMS,   /* the first notes of the first one */
    RING_ARENA, /* for its messages */
    RING_BOTH,  /* these two, to hear how loud they are */
    RING_ALARM  /* as for a call, and never silent */
};

static void ring_run(int what)
{
    static short silence[RING_BLOCK];
    const RingTune *t = ring_tunes;
    char path[sizeof RING_DIR + SET_NAME];
    int fd = 3, i, forever = what == RING_CALL || what == RING_ALARM, notes = what == RING_SMS || what == RING_BOTH ? 5 : 0;

    ring_volume = what == RING_ALARM ? set.volume ? set.volume : 3
                  : what >= RING_SMS ? set.message
                                     : set.volume;
    ring_process = fork();
    if (ring_process) {
        return;
    }
    for (; fd < 32; fd++) {
        close(fd);
    }
    fd = open("/dev/sound", O_WRONLY | O_EXCL); /* also from a game, which begins again later */
    if (fd < 0) {
        _exit(0);
    }
    if (what == RING_ARENA) {
        ring_chords(fd);
        close(fd);
        _exit(0);
    }
    if (!notes) {
        snprintf(path, sizeof path, RING_DIR "%s", set.tune);
        while (set.tune[0] && !ring_play_file(fd, path) && forever) {
            for (i = 0; i < 20; i++) { /* a second */
                ring_write(fd, silence);
            }
        }
        for (i = 0; i < RING_TUNES; i++) {
            if (!strcmp(ring_tunes[i].name, set.tune)) {
                t = &ring_tunes[i];
            }
        }
        /* Also for a file that is gone: a call has to be heard. */
        if (forever || !set.tune[0] || t != ring_tunes || !strcmp(t->name, set.tune)) {
            notes = forever ? -1 : t->n;
        }
    }
    ring_play(fd, t, notes);
    if (what == RING_BOTH) {
        for (i = 0; i < 6; i++) {
            ring_write(fd, silence);
        }
        ring_chords(fd);
    }
    close(fd); /* waits for the end of the sound */
    _exit(0);
}

/* RING_CALL or RING_ALARM, if it does not ring already */
static void ring_start(int what)
{
    ng_light();
    if (set.quiet && what == RING_CALL) { /* it is only to be seen */
        ring_stop();
        return;
    }
    if (ring_process > 0 && waitpid(ring_process, NULL, WNOHANG) == ring_process) {
        ring_process = 0; /* it could not */
    }
    if (ring_process <= 0) {
        ring_run(what);
    }
}

/* For a text message, or one in Arena: RING_SMS, RING_ARENA, or RING_BOTH */
static void ring_message(int what)
{
    if (set.quiet && what != RING_BOTH) { /* nor does it light the screen */
        return;
    }
    ng_light();
    ring_stop();
    ring_run(what);
}

/* The tone chosen, once, to hear what it is like. */
static void ring_try(void)
{
    ring_stop();
    ring_run(RING_ONCE);
}

#endif

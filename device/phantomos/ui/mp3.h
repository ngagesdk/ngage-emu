/* How long an MP3 file plays. The DSP takes the first frame's bitrate for the whole song, so
 * its length is wrong for files with a variable one. No files here, so tests/test_mp3.c can
 * check it on a PC. */
#ifndef MP3_H
#define MP3_H

#include <string.h>

typedef struct Mp3Frame
{
    int kbps, rate, samples, bytes, side; /* side: where a Xing header would be */
} Mp3Frame;

#define MP3_PLACES 32 /* that are looked at if the file does not say how long it is */
#define MP3_LOOK   4096

/* 1 if b begins with a layer 3 frame */
static int mp3_frame(const unsigned char *b, Mp3Frame *f)
{
    static const short kbps[2][16] = { { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0 },
                                       { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0 } };
    static const unsigned short rates[4] = { 44100, 48000, 32000, 0 };
    int version = b[1] >> 3 & 3, old = version == 3, mono = b[3] >> 6 == 3; /* 3: MPEG 1, 2: 2, 0: 2.5 */

    if (b[0] != 0xFF || (b[1] & 0xE6) != 0xE2 || version == 1) {
        return 0;
    }
    f->kbps = kbps[!old][b[2] >> 4];
    f->rate = rates[b[2] >> 2 & 3] >> (old ? 0 : version == 2 ? 1
                                                              : 2);
    if (!f->kbps || !f->rate) {
        return 0;
    }
    f->samples = old ? 1152 : 576;
    f->bytes = f->samples / 8 * f->kbps * 1000 / f->rate + (b[2] >> 1 & 1);
    f->side = 4 + (old ? mono ? 17 : 32 : mono ? 9
                                               : 17);
    return 1;
}

/* Where in n bytes a frame begins that has another one behind it, or -1 */
static int mp3_find(const unsigned char *b, int n, Mp3Frame *f)
{
    Mp3Frame next;
    int i;

    for (i = 0; i + 4 <= n; i++) {
        if (mp3_frame(b + i, f) && i + f->bytes + 4 <= n && mp3_frame(b + i + f->bytes, &next) && next.rate == f->rate) {
            return i;
        }
    }
    return -1;
}

static unsigned int mp3_number(const unsigned char *b)
{
    return (unsigned int)b[0] << 24 | (unsigned int)b[1] << 16 | (unsigned int)b[2] << 8 | b[3];
}

/* Seconds, or 0 if it is no such file. "get" reads up to n bytes at a place and says how many. */
static int mp3_seconds(int (*get)(void *from, unsigned int at, unsigned char *b, int n), void *from, unsigned int size)
{
    static unsigned char b[MP3_LOOK];
    unsigned int start = 0, frames = 0, part, tenths = 0;
    Mp3Frame f, g;
    int n = get(from, 0, b, sizeof b), i, k, places;

    while (n >= 10 && !memcmp(b, "ID3", 3)) { /* the tags: names, a picture */
        start += 10 + ((b[6] & 127u) << 21 | (b[7] & 127u) << 14 | (b[8] & 127u) << 7 | (b[9] & 127u)) + (b[5] & 16 ? 10 : 0);
        if (start >= size) {
            return 0;
        }
        n = get(from, start, b, sizeof b);
    }
    i = mp3_find(b, n, &f);
    if (i < 0) {
        return 0;
    }
    start += (unsigned int)i;
    if (i + f.side + 12 <= n && (!memcmp(b + i + f.side, "Xing", 4) || !memcmp(b + i + f.side, "Info", 4)) && b[i + f.side + 7] & 1) {
        frames = mp3_number(b + i + f.side + 8);
    } else if (i + 54 <= n && !memcmp(b + i + 36, "VBRI", 4)) {
        frames = mp3_number(b + i + 50);
    }
    if (frames && frames < 3000000u) {
        return (int)(frames * (unsigned int)f.samples / (unsigned int)f.rate);
    }
    /* Each place, in the middle of its part, stands for as many bytes as the others. */
    part = (size - start) / MP3_PLACES;
    for (k = places = 0; k < MP3_PLACES; k++) {
        unsigned int sum = 0, all = 0;

        n = get(from, start + part * (unsigned int)k + part / 2, b, sizeof b);
        for (i = mp3_find(b, n, &g); i >= 0 && i + 4 <= n && mp3_frame(b + i, &g); i += g.bytes) {
            sum += (unsigned int)g.kbps;
            all++;
        }
        if (all) {
            tenths += part / (sum * 25 / (all * 2)); /* kbit/s are 125 bytes a second */
            places++;
        }
    }
    return places ? (int)(tenths / (unsigned int)places * MP3_PLACES / 10) : (int)((size - start) / ((unsigned int)f.kbps * 125u));
}

#endif

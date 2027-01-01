/* How long a song plays (device/phantomos/ui/mp3.h). */
#include "../device/phantomos/ui/mp3.h"
#include "test.h"

#define CHECK(what) CHECK_EQ("mp3: " #what, what, 1)

static unsigned char file[3000000];
static unsigned int size;

static int get(void *from, unsigned int at, unsigned char *b, int n)
{
    (void)from;
    if (at >= size) {
        return 0;
    }
    n = (unsigned int)n > size - at ? (int)(size - at) : n;
    memcpy(b, file + at, (size_t)n);
    return n;
}

/* One frame of 44.1 kHz, stereo; kind: its bitrate's number */
static void frame(int kind, int pad)
{
    Mp3Frame f;
    unsigned char *b = file + size;

    b[0] = 0xFF;
    b[1] = 0xFB;
    b[2] = (unsigned char)(kind << 4 | pad << 1);
    b[3] = 0;
    mp3_frame(b, &f);
    memset(b + 4, 0x55, (size_t)f.bytes);
    size += (unsigned int)f.bytes;
}

static int seconds(void) { return mp3_seconds(get, NULL, size); }

static int about(int want) { return seconds() >= want - want / 20 && seconds() <= want + want / 20; }

void test_mp3(void)
{
    static const unsigned char old[] = { 0xFF, 0xF3, 0x80, 0xC0 }, no[] = { 0xFF, 0xFF, 0xFF, 0xFF };
    Mp3Frame f;
    int i;

    CHECK(mp3_frame(old, &f) && f.rate == 22050 && f.kbps == 64 && f.samples == 576 && f.bytes == 208 && f.side == 13);
    CHECK(!mp3_frame(no, &f));
    size = 0;
    CHECK(seconds() == 0);
    memset(file, 0xFF, 5000);
    size = 5000;
    CHECK(seconds() == 0);

    /* 2000 frames are 52 s: with one bitrate, and behind a tag */
    for (size = 0, i = 0; i < 2000; i++) {
        frame(9, i % 20 != 0);
    }
    CHECK(about(52));
    memcpy(file, "ID3\3\0\0\0\0\47\20", 10); /* 5000 bytes, zeros */
    memset(file + 10, 0, 5000);
    for (size = 5010, i = 0; i < 2000; i++) {
        frame(9, i % 20 != 0);
    }
    CHECK(about(52));

    /* quiet at first: the first frame's bitrate would make it four times as long */
    for (size = 0, i = 0; i < 4000; i++) {
        frame(i < 100 ? 1 : i % 3 ? 9
                                  : 11,
              0);
    }
    CHECK(about(104));

    /* as encoders write it, with the number of frames */
    for (size = 0, i = 0; i < 300; i++) {
        frame(i ? 1 : 9, 0);
    }
    memcpy(file + 36, "Xing\0\0\0\1\0\0\x2D\x50", 12); /* 11600 */
    CHECK(seconds() == 303);
    memcpy(file + 36, "VBRI\0\0\0\0\0\0\0\0\0\0\0\0\x2D\x50", 18);
    CHECK(seconds() == 303);
}

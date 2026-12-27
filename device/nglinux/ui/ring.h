/* The ring tone, made here and played through /dev/sound by a process of its
 * own, so that the menu does not wait for it. No device, no sound. */
#ifndef RING_H
#define RING_H

#include "ng.h"

#define RING_NOTE  2400 /* samples, of 16000 a second: 150 ms */
#define RING_NOTES 16
#define RING_STEP  268435u /* one hertz: 2^32 / 16000 */

static int ring_process;

/* Nearly a sine wave, out of parabolas; 2^32 is a turn. */
static int ring_wave(unsigned int phase)
{
    int x = phase >> 17 & 0x3FFF, y = x * (0x4000 - x) >> 13; /* 0 to 8192 */

    return phase >> 31 ? -y : y;
}

/* For ever, or only the first notes. */
static void ring_play(int fd, int notes)
{
    /* In hertz; 0 is a rest, in which the last note dies away */
    static const unsigned short tune[RING_NOTES] = { 784, 988, 1175, 1568, 0, 1175, 1568, 0,
                                                     880, 1047, 1319, 1760, 0, 0, 0, 0 };
    static short b[RING_NOTE];
    unsigned int phase = 0, step = 0;
    int i, n, loud = 0;

    for (i = 0; i != notes; i = (i + 1) % RING_NOTES) {
        if (tune[i]) {
            step = tune[i] * RING_STEP;
            loud = 20000 << 8;
        }
        for (n = 0; n < RING_NOTE; n++) {
            phase += step;
            b[n] = (short)(((ring_wave(phase) * 3 + ring_wave(phase * 2)) >> 2) * (loud >> 8) >> 13);
            loud -= loud >> 12;
        }
        if (write(fd, b, sizeof b) < 0) {
            return;
        }
    }
}

static void ring_stop(void)
{
    if (ring_process > 0) {
        kill(ring_process, SIGKILL);
        waitpid(ring_process, NULL, 0);
    }
    ring_process = 0;
}

static void ring_notes(int notes)
{
    int fd;

    ring_process = fork();
    if (!ring_process) {
        fd = open("/dev/sound", O_WRONLY);
        if (fd >= 0) {
            ring_play(fd, notes);
        }
        _exit(0);
    }
}

static void ring_start(void)
{
    ng_light();
    if (ring_process <= 0) {
        ring_notes(-1);
    }
}

/* Four notes, for a text message. */
static void ring_message(void)
{
    ng_light();
    ring_stop();
    ring_notes(5);
}

#endif

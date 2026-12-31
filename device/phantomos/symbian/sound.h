/* CMdaAudioOutputStream, the class that games play sound with, in place of the
 * phone's, which needs the MediaServer. Buffers are taken and given back in the
 * time that they would play. They go to /dev/sound, or nowhere without it.
 *
 * Not part of "kernel": the program calls these functions like a library's. The
 * tables have the layout of Symbian's compiler: two words, then the functions. */

static u32 ask_kernel(u32 what, u32 a, u32 b, u32 c)
{
    register u32 r0 asm("r0") = what, r1 asm("r1") = a, r2 asm("r2") = b, r3 asm("r3") = c, r12 asm("r12") = 0xc000fe;
    asm volatile("bl entered" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r12) : "memory", "cc", "lr");
    return r0;
}
enum
{
    NEW_TIMER,
    SET_TIMER, /* which, in how many microseconds, status */
    STOP_TIMER,
    FREE_TIMER,
    TIME,
    PLAY,    /* 0, stream, buffer */
    LINK,    /* what, its words: see socket.h */
    NETWORK, /* what, its words: see network.h */
    VIBRATE  /* 1 or 0: see vibra.h */
};

#define BUFFERS 32
#define AHEAD   3 /* so many buffers does the phone take before their time, as long as they may be [position.cpp in the emulator] */
/* A game that comes too late with the next one may write more of them ahead from then
 * on, as long as that is not too late for what happens in it: Atari Masterpieces Vol. 2
 * has buffers of 40 ms and sometimes writes none for 140 ms, so three were not enough
 * and there were gaps [DEV]. It writes by the position, so that goes ahead, too. */
#define AHEAD_MOST 8
#define AHEAD_TIME 250000 /* microseconds */
#define LATE_MOST  500000 /* after this the game had nothing to say */

struct stream;
struct active /* CActive */
{
    const void *table;
    u32 status;
    int active;
    u32 link[2];
    int priority;
    struct stream *stream;
};
static struct stream
{
    const void *table;
    int used;
    struct active active;
    u32 *callback, timer, position[2];
    int rate, step, channels, volume, opening, count;
    int place, last; /* between two samples, in 1/65536; the one before */
    struct
    {
        u32 *data, start; /* when it is taken, in microseconds */
    } buffer[BUFFERS];
    u32 end; /* when the last buffer has been heard */
    struct
    {
        u32 start, length;
    } heard[64];     /* the last buffers: when each plays, and how long */
    u32 first, next; /* that does not play yet; the number of the next one */
    int stopped, ahead;
    int cancelled; /* the program is still to be told that a stop was the end */
    u32 early;     /* so much too far is the position that the game is told, for the same */
} streams[4];

#define SOUND_DELAY 0x80045017u /* SNDCTL_DSP_GETODELAY: the bytes that are still to be heard */
#define SOUND_RESET 0x5000u     /* SNDCTL_DSP_RESET: what the DSP does not have yet is dropped */
#define SOUND_QUEUE 3500000     /* microseconds: so much does /dev/sound hold */
#define SOUND_SPARE 20000       /* microseconds: it has to be there so long before */
/* FIFA 2005 writes 46 ms every 46 ms by a clock of its own, whatever the position says,
 * and that is 1 or 2 % less than the DSP plays: there was a gap every half a second
 * [EMU]. So with less than this ahead the samples last longer, a sixteenth at most */
#define SOUND_LOW 48000

/* On the kernel's stack: to /dev/sound, which wants 16000 samples a second. What
 * it has no room for is lost. Returns in how many microseconds the last one will
 * have been heard, 0 if that is not known. Without a buffer: what waits is dropped. */
static u32 play(struct stream *s, u32 *data)
{
    static int fd;
    static short out[1024];
    /* As loud as Symbian's (tone.cpp), whose amplifier has steps of 3 dB [HYP]: 0, 1, 2,
     * 3, 4, 5, 7, 9 and 11 below the highest */
    static const short loud[10] = { 0, 34, 68, 136, 272, 384, 543, 768, 1086, 1536 };
    const short *in;
    int n, i, k = 0;
    u32 step = s->step, left;

    if (!data) {
        return fd > 0 ? (u32)ioctl(fd, SOUND_RESET, 0) : 0;
    }
    in = text_of(data);
    n = length_of(data) / 2;

    if (fd <= 0 && fd != -ENOENT) { /* a sound before may still be ending */
        fd = open("/dev/sound", O_WRONLY | O_NONBLOCK);
        fd = fd < 0 ? -errno : fd;
    }
    if (fd > 0 && !ioctl(fd, SOUND_DELAY, &k) && (left = (u32)k * 125 / 4) < SOUND_LOW) {
        step -= step / 16 * ((SOUND_LOW - left) >> 8) / (SOUND_LOW >> 8);
    }
    k = 0;
    for (i = 0; fd > 0 && i + s->channels <= n; i += s->channels) {
        int now = s->channels == 2 ? (in[i] + in[i + 1]) >> 1 : in[i];
        for (; s->place < 0x10000; s->place += step) {
            int v = s->last + (((now - s->last) * (s->place >> 4)) >> 12);
            v = (v * loud[s->volume]) >> 10;
            out[k++] = (short)(v > 32767 ? 32767 : v < -32768 ? -32768
                                                              : v);
            if (k == 1024) {
                write(fd, out, sizeof out);
                k = 0;
            }
        }
        s->place -= 0x10000;
        s->last = now;
    }
    if (k && write(fd, out, (u32)k * 2) < 0 && errno == EPIPE) {
        close(fd); /* the DSP has ended it: from the start again */
        fd = 0;
    }
    return fd > 0 && !ioctl(fd, SOUND_DELAY, &k) ? (u32)k * 125 / 4 : 0;
}

#define CALLBACK(s, n) ((void (*)(u32 *, int, u32 *))((u32 *)(s)->callback[0])[2 + (n)])

static void stream_wait(struct stream *s)
{
    int left;
    if (s->active.active || !(s->opening || s->count || s->end || s->cancelled)) {
        return;
    }
    left = s->opening || s->cancelled ? 0 : (int)((s->count ? s->buffer[0].start : s->end) - ask_kernel(TIME, 0, 0, 0));
    s->active.status = 0x80000001u;
    s->active.active = 1;
    ask_kernel(SET_TIMER, s->timer, left > 0 ? (u32)left : 0, (u32)&s->active.status);
}

/* Once it is open, Symbian's objects for the buffers and for the end have the priorities
 * 20 and 19 [ROM]. With 0 no buffer came back in Puzzle Bobble VS as soon as a match had
 * begun: its timer for the next picture, which has 0 too, is always due [EMU] */
static void stream_run(struct active *a)
{
    struct stream *s = a->stream;
    if (s->opening) {
        s->opening = 0;
        ((void (*)(struct active *, int)) export(EUSER, 1015))(a, 20); /* CActive::SetPriority */
        CALLBACK(s, 0)
        (s->callback, 0, 0);
    } else if (s->cancelled) {
        s->cancelled = 0;
        s->position[0] = s->position[1] = 0;
        CALLBACK(s, 2)
        (s->callback, -3, 0);
    } else if (s->count) {
        u32 *data = s->buffer[0].data;
        int i;
        for (i = 1; i < s->count; i++) {
            s->buffer[i - 1] = s->buffer[i];
        }
        s->count--;
        CALLBACK(s, 1)
        (s->callback, 0, data);
    } else if (s->end) {
        s->end = s->position[0] = s->position[1] = 0;
        s->first = s->next;
        CALLBACK(s, 2)
        (s->callback, -10, 0); /* it ran dry */
    }
    if (s->used) {
        stream_wait(s);
    }
}

static void stream_cancel(struct active *a) { ask_kernel(STOP_TIMER, a->stream->timer, 0, 0); }
static int stream_error(struct active *a, int e) { return (void)a, e; }
static void stream_delete_active(struct active *a, int how) { (void)a, (void)how; }

/* The buffers come back with -39, and that it is over the program hears later, not from
 * within this [ROM]. The King of Fighters deletes its player when it hears that, and so
 * did it twice: KERN-EXEC 0 at the start of a fight [DEV] */
static void stream_stop(struct stream *s)
{
    int count = s->count, i, played = count || s->end;
    u32 *data[BUFFERS];

    ((void (*)(struct active *)) export(EUSER, 152))(&s->active); /* CActive::Cancel */
    for (i = 0; i < count; i++) {
        data[i] = s->buffer[i].data;
    }
    s->count = 0;
    s->first = s->next = 0;
    s->stopped = 1;
    for (i = 0; i < 4 && (streams + i == s || !streams[i].used || !streams[i].end); i++) {
    }
    if (s->end && i == 4) {
        ask_kernel(PLAY, 0, (u32)s, 0);
    }
    s->end = 0;
    for (i = 0; i < count; i++) {
        CALLBACK(s, 1)
        (s->callback, -39, data[i]);
    }
    if (played && !s->count) {
        s->cancelled = 1;
        stream_wait(s);
    }
}
static void stream_delete(struct stream *s, int how)
{
    (void)how;
    ((void (*)(struct active *)) export(EUSER, 152))(&s->active);
    if (s->active.link[0]) { /* out of the scheduler's list */
        u32 *next = (u32 *)s->active.link[0], *before = (u32 *)s->active.link[1];
        before[0] = (u32)next;
        next[1] = (u32)before;
    }
    ask_kernel(FREE_TIMER, s->timer, 0, 0);
    s->used = 0;
}
static void stream_properties(struct stream *s, int rate, int channels)
{
    static const struct
    {
        int bit, rate, step; /* how long a sample lasts, in 1/256 microseconds, and at 16000 a second, in 1/65536 */
    } rates[] = { { 0x10, 32000, 0x8000 }, { 0x40, 23220, 0xb066 }, { 0x100, 16000, 0x10000 }, { 0x400, 11610, 0x160cd }, { 0x1000, 8000, 0x20000 }, { 0x4000, 5805, 0x2c19a }, { 0x10000, 5333, 0x30000 } };
    u32 i;
    for (i = 0; i < sizeof rates / sizeof rates[0]; i++) {
        if (rate == rates[i].bit) {
            s->rate = rates[i].rate;
            s->step = rates[i].step;
        }
    }
    s->channels = channels == 0x04000000 ? 2 : 1;
}
static void stream_open(struct stream *s, u32 *settings)
{
    if (settings) {
        stream_properties(s, (int)settings[7], (int)settings[8]);
    }
    s->opening = 1;
    stream_wait(s);
}
static int stream_max_volume(struct stream *s) { return (void)s, 9; }
static int stream_volume(struct stream *s) { return s->volume; }
static void stream_set_volume(struct stream *s, int v) { s->volume = v < 0 ? 0 : v > 9 ? 9
                                                                                       : v; }
static void stream_priority(struct stream *s, int a, int b) { (void)s, (void)a, (void)b; }
/* As on Symbian [position.cpp in the emulator]: a buffer counts as a whole from when it
 * starts to play, and it is 0 again once the sound ran dry, or with the first buffer
 * after a stop. Games find out by it when to write more. Puyo Pop asks before it writes
 * that first buffer, and plays nothing more if it is not 0: so it is that from when the
 * program is told of the end [HYP] */
static u32 *stream_position(struct stream *s)
{
    u32 time = ask_kernel(TIME, 0, 0, 0);

    while (s->first != s->next && (int)(time + s->early - s->heard[s->first & 63].start) >= 0) {
        u32 length = s->heard[s->first++ & 63].length;
        s->position[0] += length;
        s->position[1] += s->position[0] < length;
    }
    return s->position;
}

static void stream_write(struct stream *s, u32 *data)
{
    u32 time = ask_kernel(TIME, 0, 0, 0), samples = (u32)length_of(data) >> s->channels, late = time + SOUND_SPARE - s->end;
    u32 lasts = samples * (u32)s->rate >> 8, left, start, ahead;
    if (s->count == BUFFERS) {
        return;
    }
    stream_position(s); /* for a program that never asks: no more than 64 wait */
    if (s->stopped) {
        s->stopped = s->cancelled = 0;
        s->position[0] = s->position[1] = 0;
    }
    if (s->end && late < LATE_MOST && s->ahead < AHEAD_MOST && (u32)(s->ahead + 1) * lasts <= AHEAD_TIME) {
        s->ahead++;
        s->early += lasts;
    }
    if (!s->end || (int)(s->end - time) < 0) { /* it ran dry */
        s->end = time | 1;
    }
    /* The DSP has a clock of its own, and what came too late moves all that follows. By
     * this one alone nothing was left ahead after a while, and the sound had a gap about
     * twice a second [EMU] */
    left = ask_kernel(PLAY, 0, (u32)s, (u32)data);
    start = s->end;
    if (left) {
        start = time + left - lasts - SOUND_SPARE; /* in the past if it is late: so the next one comes sooner */
        s->end = time + left - lasts;
    }
    /* Tomb Raider writes blocks of a second while it loads. More than are queued it
     * must not write, or it does nothing else */
    for (ahead = (u32)s->ahead; ahead && (ahead + 2) * lasts > SOUND_QUEUE; ahead--) {
    }
    s->heard[s->next & 63].start = start;
    s->buffer[s->count].data = data;
    s->buffer[s->count++].start = s->next < ahead || (int)(s->heard[(s->next - ahead) & 63].start - time) < 0 ? time : s->heard[(s->next - ahead) & 63].start;
    s->heard[s->next++ & 63].length = lasts;
    s->end = (s->end + lasts) | 1;
    if (s->active.active && s->count == 1) { /* it waits for the end of the sound */
        ((void (*)(struct active *)) export(EUSER, 152))(&s->active);
    }
    stream_wait(s);
}

static u32 stream_new_for_games(u32 *callback)
{
    static const void *const active_table[] = { 0, 0, (void *)stream_delete_active, (void *)stream_cancel, (void *)stream_run, (void *)stream_error };
    static const void *const table[] = { 0, 0, (void *)stream_delete, (void *)stream_properties, (void *)stream_open, (void *)stream_max_volume, (void *)stream_volume, (void *)stream_set_volume, (void *)stream_priority, (void *)stream_write, (void *)stream_stop, (void *)stream_position };
    struct stream *s;
    for (s = streams; s < streams + 4 && s->used; s++) {
    }
    if (s == streams + 4) {
        ((void (*)(int)) export(EUSER, 630))(E_NO_MEMORY); /* User::Leave */
    }
    memset(s, 0, sizeof *s);
    s->table = table;
    s->used = 1;
    s->callback = callback;
    s->rate = 32000;
    s->step = 0x8000;
    s->channels = 1;
    s->ahead = AHEAD;
    s->volume = 9;
    s->timer = ask_kernel(NEW_TIMER, 0, 0, 0);
    s->active.table = active_table;
    s->active.stream = s;
    ((void (*)(struct active *)) export(EUSER, 13))(&s->active); /* CActiveScheduler::Add */
    return (u32)s;
}

/* Nano-Java's screen, keys, sound and menu on the N-Gage's Linux: nanojava GAME.jar
 * Files opens it with that. What games save is in nglinux/java on the card.
 * Nano-Java asks for what is here with the functions of src/pal/pal.h.
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <linux/soundcard.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "ngfonts.h"
#include "src/midp/midp.h"
#include "src/pal/pal.h"
#include "src/util/zip.h"
#include "src/vm/vm.h"

#define FOLDER "/card/nglinux/java"
#define W      176
#define H      208
#define RATE   16000
#define LOUD   5

#define TEXT   0xEEE
#define ACCENT 0xF70

/* lib.S */
extern const unsigned char classlib[], classlib_end[];

void ng_writable(int on); /* for src/midp/natives_storage.c, see build.sh */

static uint16_t screen[W * H] __attribute__((aligned(4)));
static int screen_fd = -1, keys_fd = -1, sound_fd = -1;
static int volume = 3;
static volatile sig_atomic_t was_away;
static char said[600]; /* the end of what was written to the console */

/* The card is mounted for reading only, but while something is written. */
void ng_writable(int on)
{
    if (mount("none", "/card", NULL, MS_REMOUNT | MS_NOATIME | (on ? 0 : MS_RDONLY), NULL)) {
        return; /* what is written fails then */
    }
}

/* --- time: it stands still while the menu is open or another program is in front --- */

static int64_t away, last_time;

static int64_t clock_ms(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

int64_t pal_time_ms(void)
{
    int64_t now = clock_ms();

    if (was_away) {
        was_away = 0;
        away += last_time ? now - last_time : 0;
    }
    last_time = now;
    return now - away;
}

int64_t pal_epoch_ms(void)
{
    struct timespec t;

    clock_gettime(CLOCK_REALTIME, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* --- screen --- */

static void show(int from, int to)
{
    if (from < to && (lseek(screen_fd, from * W * 2, SEEK_SET) < 0 || write(screen_fd, screen + from * W, (size_t)(to - from) * W * 2) < 0)) {
        return;
    }
}

void pal_screen_size(int *w, int *h)
{
    *w = W;
    *h = H;
}

#define WHITE 0xFFFF /* what nobody has drawn on */

/* The size of a game for smaller screens, which draws from the top left corner whatever
 * the screen's size is; W and H for the others. All is white behind it, and its lower and
 * right edges are not when it has filled its screen. */
static void game_size(const uint16_t *px, int h, int *game_w, int *game_h)
{
    static int had_w, had_h;
    int x, y, w = had_w, n;

    *game_w = W;
    *game_h = H;
    if (h != H) {
        return;
    }
    if (!w) {
        for (w = W; w && px[w - 1] == WHITE; w--) {
        }
        for (y = H; y && px[(y - 1) * W] == WHITE; y--) {
        }
        h = y;
        if (w < 90 || h < 60 || (w > W - 4 && h > H - 4)) {
            return;
        }
        for (y = n = 0; y < h; y++) {
            n += px[y * W + w - 1] != WHITE;
        }
        for (x = 0; x < w; x++) {
            n += px[(h - 1) * W + x] != WHITE;
        }
        if (n < (w + h) * 7 / 8) {
            return;
        }
    } else {
        h = had_h;
    }
    for (y = 0; y < H; y++) {
        for (x = y < h ? w : 0; x < W; x++) {
            if (px[y * W + x] != WHITE) {
                return;
            }
        }
    }
    *game_w = had_w = w;
    *game_h = had_h = h;
}

/* Two points at a time, red in the lowest bits there and in the highest here. Only
 * the lines that are new go to the display. A smaller game is in the middle, in black. */
void pal_present(const uint16_t *px, int w, int h)
{
    int y, x, first = H, last = 0, left, top, game_w, game_h;

    if (w != W || h > H) {
        return;
    }
    game_size(px, h, &game_w, &game_h);
    left = (W - game_w) / 4; /* pairs of points */
    top = (H - game_h) / 2;
    game_w = (game_w + 1) / 2;
    px -= top * W;
    for (y = 0; y < h; y++, px += W) {
        uint32_t *to = (uint32_t *)(void *)(screen + y * W), changed = 0;
        int inside = y >= top && y < top + game_h;

        for (x = 0; x < W / 2; x++) {
            uint32_t p = inside && x >= left && x < left + game_w ? ((const uint32_t *)(const void *)px)[x - left] : 0;

            p = (p & 0x001E001E) << 7 | (p >> 2 & 0x00F000F0) | (p >> 11 & 0x000F000F);
            changed |= p ^ to[x];
            to[x] = p;
        }
        if (changed) {
            first = y < first ? y : first;
            last = y + 1;
        }
    }
    show(first, last);
}

void pal_soft_labels(const char *left, const char *right) { (void)left, (void)right; } /* the canvas has them, too */

static void box(int y, int h, int color)
{
    int i;

    for (i = y * W; i < (y + h) * W; i++) {
        screen[i] = (uint16_t)color;
    }
}

static void text(int x, int y, int color, const char *s)
{
    int i, j;

    for (; *s && x + 6 <= W; s++, x += 6) {
        const unsigned char *g = ng_font_6x10 + (unsigned char)*s * 10;

        for (j = 0; j < 10; j++) {
            for (i = 0; i < 6; i++) {
                if (g[j] & 0x80 >> i) {
                    screen[(y + j) * W + x + i] = (uint16_t)color;
                }
            }
        }
    }
}

static void middle(int y, int color, const char *s)
{
    int n = (int)strlen(s) * 6;

    text(n < W ? (W - n) / 2 : 0, y, color, s);
}

/* --- sound --- */

/* The synthesizer of Nano-Java plays on 16 channels that a Nintendo DS has. These are
 * the channels. A step is how far a sample goes at RATE, with 16 bits behind the point. */
typedef struct Channel
{
    enum
    {
        NOTHING,
        WAVE,
        NOISE,
        CLIP
    } kind;
    const int8_t *wave;
    const int16_t *clip;
    uint32_t len, at, part, step;
    int volume;
    uint32_t random;
    int noise;
} Channel;

#define TICK    4                       /* ms from one change of notes to the next */
#define SAMPLES (RATE / 1000 * TICK)    /* in that time */
#define AHEAD   (RATE / 1000 * 2 * 120) /* bytes that wait to be heard, for when a game is slow */

static Channel channels[SYNTH_CHANNELS];

/* rate * 65536 / RATE, as 4.096 * rate */
static uint32_t step_of(uint32_t rate) { return rate * 4 + (uint32_t)((uint64_t)rate * 412316860u >> 32); }

static void ch_wave(int i, const int8_t *data, int len, uint32_t rate, int vol, int pan)
{
    Channel *c = channels + i;

    (void)pan;
    c->wave = data;
    c->len = (uint32_t)len;
    c->at = c->part = 0;
    c->step = step_of(rate);
    c->volume = vol;
    c->kind = WAVE;
}

static void ch_noise(int i, uint32_t rate, int vol, int pan)
{
    Channel *c = channels + i;

    (void)pan;
    c->at = c->part = 0;
    c->step = step_of(rate);
    c->volume = vol;
    c->random = 0x7FFF;
    c->kind = NOISE;
}

static void ch_clip(int i, const int16_t *data, uint32_t samples, uint32_t rate, int vol, int pan)
{
    Channel *c = channels + i;

    (void)pan;
    c->clip = data;
    c->len = samples;
    c->at = c->part = 0;
    c->step = step_of(rate);
    c->volume = vol;
    c->kind = CLIP;
}

static void ch_volume(int i, int vol, int pan) { channels[i].volume = ((void)pan, vol); }
static void ch_rate(int i, uint32_t rate) { channels[i].step = step_of(rate); }
static void ch_stop(int i) { channels[i].kind = NOTHING; }
static bool ch_active(int i) { return channels[i].kind != NOTHING; }

static const SynthHw hardware = { ch_wave, ch_noise, ch_clip, ch_volume, ch_rate, ch_stop, ch_active };

/* Adds a channel to SAMPLES samples. */
static void ch_add(Channel *c, int *to)
{
    uint32_t at = c->at, part = c->part;
    int i, v = c->volume;

    for (i = 0; i < SAMPLES; i++) {
        if (c->kind == WAVE) {
            to[i] += c->wave[at & (SYNTH_WAVE_LEN - 1)] * v * 2; /* 256 / 128 */
        } else if (c->kind == CLIP) {
            if (at >= c->len) {
                c->kind = NOTHING;
                break;
            }
            to[i] += c->clip[at] * v >> 7;
        } else {
            to[i] += c->noise * v >> 7;
        }
        part += c->step;
        if (c->kind == NOISE) {
            uint32_t n = part >> 16;

            for (; n; n--) {
                int bit = (int)(c->random & 1);

                c->random = c->random >> 1 ^ (bit ? 0x6000 : 0);
                c->noise = bit ? -0x7FFF : 0x7FFF;
            }
        } else {
            at += part >> 16;
        }
        part &= 0xFFFF;
    }
    c->at = at;
    c->part = part;
}

/* The next SAMPLES samples */
static void sound_next(short *to)
{
    int sum[SAMPLES], i;

    synth_tick(TICK);
    memset(sum, 0, sizeof sum);
    for (i = 0; i < SYNTH_CHANNELS; i++) {
        if (channels[i].kind != NOTHING) {
            ch_add(channels + i, sum);
        }
    }
    for (i = 0; i < SAMPLES; i++) {
        int s = sum[i] * volume >> 4; /* a few channels at once are not too loud then */

        to[i] = (short)(s > 32767 ? 32767 : s < -32768 ? -32768
                                                       : s);
    }
}

static int sound_busy(void)
{
    int i;

    for (i = 0; i < SYNTH_SLOTS; i++) {
        if (synth_playing(i)) {
            return 1;
        }
    }
    for (i = 0; i < SYNTH_CHANNELS; i++) {
        if (channels[i].kind != NOTHING) {
            return 1;
        }
    }
    return 0;
}

static void sound_close(void)
{
    if (sound_fd >= 0) {
        ioctl(sound_fd, SNDCTL_DSP_RESET, 0);
        close(sound_fd);
        sound_fd = -1;
    }
}

/* Called all the time. Without /dev/sound, which a ring tone can have, songs go on
 * unheard. */
static void sound_go_on(void)
{
    static int64_t heard, tried, unheard;
    short b[SAMPLES];
    int64_t now = pal_time_ms();
    int queued = 0;

    if (!sound_busy()) {
        if (sound_fd >= 0 && now - heard > 2000) {
            sound_close();
        }
        unheard = now;
        return;
    }
    if (sound_fd < 0 && volume && (!tried || now - tried > 1000)) {
        tried = now;
        sound_fd = open("/dev/sound", O_WRONLY);
    }
    if (sound_fd >= 0) {
        heard = unheard = now;
        if (ioctl(sound_fd, SNDCTL_DSP_GETODELAY, &queued)) {
            queued = 0;
        }
        for (; queued < AHEAD; queued += (int)sizeof b) {
            sound_next(b);
            if (write(sound_fd, b, sizeof b) < 0) {
                close(sound_fd);
                sound_fd = -1;
                break;
            }
        }
        return;
    }
    if (now - unheard > 1000) {
        unheard = now - 1000;
    }
    for (; now - unheard >= TICK; unheard += TICK) {
        sound_next(b);
    }
}

bool pal_audio_available(void) { return true; }
void pal_audio_song(int slot, const NjaEvent *ev, uint32_t n, uint32_t start_ms, int vol) { synth_song(slot, ev, n, start_ms, vol); }
void pal_audio_pcm(int slot, const int16_t *pcm, uint32_t samples, uint32_t rate, uint32_t start, int vol) { synth_pcm(slot, pcm, samples, rate, start, vol); }
void pal_audio_stop(int slot) { synth_stop(slot); }
void pal_audio_volume(int slot, int vol) { synth_volume(slot, vol); }

/* --- keys --- */

typedef struct Event
{
    unsigned int sec, usec;
    unsigned short type, code;
    int value;
} Event;

/* The next one, or 0 */
static int key_event(int *down)
{
    Event e;

    while (read(keys_fd, &e, sizeof e) == (ssize_t)sizeof e) {
        if (e.type == EV_KEY && e.value != 2) {
            *down = e.value;
            return e.code;
        }
    }
    return 0;
}

/* Linux's keys and MIDP's, which has Nokia's numbers for what is not on a number pad */
static const struct
{
    int key, code;
} keys[] = {
    { KEY_UP, -1 },
    { KEY_DOWN, -2 },
    { KEY_LEFT, -3 },
    { KEY_RIGHT, -4 },
    { KEY_ENTER, -5 },
    { KEY_F1, -6 },
    { KEY_F2, -7 },
    { KEY_0, '0' },
    { KEY_1, '1' },
    { KEY_2, '2' },
    { KEY_3, '3' },
    { KEY_4, '4' },
    { KEY_5, '5' },
    { KEY_6, '6' },
    { KEY_7, '7' },
    { KEY_8, '8' },
    { KEY_9, '9' },
    { KEY_NUMERIC_STAR, '*' },
    { KEY_NUMERIC_POUND, '#' },
};
#define KEYS ((int)(sizeof keys / sizeof keys[0]))

static unsigned int held;   /* a bit for each that the game has down */
static unsigned int let_go; /* and that it has to be told are not any more */

static void menu(void);

bool pal_poll_event(NjEvent *ev)
{
    int key, down, i;

    if (was_away) { /* keys were let go of meanwhile */
        let_go |= held;
        pal_time_ms();
    }
    for (;;) {
        if (let_go) {
            for (i = 0; !(let_go >> i & 1); i++) {
            }
            let_go &= ~(1u << i);
            held &= ~(1u << i);
            *ev = (NjEvent){ EV_KEY_UP, keys[i].code, 0 };
            return true;
        }
        key = key_event(&down);
        if (!key) {
            return false;
        }
        if (key == KEY_BACKSPACE && down) {
            menu();
            let_go |= held;
            continue;
        }
        for (i = 0; i < KEYS && keys[i].key != key; i++) {
        }
        if (i < KEYS && down != (int)(held >> i & 1)) {
            held ^= 1u << i;
            *ev = (NjEvent){ down ? EV_KEY_DOWN : EV_KEY_UP, keys[i].code, 0 };
            return true;
        }
    }
}

/* Until that time, a key, or until there has to be more sound */
void pal_wait(int64_t until_ms)
{
    struct pollfd p = { keys_fd, POLLIN, 0 };
    int64_t left = until_ms < 0 ? 1000 : until_ms - pal_time_ms();

    if (left > 0 && !let_go) {
        left = left > 1000 ? 1000 : left;
        poll(&p, 1, (int)(sound_busy() && left > 40 ? 40 : left));
    }
}

static int key_wait(void)
{
    int key, down;

    while (!(key = key_event(&down)) || !down) {
        struct pollfd p = { keys_fd, POLLIN, 0 };

        if (!key) {
            poll(&p, 1, -1);
        }
    }
    return key;
}

/* --- files --- */

const char *pal_data_dir(void) { return FOLDER; }

static void settings(int write_them)
{
    static int had;
    FILE *f;
    int n;

    if (write_them && volume == had) {
        return;
    }
    if (write_them) {
        ng_writable(1);
    }
    f = fopen(FOLDER "/settings.txt", write_them ? "wb" : "rb");
    if (f && write_them) {
        fprintf(f, "volume %d\n", volume);
    } else if (f && fscanf(f, "volume %d", &n) == 1 && n >= 0 && n <= LOUD) {
        volume = n;
    }
    if (f) {
        fclose(f);
    }
    if (write_them) {
        ng_writable(0);
    }
    had = volume;
}

/* --- what goes wrong, and the menu --- */

void pal_console_write(const char *s, int len)
{
    int n = (int)strlen(said), cut;

    if (write(1, s, (size_t)len) < 0) {
        return;
    }
    if (len >= (int)sizeof said) {
        s += len - (int)sizeof said + 1;
        len = (int)sizeof said - 1;
    }
    cut = n + len - (int)sizeof said + 1;
    if (cut > 0) {
        memmove(said, said + cut, (size_t)(n - cut));
        n -= cut;
    }
    memcpy(said + n, s, (size_t)len);
    said[n + len] = 0;
}

/* A page with a text, until a softkey is pressed */
static void page(const char *title, const char *s)
{
    int y = 20, n;

    sound_close();
    box(0, H, 0x111);
    middle(4, ACCENT, title);
    while (*s && y < H - 24) {
        char line[W / 6 + 1];

        for (n = 0; s[n] && s[n] != '\n' && n < W / 6 - 1; n++) {
            line[n] = s[n] == '\t' ? ' ' : s[n];
        }
        line[n] = 0;
        text(3, y, TEXT, line);
        s += n + (s[n] == '\n');
        y += 11;
    }
    text(W - 28, H - 12, TEXT, "Back");
    show(0, H);
    while ((n = key_wait()) != KEY_F2 && n != KEY_F1 && n != KEY_BACKSPACE && n != KEY_ENTER) {
    }
}

void pal_fatal(const char *msg)
{
    page("Java", msg);
    _exit(1);
}

#define MENU_TOP 70
#define MENU_H   66

static void menu(void)
{
    static const char *const names[] = { "Continue", "", "End" };
    static uint16_t under[W * MENU_H];
    char b[24];
    int at = 0, i, key;

    pal_time_ms();
    sound_close();
    memcpy(under, screen + MENU_TOP * W, sizeof under);
    for (;;) {
        box(MENU_TOP, MENU_H, 0x222);
        middle(MENU_TOP + 5, ACCENT, "Java");
        for (i = 0; i < 3; i++) {
            if (i == at) {
                box(MENU_TOP + 21 + i * 14, 13, 0x444);
            }
            snprintf(b, sizeof b, volume ? "< Volume %d >" : "< No sound >", volume);
            middle(MENU_TOP + 22 + i * 14, TEXT, i == 1 ? b : names[i]);
        }
        show(MENU_TOP, MENU_TOP + MENU_H);
        key = key_wait();
        if (key == KEY_UP || key == KEY_DOWN) {
            at = (at + (key == KEY_UP ? 2 : 1)) % 3;
        } else if (at == 1 && (key == KEY_LEFT || key == KEY_RIGHT)) {
            volume += key == KEY_LEFT ? -(volume > 0) : volume < LOUD;
        } else if (key == KEY_BACKSPACE || key == KEY_F2) {
            break;
        } else if (at != 1 && (key == KEY_ENTER || key == KEY_5 || key == KEY_F1)) {
            if (at == 2) {
                settings(1);
                _exit(0);
            }
            break;
        }
    }
    settings(1);
    memcpy(screen + MENU_TOP * W, under, sizeof under);
    show(MENU_TOP, MENU_TOP + MENU_H);
    was_away = 1; /* the game's time begins again where it was */
    pal_time_ms();
}

/* --- the program --- */

static void continued(int n)
{
    (void)n;
    was_away = 1;
}

static void look(void)
{
    midp_poll();
    sound_go_on();
}

/* KB that programs can have */
static int free_memory(void)
{
    char line[80];
    FILE *f = fopen("/proc/meminfo", "r");
    int kb = 0;

    while (f && fgets(line, sizeof line, f) && sscanf(line, "MemAvailable: %d", &kb) != 1) {
    }
    if (f) {
        fclose(f);
    }
    return kb;
}

/* What the file beside the game says about it, if there is one */
static void jad(const char *jar)
{
    static char text_of[8192];
    char path[512];
    FILE *f;
    int n = (int)strlen(jar);

    if (n < 4 || n >= (int)sizeof path) {
        return;
    }
    strcpy(path, jar);
    strcpy(path + n - 4, ".jad");
    f = fopen(path, "rb");
    if (f) {
        res_set_jad((const uint8_t *)text_of, (uint32_t)fread(text_of, 1, sizeof text_of, f));
        fclose(f);
    }
}

/* Java's objects get what is free but this, which is for classes, sounds and pictures
 * that are unpacked, for jit.c's code and for the telephone: KB */
#define RESERVE 1800
#define MOST    4096
#define LEAST   700

int main(int argc, char **argv)
{
    const char *args[] = { "-midlet", "" };
    int base, kb, code;
    Zip *game;
    VMOptions options = { 0, 4096, 256, false, false, false };

    heap_set_stack_base(&base);
    screen_fd = open("/dev/fb0", O_RDWR);
    keys_fd = open("/dev/input/event0", O_RDONLY | O_NONBLOCK);
    if (argc < 2 || screen_fd < 0 || keys_fd < 0) {
        fprintf(stderr, "usage: nanojava GAME.jar [KB for its objects]\n");
        return 1;
    }
    box(0, H, 0);
    middle(100, 0x999, "Loading...");
    show(0, H);
    signal(SIGCONT, continued);
    settings(0);
    if (access(FOLDER, F_OK)) {
        ng_writable(1);
        mkdir("/card/nglinux", 0777);
        mkdir(FOLDER, 0777);
        ng_writable(0);
    }

    kb = free_memory() - RESERVE;
    kb = kb > MOST ? MOST : kb;
    kb = argc > 2 ? atoi(argv[2]) : kb;
    if (kb < LEAST) {
        pal_fatal("There is not enough memory.\nEnd other programs first:\nhold the menu key.");
    }
    printf("nanojava: %d KB for the game\n", kb);
    fflush(stdout);
    options.heap_size = (size_t)kb << 10;
    vm_init(&options);
    midp_init();
    synth_init(&hardware);
    res_set_system(zip_open_mem(classlib, (uint32_t)(classlib_end - classlib)));
    game = zip_open_file(argv[1]);
    if (!game) {
        pal_fatal("This is not a Java game, or\nthe file is damaged.");
    }
    res_add_app_zip(game);
    jad(argv[1]);
    if (!vm_boot(args, 2)) {
        page("Java", said[0] ? said : "The game does not start.");
        return 1;
    }
    vm_poll_hook = look;
    code = vm_run();
    sound_close();
    if (code || vm.uncaught) {
        page("The game has ended", said);
    }
    _exit(code);
}

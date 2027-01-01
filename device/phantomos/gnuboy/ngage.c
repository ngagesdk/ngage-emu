/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * gnuboy's screen, keys, sound and menu on the N-Gage's Linux: gnuboy ROM
 * Saves and states are in nglinux/gnuboy on the card, under the ROM's name.
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <linux/soundcard.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "defs.h"

#include "cable.h"
#include "cpu.h"
#include "emu.h"
#include "fb.h"
#include "hw.h"
#include "lcd.h"
#include "loader.h"
#include "mem.h"
#include "ngfonts.h"
#include "pcm.h"
#include "rc.h"
#include "regs.h"
#include "rtc.h"
#include "save.h"
#include "sgb.h"
#include "sound.h"
#include "sys.h"

#define FOLDER "/card/nglinux/gnuboy"
#define W      176
#define H      208
#define TOP    32    /* of the picture, 160 x 144 */
#define FRAME  16743 /* microseconds */
#define RATE   16000
#define LOUD   5

#define TEXT   0xEEE
#define DIM    0x999
#define ACCENT 0xF70

struct fb fb;
struct pcm pcm;
int debug_trace;

void debug_disassemble(addr a, int c);
void rtc_save(void); /* loader.c */

static un16 screen[W * H] __attribute__((aligned(4)));
static byte samples[RATE / 50];
static int screen_fd = -1, keys_fd = -1, sound_fd = -1;
static int sound_lost; /* a ring tone has taken /dev/sound */
static int volume = 3, palette, border = 1;
static char save_file[256];
static volatile sig_atomic_t was_away;

/* The card is mounted for reading only, but while something is written. */
static void writable(int on)
{
    if (mount("none", "/card", NULL, MS_REMOUNT | MS_NOATIME | (on ? 0 : MS_RDONLY), NULL)) {
        return; /* what is written fails then, or a game has a file open there */
    }
}

/* --- what gnuboy wants from its system --- */

void debug_disassemble(addr a, int c)
{
    (void)a, (void)c;
}

void vid_begin(void) {}
void vid_end(void) {}
void doevents(void) {}
void vid_settitle(char *t) { (void)t; }
void vid_setpal(int i, int r, int g, int b) { (void)i, (void)r, (void)g, (void)b; }
void sys_sanitize(char *s) { (void)s; }
void sys_sleep(int us) { (void)us; }
void *sys_timer(void);
void *sys_timer(void) { return NULL; }
int sys_elapsed(struct timeval *t) { return (void)t, 0; }

void sys_checkdir(char *path, int wr)
{
    (void)wr;
    mkdir(path, 0777);
}

/* Sends what there is of the sound. */
int pcm_submit(void)
{
    short b[sizeof samples];
    int i;

    for (i = 0; i < pcm.pos; i++) {
        b[i] = (short)((samples[i] - 128) * volume * 48);
    }
    if (sound_fd >= 0 && pcm.pos) {
        if (write(sound_fd, b, (size_t)pcm.pos * 2) < 0) {
            close(sound_fd);
            sound_fd = -1;
            sound_lost = 1;
        }
    }
    pcm.pos = 0;
    return sound_fd >= 0;
}

/* --- screen --- */

static void show(int from, int to)
{
    if (lseek(screen_fd, from * W * 2, SEEK_SET) < 0 || write(screen_fd, screen + from * W, (size_t)(to - from) * W * 2) < 0) {
        return;
    }
}

static void box(int y, int h, int color)
{
    int i;

    for (i = y * W; i < (y + h) * W; i++) {
        screen[i] = (un16)color;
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
                    screen[(y + j) * W + x + i] = (un16)color;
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

/* What is around the picture: a game's border for the Super Game Boy, or nothing */
static void around(void)
{
    int y;

    if (border && sgb_borders()) {
        sgb_draw(screen);
    } else {
        box(0, TOP, 0);
        box(TOP + 144, H - TOP - 144, 0);
        for (y = TOP; y < TOP + 144; y++) {
            memset(screen + y * W, 0, 8 * 2);
            memset(screen + y * W + W - 8, 0, 8 * 2);
        }
    }
    show(0, H);
}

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

static int pad_key(int code)
{
    switch (code) {
    case KEY_UP:
        return PAD_UP;
    case KEY_DOWN:
        return PAD_DOWN;
    case KEY_LEFT:
        return PAD_LEFT;
    case KEY_RIGHT:
        return PAD_RIGHT;
    case KEY_5:
    case KEY_ENTER:
        return PAD_A;
    case KEY_7:
        return PAD_B;
    case KEY_F1:
        return PAD_SELECT;
    case KEY_F2:
        return PAD_START;
    }
    return 0;
}

/* --- time --- */

static long long now(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000ll + t.tv_nsec / 1000;
}

static void wait_us(int us)
{
    struct timespec t = { us / 1000000, us % 1000000 * 1000 };

    if (us > 0) {
        nanosleep(&t, NULL);
    }
}

static void sound_open(void)
{
    if (sound_fd < 0 && volume) {
        sound_fd = open("/dev/sound", O_WRONLY);
    }
}

static void sound_close(void)
{
    if (sound_fd >= 0) {
        ioctl(sound_fd, SNDCTL_DSP_RESET, 0);
        close(sound_fd);
        sound_fd = -1;
    }
}

/* Waits until it is time for the next frame, and says whether its picture can be
 * drawn: the sound tells it, or the clock without sound. */
#define AHEAD (RATE * 2 * 19 / 100) /* bytes of sound that wait to be heard */

static int pace(int start)
{
    static long long due;
    static int left_out;
    int late, queued = 0; /* microseconds */

    if (start) {
        due = now();
        left_out = 0;
        if (sound_fd >= 0) {
            static const short silence[AHEAD / 2];

            if (write(sound_fd, silence, sizeof silence) < 0) {
                sound_close();
            }
        }
        return 1;
    }
    if (sound_lost && ++sound_lost > 60) { /* about every second */
        sound_lost = 1;
        sound_open();
        if (sound_fd >= 0 || !volume) {
            sound_lost = 0;
            return pace(1);
        }
    }
    if (sound_fd >= 0 && !ioctl(sound_fd, SNDCTL_DSP_GETODELAY, &queued)) {
        late = (AHEAD - queued) * 125 / 4;
    } else {
        due += FRAME;
        late = (int)(now() - due);
        if (late > 200000) { /* it stood still */
            due = now();
            late = 0;
        }
    }
    if (cable_linked() && late < 0) {
        long long until = now() - late;

        while (cable_linked() && (late = (int)(now() - until)) < 0) {
            cable_wait(-late);
        }
        late = 0;
    }
    wait_us(-late);
    if (late > FRAME && left_out < 4) {
        left_out++;
        return 0;
    }
    left_out = 0;
    return 1;
}

/* --- saves --- */

/* The menu ends a program without asking it, so the save is written as soon as the game
 * is done with it, and to another file first. */
static void keep_save(int last)
{
    static unsigned int written, frames;
    static int was_open, first = 1;
    unsigned int sum = 0, n, i;
    const un32 *p = (const un32 *)ram.sbank;
    char part[sizeof save_file + 4];
    FILE *f;

    if (!mbc.batt || !ram.loaded) {
        return;
    }
    n = (unsigned int)mbc.ramsize * 8192;
    frames++;
    if (!first && !last && !(was_open && !mbc.enableram) && frames < 600) {
        was_open |= mbc.enableram;
        return;
    }
    frames = 0;
    was_open = mbc.enableram;
    for (i = 0; i < n / 4; i++) {
        sum = (sum << 5 | sum >> 27) + p[i];
    }
    if (first || sum == written) {
        first = 0;
        written = sum;
        if (last && rtc.batt) {
            writable(1);
            rtc_save();
            writable(0);
        }
        return;
    }
    snprintf(part, sizeof part, "%s.new", save_file);
    writable(1);
    f = fopen(part, "wb");
    if (f) {
        i = fwrite(p, 1, n, f) == n && !fflush(f) && !fsync(fileno(f));
        if (!fclose(f) && i && !rename(part, save_file)) {
            written = sum;
        } else {
            remove(part);
        }
        rtc_save();
    }
    writable(0);
}

/* --- settings --- */

/* gnuboy keeps its own in tables. */
static void *setting(rcvar_t *v, const char *name)
{
    while (v->name && strcmp(v->name, name)) {
        v++;
    }
    return v->mem;
}

/* The four shades of the first Game Boy, light to dark, 0xRRGGBB */
static const struct
{
    const char *name;
    int color[4];
} palettes[] = {
    { "Green", { 0x9BBC0F, 0x8BAC0F, 0x306230, 0x0F380F } },
    { "Pale green", { 0xE0F8D0, 0x88C070, 0x346856, 0x081820 } },
    { "Grey", { 0xFFFFFF, 0xAAAAAA, 0x555555, 0x000000 } },
    { "Amber", { 0xFFE0A0, 0xE8A030, 0x90500C, 0x301400 } },
    { "Blue", { 0xE0F0FF, 0x80B0E8, 0x3058A0, 0x081838 } },
};
#define PALETTES ((int)(sizeof palettes / sizeof palettes[0]))

static void use_palette(void)
{
    static const char *const names[] = { "dmg_bgp", "dmg_wndp", "dmg_obp0", "dmg_obp1" };
    extern rcvar_t lcd_exports[];
    int i, j;

    for (i = 0; i < 4; i++) {
        int *to = setting(lcd_exports, names[i]);

        for (j = 0; j < 4; j++) { /* gnuboy has red in the lowest bits */
            int c = palettes[palette].color[j];

            to[j] = (c & 0xFF) << 16 | (c & 0xFF00) | c >> 16;
        }
    }
    pal_dirty();
}

static void settings(int write_them)
{
    static int had_volume, had_palette, had_border;
    char name[24];
    FILE *f;
    int n;

    if (write_them && volume == had_volume && palette == had_palette && border == had_border) {
        return;
    }
    if (write_them) {
        writable(1);
    }
    f = fopen(FOLDER "/settings.txt", write_them ? "wb" : "rb");
    if (f && write_them) {
        fprintf(f, "volume %d\npalette %d\nborder %d\n", volume, palette, border);
    }
    while (f && !write_them && fscanf(f, "%23s %d", name, &n) == 2) {
        if (!strcmp(name, "volume") && n >= 0 && n <= LOUD) {
            volume = n;
        } else if (!strcmp(name, "palette") && n >= 0 && n < PALETTES) {
            palette = n;
        } else if (!strcmp(name, "border")) {
            border = n != 0;
        }
    }
    if (f) {
        fclose(f);
    }
    if (write_them) {
        writable(0);
    }
    had_volume = volume;
    had_palette = palette;
    had_border = border;
}

/* --- menu --- */

static void leave(int code)
{
    keep_save(1);
    sound_close();
    _exit(code);
}

void die(char *fmt, ...)
{
    char b[120];
    va_list ap;
    int i, down;

    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    sound_close();
    box(0, H, 0x111);
    middle(4, TEXT, "GNUBoy");
    for (i = 0; i * 29 < (int)strlen(b); i++) {
        char line[30];

        snprintf(line, sizeof line, "%s", b + i * 29);
        line[strcspn(line, "\n")] = 0;
        text(1, 30 + i * 12, TEXT, line);
    }
    text(W - 26, H - 12, TEXT, "Back");
    show(0, H);
    for (;;) {
        i = key_event(&down);
        if (i && down && !pad_key(i)) {
            break;
        }
        if (i == KEY_F2 && down) {
            break;
        }
        if (!i) {
            wait_us(30000);
        }
    }
    _exit(0);
}

/* --- the link cable's pages: cable.c --- */

/* 1 and 2: the softkeys, or select and C; 3 and 4: up and down; 0: none of them within ms */
int cable_key(int ms)
{
    int key, down;

    do {
        while ((key = key_event(&down))) {
            if (pad_key(key)) {
                pad_set((byte)pad_key(key), down);
            }
            if (down) {
                switch (key) {
                case KEY_F1:
                case KEY_ENTER:
                case KEY_5:
                    return 1;
                case KEY_F2:
                case KEY_BACKSPACE:
                    return 2;
                case KEY_UP:
                    return 3;
                case KEY_DOWN:
                    return 4;
                }
            }
        }
        if (ms) {
            wait_us(30000);
            ms -= ms > 30 ? 30 : ms > 0 ? ms
                                        : 0;
        }
    } while (ms);
    return 0;
}

/* Some lines, one of them marked unless at is -1, and the softkeys; then a key. Without a
 * title the game comes back. */
int cable_page(const char *title, const char *const *line, int lines, int at, const char *left, const char *right, int ms)
{
    int i, top = at > 7 ? at - 7 : 0;

    if (!title) {
        hw.pad = 0;
        pad_refresh();
        around();
        sound_open();
        pace(1);
        return 0;
    }
    sound_close();
    box(TOP, 144, 0x222);
    middle(TOP + 6, ACCENT, title);
    for (i = top; i < lines && i < top + 8; i++) {
        int y = TOP + 24 + (i - top) * 13;

        if (i == at) {
            box(y, 13, 0x444);
        }
        middle(y + 1, TEXT, line[i]);
    }
    text(12, TOP + 131, DIM, left);
    text(W - 12 - 6 * (int)strlen(right), TOP + 131, DIM, right);
    show(TOP, TOP + 144);
    return ms ? cable_key(ms) : 0;
}

/* Without the Game Boy's own program at 0, as loader.c has it before the reset; unless
 * that is said again, the first 4 KB are slow to read. */
static void restart(void)
{
    emu_reset();
    REG(RI_BOOT) = 0xff;
    mem_updatemap();
    sgb_reset();
}

static void menu(void)
{
    static const char *const names[] = { "Continue", "Save this moment", "Go back to it", "Volume", "Colours", "Border", "Link cable", "Start again", "End" };
    enum
    {
        CONTINUE,
        SAVE,
        LOAD,
        VOLUME,
        PALETTE,
        BORDER,
        CABLE,
        RESET,
        END,
        ITEMS
    };
    char b[32], state[sizeof save_file + 4];
    int at = 0, i, key = 0, down, sure = 0;
    struct stat st;

    sound_close();
    keep_save(1);
    snprintf(state, sizeof state, "%.*s.000", (int)strlen(save_file) - 4, save_file);
    for (;;) {
        box(TOP, 144, 0x222);
        middle(TOP + 6, ACCENT, sure ? "Are you sure?" : "GNUBoy");
        for (i = 0; i < ITEMS; i++) {
            if (i == at) {
                box(TOP + 22 + i * 13, 13, 0x444);
            }
            snprintf(b, sizeof b, "%s", i == VOLUME ? "< No sound >" : names[i]);
            if (i == VOLUME && volume) {
                snprintf(b, sizeof b, "< Volume %d >", volume);
            } else if (i == PALETTE) {
                snprintf(b, sizeof b, "< %s >", hw.cgb ? "the game's own" : palettes[palette].name);
            } else if (i == BORDER) {
                snprintf(b, sizeof b, !sgb_borders() ? "The game has no border" : border ? "< Border %d of %d >"
                                                                                         : "< No border >",
                         sgb_border() + 1, sgb_borders());
            }
            if (i == CABLE && cable_linked()) {
                snprintf(b, sizeof b, "Unplug %.20s", cable_name());
            }
            middle(TOP + 23 + i * 13, (i == CABLE && !cable_name()) || (i == LOAD && stat(state, &st)) || (i == PALETTE && hw.cgb) || (i == BORDER && !sgb_borders()) ? 0x777 : TEXT, b);
        }
        show(TOP, TOP + 144);
        while (!(key = key_event(&down)) || !down) {
            wait_us(key ? 0 : 30000);
        }
        if (key == KEY_UP || key == KEY_DOWN) {
            at = (at + (key == KEY_UP ? ITEMS - 1 : 1)) % ITEMS;
            sure = 0;
        } else if (at == VOLUME && (key == KEY_LEFT || key == KEY_RIGHT)) {
            volume += key == KEY_LEFT ? -(volume > 0) : volume < LOUD;
        } else if (at == PALETTE && (key == KEY_LEFT || key == KEY_RIGHT) && !hw.cgb) {
            palette = (palette + (key == KEY_LEFT ? PALETTES - 1 : 1)) % PALETTES;
            use_palette();
        } else if (at == BORDER && (key == KEY_LEFT || key == KEY_RIGHT) && sgb_borders()) {
            /* from no border over each of them and back */
            i = ((border ? sgb_border() + 1 : 0) + (key == KEY_LEFT ? sgb_borders() : 1)) % (sgb_borders() + 1);
            border = i > 0;
            sgb_choose(i - 1);
            around();
        } else if (key == KEY_BACKSPACE || key == KEY_F2) {
            break;
        } else if (key == KEY_ENTER || key == KEY_5 || key == KEY_F1) {
            if (at == END) {
                settings(1);
                leave(0);
            }
            if (at == LOAD && stat(state, &st)) {
                continue;
            }
            if ((at == LOAD || at == RESET) && !sure) {
                sure = 1;
                continue;
            }
            if (at == CABLE) {
                if (!cable_name()) {
                    continue;
                }
                cable_menu();
            } else if (at == SAVE) {
                writable(1);
                state_save(0);
                writable(0);
            } else if (at == LOAD) {
                state_load(0);
            } else if (at == RESET) {
                restart();
            }
            if (at != VOLUME && at != PALETTE && at != BORDER) {
                break;
            }
        }
    }
    settings(1);
    hw.pad = 0;
    pad_refresh();
    around();
    sound_open();
    pace(1);
}

/* --- the program --- */

static void continued(int n)
{
    (void)n;
    was_away = 1;
}

/* So many cycles, with a look at the cable after each line */
static void go(int cycles)
{
    if (!cable_linked()) {
        cpu_emulate(cycles);
        return;
    }
    for (; cycles > 0; cycles -= 228) {
        cpu_emulate(228);
        cable_run(228);
    }
}

static void line(void)
{
    int cycles = cpu.lcdc;

    cpu_emulate(cycles);
    if (cable_linked()) {
        cable_run(cycles);
    }
}

static void frame(int draw)
{
    int x, y;

    fb.enabled = draw;
    go(2280);
    while (R_LY > 0 && R_LY < 144) {
        line();
    }
    if (sgb_frame()) {
        around();
    }
    if (draw && sgb_mask() != SGB_FREEZE) {
        if (sgb_mask()) { /* what is in the video memory then is data */
            for (y = TOP; y < TOP + 144; y++) {
                for (x = 8; x < W - 8; x++) {
                    screen[y * W + x] = 0;
                }
            }
        }
        show(TOP, TOP + 144);
    }
    rtc_tick();
    sound_mix();
    pcm_submit();
    if (!(R_LCDC & 0x80)) {
        go(32832);
    }
    while (R_LY > 0) {
        line();
    }
}

int main(int argc, char **argv)
{
    extern rcvar_t loader_exports[];
    const char *name = argc > 1 ? strrchr(argv[1], '/') : NULL;
    int draw = 1, key, down;

    screen_fd = open("/dev/fb0", O_RDWR);
    keys_fd = open("/dev/input/event0", O_RDONLY | O_NONBLOCK);
    if (argc < 2 || screen_fd < 0 || keys_fd < 0) {
        fprintf(stderr, "usage: gnuboy ROM\n");
        return 1;
    }
    name = name ? name + 1 : argv[1];
    snprintf(save_file, sizeof save_file - 4, FOLDER "/%s", name);
    if (strrchr(save_file, '.') > strrchr(save_file, '/')) {
        *strrchr(save_file, '.') = 0;
    }
    strcat(save_file, ".sav"); /* as loader_init has it */

    box(0, H, 0);
    middle(100, DIM, "Loading...");
    show(0, H);

    fb.ptr = (byte *)screen;
    fb.w = W;
    fb.h = H;
    fb.pelsize = 2;
    fb.pitch = W * 2;
    fb.cc[0].r = fb.cc[1].r = fb.cc[2].r = 4;
    fb.cc[0].l = 8;
    fb.cc[1].l = 4;
    fb.enabled = 1;
    pcm.hz = RATE;
    pcm.len = sizeof samples;
    pcm.buf = samples;

    *(char **)setting(loader_exports, "savedir") = FOLDER;
    settings(0);
    writable(1);
    mkdir("/card/nglinux", 0777);
    key = loader_init(argv[1]); /* makes the folder, too */
    writable(0);
    if (key) {
        die("This is not a Game Boy game that gnuboy can play: %s", loader_get_error() ? loader_get_error() : "the file cannot be read");
    }
    restart();
    use_palette();
    keep_save(0);
    signal(SIGCONT, continued);
    around();
    sound_open();
    pace(1);
    for (;;) {
        frame(draw);
        keep_save(0);
        cable_look();
        while ((key = key_event(&down))) {
            if (pad_key(key)) {
                pad_set((byte)pad_key(key), down);
            } else if (key == KEY_BACKSPACE && down) {
                menu();
            } else if (key == KEY_NUMERIC_STAR && down && sgb_borders()) { /* the next border */
                sgb_choose(border ? (sgb_border() + 1) % sgb_borders() : sgb_border());
                border = 1;
                around();
            }
        }
        if (was_away) { /* keys were let go of meanwhile */
            was_away = 0;
            hw.pad = 0;
            pad_refresh();
            pace(1);
        }
        draw = pace(0);
    }
}

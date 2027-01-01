/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Compares cpu.S and lcd.S with gnuboy's own C, on the N-Gage or in ngage-emu: random
 * programs run from the same state in both, then all of the Game Boy and its picture
 * have to be the same. gbtest.txt on the card has the result.
 * gbtest [SEED [ROUNDS]], or the seed at the end of its name: gbtest7
 */
#include <fcntl.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <time.h>
#include <unistd.h>

#include "defs.h"

#include "cpu.h"
#include "cpuregs.h"
#include "emu.h"
#include "fb.h"
#include "hw.h"
#include "lcd.h"
#include "mem.h"
#include "pcm.h"
#include "regs.h"
#include "rtc.h"
#include "sound.h"
#include "sys.h"

/* cable.c's, which has to have the menu */
void cable_control(int value);
int cable_linked(void);
void cable_control(int value) { R_SC = (byte)value; }
int cable_linked(void) { return 1; }

int cpu_emulate_c(int cycles);
void bg_scan_c(void);
void refresh_2(void *to, byte *from, void *palette, int n);
extern byte patpix[4096][8][8], patdirty[1024], anydirty, *vdest;
extern int window_line;

struct fb fb;
struct pcm pcm;
int debug_trace;
static un16 screen[160 * 144] __attribute__((aligned(4)));
static byte sound[4096];
static jmp_buf out;
static int log_fd;

void die(char *fmt, ...)
{
    (void)fmt;
    longjmp(out, 1);
}

void debug_disassemble(addr a, int c) { (void)a, (void)c; }
void vid_begin(void) {}
void vid_end(void) {}
void doevents(void) {}
void vid_settitle(char *t) { (void)t; }
void vid_setpal(int i, int r, int g, int b) { (void)i, (void)r, (void)g, (void)b; }
void sys_sanitize(char *s) { (void)s; }
void sys_sleep(int us) { (void)us; }
void sys_checkdir(char *path, int wr) { (void)path, (void)wr; }
void *sys_timer(void);
void *sys_timer(void) { return NULL; }
int sys_elapsed(struct timeval *t) { return (void)t, 0; }
int pcm_submit(void) { return pcm.pos = 0, 1; }

static void say(const char *fmt, ...)
{
    char b[200];
    va_list ap;
    int n;

    va_start(ap, fmt);
    n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (write(log_fd, b, (size_t)n) < 0 || fsync(log_fd)) {
        exit(1);
    }
}

static unsigned int seed;

static unsigned int any(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

/* Everything that a program can change */
static const struct
{
    const char *name;
    void *p;
    unsigned int n;
} parts[] = {
    { "cpu", &cpu, sizeof cpu },
    { "ram", &ram, sizeof ram },
    { "lcd", &lcd, sizeof lcd },
    { "hw", &hw, sizeof hw },
    { "mbc", &mbc, sizeof mbc },
    { "rtc", &rtc, sizeof rtc },
    { "snd", &snd, sizeof snd },
    { "patdirty", patdirty, sizeof patdirty },
    { "anydirty", &anydirty, 1 },
    { "scan", &scan, offsetof(struct scan, vs) }, /* gnuboy leaves anything in vs */
    { "scan's end", &scan.ns, sizeof scan - offsetof(struct scan, ns) },
    { "vdest", &vdest, sizeof vdest },
    { "window_line", &window_line, sizeof window_line },
    { "screen", screen, sizeof screen },
    { "sound", sound, sizeof sound },
};
#define PARTS ((int)(sizeof parts / sizeof parts[0]))
#define ALL   (sizeof cpu + sizeof ram + sizeof lcd + sizeof hw + sizeof mbc + sizeof rtc + sizeof snd + sizeof patdirty + 1 + sizeof scan + sizeof vdest + sizeof window_line + sizeof screen + sizeof sound + 32768)

static byte before[ALL], after[ALL];

static void copy(byte *to, int back)
{
    int i;

    for (i = 0; i < PARTS; i++) {
        back ? memcpy(parts[i].p, to, parts[i].n) : memcpy(to, parts[i].p, parts[i].n);
        to += parts[i].n;
    }
    back ? memcpy(ram.sbank, to, 32768) : memcpy(to, ram.sbank, 32768);
}

static int compare(const byte *with, int loud)
{
    unsigned int j;
    int i, bad = 0;

    for (i = 0; i < PARTS; i++) {
        const byte *p = parts[i].p;

        for (j = 0; j < parts[i].n && p[j] == with[j]; j++) {
        }
        if (j < parts[i].n) {
            loud ? say("%s differs at %u: %02x, not %02x\n", parts[i].name, j, p[j], with[j]) : (void)0;
            bad = 1;
        }
        with += parts[i].n;
    }
    if (memcmp(ram.sbank, with, 32768)) {
        loud ? say("the card's RAM differs\n") : (void)0;
        bad = 1;
    }
    return bad;
}

/* A program: mostly any instruction, but not the ones that do not exist */
static byte code(void)
{
    static const byte no[] = { 0xd3, 0xdb, 0xdd, 0xe3, 0xe4, 0xeb, 0xec, 0xed, 0xf4, 0xfc, 0xfd };
    byte b = (byte)(any() >> 9);

    return memchr(no, b, sizeof no) ? 0 : b;
}

static void fill(byte *p, int n, int kind)
{
    for (; n; n--) {
        *p++ = kind ? code() : (byte)(any() >> 7);
    }
}

/* As after the Game Boy's own program at 0, which loader.c does without, too */
static void start(void)
{
    emu_reset();
    REG(RI_BOOT) = 0xff;
    mem_updatemap();
}

/* n cycles from what is in "before" on, in both; 1 if they differ */
static int both(int n, int loud)
{
    int r1 = 0, r2 = 0, died1, died2;

    copy(before, 1);
    pcm.pos = 0;
    if (!(died1 = setjmp(out))) {
        r1 = cpu_emulate_c(n);
    }
    copy(after, 0);
    copy(before, 1);
    pcm.pos = 0;
    if (!(died2 = setjmp(out))) {
        r2 = cpu_emulate(n);
    }
    if (r1 != r2 || died1 != died2 || compare(after, loud)) {
        if (loud) {
            say("%d cycles: %d and %d, died %d %d\n", n, r1, r2, died1, died2);
        }
        return 1;
    }
    return 0;
}

static void show(const char *what)
{
    const byte *p = mbc.rmap[PC >> 12];
    int j;

    say("%s: PC %04x SP %04x AF %04x BC %04x DE %04x HL %04x lcdc %d tim %d TAC %d speed %d IME %d %d IE %02x IF %02x\n", what, PC, SP, AF, BC, DE, HL, cpu.lcdc, cpu.tim, R_TAC, cpu.speed, IME, IMA, R_IE, R_IF);
    for (j = 0; p && j < 8; j += 4) {
        say(" %02x %02x %02x %02x\n", p[PC + j], p[PC + j + 1], p[PC + j + 2], p[PC + j + 3]);
    }
}

static int instructions(int rounds)
{
    static const int long_ones[] = { 1, 3, 20, 100, 500, 5000, 20000 };
    int i, j, n;

    for (i = 0; i < rounds; i++) {
        if (i % 64 == 0) {
            fill(rom.bank[0], 16384 * 8, 1);
            hw.cgb = any() >> 5 & 1;
            mbc.type = (any() >> 5 & 1) ? MBC_MBC5 : MBC_MBC1;
            start();
            fill(ram.ibank[0], sizeof ram.ibank, 1);
            fill(ram.sbank[0], 32768, 1);
            fill(lcd.vbank[0], sizeof lcd.vbank, i >> 6 & 1);
            fill(lcd.oam.mem, sizeof lcd.oam.mem, 0);
            fill(lcd.pal, sizeof lcd.pal, 0);
            vram_dirty();
            pal_dirty();
        }
        cpu.halt = 0;
        cpu.speed = hw.cgb && (any() >> 6 & 3) == 0;
        AF = any() & 0xfff0;
        BC = any() >> 3;
        DE = any() >> 5;
        HL = any() >> 7;
        SP = any() >> 4;
        j = any() >> 4 & 7;
        PC = any() >> 8;
        if (j < 5) { /* where games are, not in the upper RAM */
            PC &= 0x7fff;
            SP = j & 1 ? 0xff80 + (any() >> 6 & 0x7e) : 0xc000 + (SP & 0x1fff);
        }
        if (j < 3) {
            HL = 0x8000 + (HL & 0x7fff);
            DE = 0xc000 + (DE & 0x1fff);
        }
        cpu.ima = cpu.ime = any() >> 5 & 1;
        R_IE = any() >> 5 & 0x1f;
        R_IF = any() >> 6 & 0x1f & any() >> 8;
        R_TAC = any() >> 6 & 7;
        R_TIMA = any() >> 9;
        R_TMA = any() >> 9;
        R_LCDC |= 0x80 * !(any() >> 7 & 7);
        n = long_ones[any() >> 5 & 7 ? any() % 5 : any() % 7];
        pcm.pos = 0;
        vram_dirty(); /* patpix is not put back */

        copy(before, 0);
        if (both(n, 1)) {
            for (j = 1; j < n && !both(j, 0); j++) { /* where it begins */
            }
            say("round %d, from cycle %d on\n", i, j);
            copy(before, 1);
            if (j > 1 && !setjmp(out)) {
                cpu_emulate_c(j - 1);
            }
            show("before");
            both(j, 1);
            show("cpu.S");
            copy(after, 1);
            show("C");
            return 1;
        }
    }
    say("%d programs are the same\n", rounds);
    return 0;
}

/* --- the picture --- */

static void tiles_c(byte to[4096][8][8]) /* as updatepatpix in lcd.c */
{
    int i, j, k;

    for (i = 0; i < 896; i++) {
        i = i == 384 ? 512 : i;
        for (j = 0; j < 8; j++) {
            const byte *v = lcd.vbank[0] + (i << 4 | j << 1);

            for (k = 0; k < 8; k++) {
                byte c = (byte)((v[0] >> k & 1) | (v[1] >> k & 1) << 1);

                to[i + 1024][j][k] = to[i][j][7 - k] = c;
                to[i + 3072][7 - j][k] = to[i + 2048][7 - j][7 - k] = c;
            }
        }
    }
}

static int pictures(int rounds)
{
    static byte want[4096][8][8];
    static un16 line[164], palette[64];
    int i, j, k;

    fill(lcd.vbank[0], sizeof lcd.vbank, 0);
    memset(patpix, 0, sizeof patpix);
    vram_dirty();
    updatepatpix();
    tiles_c(want);
    if (memcmp(want, patpix, sizeof want) || anydirty) {
        say("updatepatpix differs\n");
        return 1;
    }
    for (i = 0; i < 200; i++) {
        vram_write((int)(any() >> 6 & 0x1fff), (byte)any());
        updatepatpix();
    }
    tiles_c(want);
    if (memcmp(want, patpix, sizeof want)) {
        say("updatepatpix differs for single tiles\n");
        return 1;
    }
    for (i = 0; i < rounds; i++) {
        fill((byte *)palette, sizeof palette, 0);
        for (j = 0; j < 64; j++) {
            scan.bg[j] = any() >> 6 & 4095;
        }
        scan.u = any() >> 6 & 7;
        scan.v = any() >> 6 & 7;
        scan.wx = i % 171 - 7;
        scan.wx = scan.wx > 160 ? 160 : scan.wx;
        memset(scan.buf, 0xee, sizeof scan.buf);
        bg_scan();
        for (j = 0; j < scan.wx; j++) {
            k = scan.u + j;
            if (scan.buf[j] != patpix[scan.bg[k >> 3]][scan.v][k & 7]) {
                say("bg_scan differs, U %d WX %d at %d\n", scan.u, scan.wx, j);
                return 1;
            }
        }
        for (j = 1; j < 64; j += 2) {
            scan.bg[j] = (any() >> 6 & 7) << 2;
        }
        bg_scan_color();
        for (j = 0; j < scan.wx; j++) {
            k = scan.u + j;
            if (scan.buf[j] != (patpix[scan.bg[k >> 3 << 1]][scan.v][k & 7] | scan.bg[(k >> 3 << 1) + 1])) {
                say("bg_scan_color differs, U %d WX %d at %d\n", scan.u, scan.wx, j);
                return 1;
            }
        }
        for (j = 0; j < 256; j++) {
            scan.buf[j] &= 63;
        }
        line[160] = 0x1234;
        refresh_2(line, scan.buf, palette, 160);
        for (j = 0; j < 160 && line[j] == palette[scan.buf[j]]; j++) {
        }
        if (j < 160 || line[160] != 0x1234) {
            say("refresh_2 differs at %d\n", j);
            return 1;
        }
    }
    say("%d lines are the same\n", rounds);
    return 0;
}

/* --- how fast --- */

static int ms(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

static void speed(void)
{
    /* copies, adds, compares and calls, for ever */
    static const byte program[] = {
        0x31, 0xfe, 0xdf, 0x21, 0x00, 0xc0, 0x11, 0x00, 0xc8, 0x06, 0x40, 0x2a, 0x86, 0x12, 0x13, 0xe6, 0x3f, 0xcd, 0x80,
        0x01, 0x05, 0x20, 0xf4, 0xf0, 0x90, 0x3c, 0xe0, 0x90, 0xfe, 0x90, 0x38, 0xe0, 0xaf, 0xe0, 0x90, 0x18, 0xdb
    };
    static const byte called[] = { 0xc5, 0x4f, 0xcb, 0x31, 0x79, 0xa9, 0xc1, 0xc9 };
    int i, t[2], on;

    for (on = 1; on >= 0; on--) {
        for (i = 0; i < 2; i++) {
            hw.cgb = 0;
            start();
            memset(rom.bank[0], 0, 0x4000);
            memcpy(rom.bank[0] + 0x150, program, sizeof program);
            memcpy(rom.bank[0] + 0x180, called, sizeof called);
            PC = 0x150;
            R_LCDC = 0x91;
            fb.enabled = on;
            t[i] = ms();
            (i ? cpu_emulate : cpu_emulate_c)(2097152 * 2); /* two seconds */
            t[i] = ms() - t[i];
        }
        say("%s: 1000 ms of a Game Boy take %d ms with C, %d ms with cpu.S\n", on ? "with its picture" : "without a picture", t[0] / 2, t[1] / 2);
    }
}

int main(int argc, char **argv)
{
    int bad;

    mount("none", "/card", NULL, MS_REMOUNT | MS_NOATIME, NULL); /* the menu has it for reading only */
    log_fd = open("/card/gbtest.txt", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    seed = argc > 1 ? (unsigned int)atoi(argv[1]) : (unsigned int)atoi(strrchr(argv[0], 't') + 1);
    seed = seed ? seed : 1;
    rom.bank = calloc(8, 16384);
    ram.sbank = calloc(4, 8192);
    mbc.romsize = 8;
    mbc.ramsize = 4;
    fb.ptr = (byte *)screen;
    fb.w = 160;
    fb.h = 144;
    fb.pelsize = 2;
    fb.pitch = 320;
    fb.cc[0].r = fb.cc[1].r = fb.cc[2].r = 4;
    fb.cc[0].l = 8;
    fb.cc[1].l = 4;
    fb.enabled = 1;
    pcm.hz = 16000;
    pcm.len = sizeof sound;
    pcm.buf = sound;
    emu_reset();
    say("starts\n");
    bad = pictures(2000) | instructions(argc > 2 ? atoi(argv[2]) : 500);
    speed();
    say("%s\n", bad ? "FAILED" : "all is well");
    close(log_fd);
    mount("none", "/card", NULL, MS_REMOUNT | MS_NOATIME | MS_RDONLY, NULL);
    return bad;
}

/* Starts a Symbian (EKA1) program on Linux: a proof of concept, for firmware
 * V4.03 of the NEM-4. See docs/LINUX.md, "Symbian's programs".
 *
 * The program's libraries are the ones in the phone's flash. They reach the
 * kernel through one table of SWI instructions in euser.dll; a copy of that
 * page has branches to this program in their place. What the program prints
 * with RDebug::Print goes into the Log page. */
#include <dirent.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

typedef unsigned u32;
typedef unsigned short u16;
typedef unsigned char u8;

#define SWIS       0x503ac504u
#define SWIS_END   0x503ac898u
#define STUBS      0x51900000u
#define EUSER      0x50397d20u
#define ROM_HEADER 0x50000000u
#define ROM        0x50300000u
#define ROM_END    0x51300000u
#define ROM_CALL   0x003f0000u /* as in mach-ngage/enos.c */
#define PROGRAMS   "/card/nglinux/symbian"
#define GAMES      "/card/nglinux/games" /* a folder for each */

/* Into the kernel's log, which the Log page shows */
static void say(const char *f, ...)
{
    static char line[600];
    static int at;
    va_list a;
    int fd;
    if (!at) {
        at = snprintf(line, sizeof line, "epoc: ");
    }
    va_start(a, f);
    at += vsnprintf(line + at, sizeof line - at, f, a);
    va_end(a);
    if (at && line[at - 1] == '\n') {
        fd = open("/dev/kmsg", O_WRONLY);
        write(fd, line, at);
        close(fd);
        at = 0;
    }
}

static u32 calls[0x100];

static void *map(u32 at, u32 size, int prot, int flags, int fd, u32 off)
{
    void *p = mmap((void *)at, size, prot, flags, fd, off);
    if (p == MAP_FAILED || (at && p != (void *)at)) {
        say("no memory at %x (%x)\n", at, (u32)p);
        exit(1);
    }
    return p;
}
static void flush(u32 a, u32 b)
{
    register u32 r0 asm("r0") = a, r1 asm("r1") = b, r2 asm("r2") = 0, r7 asm("r7") = 0xf0002;
    asm volatile("swi 0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory", "lr");
}
static u32 export(u32 header, u32 ordinal) { return ((u32 *)((u32 *)header)[16])[ordinal - 1]; }

#include "kernel.h"
#include "sound.h"

static void known_rom(void)
{
    if (((u32 *)EUSER)[2] != 0x100039e5) {
        say("no firmware V4.03 in the flash\n");
        exit(1);
    }
}

static void libraries(void)
{
    int fd = open("/dev/mem", O_RDONLY);
    u32 page = SWIS & ~0xfffu, *copy, *stub, a, i;

    if (fd < 0) {
        say("no /dev/mem\n");
        exit(1);
    }
    if (mmap((void *)ROM_HEADER, 0x1000, PROT_READ, MAP_SHARED | MAP_FIXED, fd, 0) == MAP_FAILED) {
        /* With ENOS the kernel has the ROM there, and sends the calls to ROM_CALL */
        stub = map(ROM_CALL, 0x1000, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        stub[0] = 0xe51ff004; /* ldr pc, entered */
        stub[1] = (u32)entered;
        flush(ROM_CALL, ROM_CALL + 8);
        known_rom();
        return;
    }
    /* The ROM's three parts, one in each flash chip */
    map(ROM, 0x400000, PROT_READ | PROT_EXEC, MAP_SHARED | MAP_FIXED, fd, 0x300000);
    map(0x50700000, 0x400000, PROT_READ | PROT_EXEC, MAP_SHARED | MAP_FIXED, fd, 0x02000000);
    map(0x50b00000, ROM_END - 0x50b00000, PROT_READ | PROT_EXEC, MAP_SHARED | MAP_FIXED, fd, 0x04000000);
    known_rom();
    copy = map(0, 0x1000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    memcpy(copy, (void *)page, 0x1000);
    stub = map(STUBS, 0x2000, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    for (a = SWIS, i = 0; a < SWIS_END; a += 4, i += 4) {
        u32 *p = &copy[(a - page) / 4];
        stub[i] = 0xe59fc000;     /* ldr r12, the number */
        stub[i + 1] = 0xe59ff000; /* ldr pc, entered */
        stub[i + 2] = *p & 0xffffff;
        stub[i + 3] = (u32)entered;
        *p = 0xea000000 | (((STUBS + i * 4 - a - 8) >> 2) & 0xffffff);
    }
    map(page, 0x1000, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    memcpy((void *)page, copy, 0x1000);
    flush(page, page + 0x1000);
    flush(STUBS, STUBS + 0x2000);
}

/* A library in the flash, by the number in an import's name: "WS32[10003b21].DLL" */
static u32 find_library(const char *name)
{
    const char *number = strchr(name, '[');
    u32 uid = number ? (u32)strtoul(number + 1, 0, 16) : 0, a;

    for (a = ROM; uid && a < ROM_END; a += 16) { /* its header is right before its code */
        u32 *h = (u32 *)a;
        if (h[0] == 0x10000079 && h[2] == uid && h[5] == a + 100) {
            return a;
        }
    }
    return 0;
}

/* The first file in the folder with one of the endings, or the first folder */
static int first_in(const char *folder, const char *ending, char *name, int size)
{
    DIR *d = opendir(folder);
    DIR *inner;
    struct dirent e, *p;
    int found = 0, n;

    while (d && !found && !readdir_r(d, &e, &p) && p) {
        n = (int)strlen(e.d_name);
        if (e.d_name[0] == '.' || (ending && (n < 5 || strcmp(e.d_name + n - 4, ending)))) {
            continue;
        }
        snprintf(name, (u32)size, "%s/%s", folder, e.d_name);
        found = 1;
        if (!ending) {
            inner = opendir(name);
            found = inner != 0;
            if (inner) {
                closedir(inner);
            }
        }
    }
    if (d) {
        closedir(d);
    }
    return found;
}

/* The first program on the card, or that of the first game */
static void find(char *path, int size)
{
    static char folder[300], app[300];

    if (!first_in(PROGRAMS, ".exe", path, size) && first_in(GAMES, 0, folder, sizeof folder)) {
        strlcat(folder, "/system/apps", sizeof folder);
        if (first_in(folder, 0, app, sizeof app) && !first_in(app, ".exe", path, size)) {
            first_in(app, ".app", path, size);
        }
    }
}

/* A game's files lie as on the card it was sold on, which has a folder "system"
 * at the top. The folder that one is in becomes the program's E:, so each game
 * finds its own files there, and what it saves on C: stays in it, too. */
static void own_card(const char *path)
{
    const char *p;
    int n, k;

    for (p = path; (p = strchr(p, '/')) != 0; p++) {
        n = (int)(p - path);
        for (k = 0; k < 8 && upper((u8)p[k]) == (u32) "/SYSTEM/"[k]; k++) {
        }
        if (k == 8 && n > 5 && !strncmp(path, "/card/", 6) && n < PATH_SIZE - 20) {
            memcpy(card_folder, path, n);
            card_folder[n] = 0;
            snprintf(c_folder, sizeof c_folder, "%s/nglinux/c", card_folder);
            say("the card is %s\n", card_folder);
            return;
        }
    }
}

int main(int argc, char **argv)
{
    static u8 file[1024 * 1024];
    static char path[300], where[300], name[80];
    u32 h[31], code, data, size, i, n, *p, end, slot;
    int fd, got = 0, k;

    if (argc > 1) {
        strlcpy(path, argv[1], sizeof path);
    } else {
        find(path, sizeof path);
    }
    own_card(path);
    read_card_number(card_folder, path);
    fd = open(path, O_RDONLY);
    while (fd >= 0 && (k = read(fd, file + got, sizeof file - got)) > 0) {
        got += k;
    }
    memcpy(h, file, sizeof h);
    if (got < 124 || h[4] != 0x434f5045) {
        say("no Symbian program in " PROGRAMS "\n");
        return 1;
    }
    if (h[0] != 0x1000007a) { /* an .app is a library that Symbian's user interface starts */
        say("%s is not a program of its own\n", path);
        return 3;
    }
    libraries();
    code = h[19];
    data = h[20];
    size = (data - code + h[13] + h[17] + 0xfff) & ~0xfffu;
    map(code, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    memcpy((void *)code, file + h[25], h[12]);
    if (h[26]) {
        memcpy((void *)data, file + h[26], h[13]);
    }
    /* Loaded where it was linked for, so there is nothing to relocate */
    slot = code + h[24];
    for (p = (u32 *)(file + h[27] + 4), i = 0; i < h[21]; i++, p += 2 + n) {
        const char *library = (const char *)file + h[27] + p[0];
        u32 lib = find_library(library);
        n = p[1];
        for (end = 0; end < n; end++, slot += 4) {
            if (strstr(library, "10003996")) {
                *(u32 *)slot = (u32)stream_new;
                continue;
            }
            *(u32 *)slot = lib ? export(lib, p[2 + end]) : 0xdead0000 + p[2 + end];
        }
        say("%s: %u imports%s\n", library, n, lib ? "" : ", not there yet");
    }
    flush(code, code + size);
    say("starting at %x\n", code + h[18]);
    /* The process is called as on Symbian: file name, UID and a number */
    p = (u32 *)strrchr(path, '/');
    n = (u32)snprintf(name, sizeof name, "%s", p ? (char *)p + 1 : path);
    if (n > 4 && n < 60) {
        snprintf(name + n - 4, 20, "[%08x]0001", h[2]);
    }
    k = (int)strlen(card_folder);
    snprintf(where, sizeof where, "E:%s", strncmp(path, card_folder, k) || path[k] != '/' ? path : path + k);
    for (k = 0; where[k] && k < 256; k++) {
        program[k] = where[k] == '/' ? '\\' : (u8)where[k];
    }
    program_length = k;
    run(name, code + h[18], h[16], h[14], h[15]);
    return 0;
}

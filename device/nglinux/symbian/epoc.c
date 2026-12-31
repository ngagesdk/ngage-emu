/* Starts a Symbian (EKA1) program on Linux: for the firmwares of the
 * NEM-4 and the N-Gage QD. Tried with V4.03; what is elsewhere in others is found by content. See docs/LINUX.md, "Symbian's programs".
 *
 * The program's libraries are the ones in the phone's flash. They reach the
 * kernel through one table of SWI instructions in euser.dll; a copy of that
 * page has branches to this program in their place. What the program prints
 * with RDebug::Print goes into the Log page. */
#include <dirent.h>
#include <errno.h>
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

/* PhantomLink's protocol, as it is there: https://github.com/ngagesdk/PhantomLink */
#include "phantomlink/gc_codec.c"
#include "phantomlink/gc_link.c"
#include "phantomlink/gc_msg.c"
#include "phantomlink/gc_net.c"

#define GC_API_ARENA 3 /* its gc_arena.h */

#define STUBS      0x51900000u
#define STUBS_ENOS 0x51a00000u /* the same, but the kernel's: enos.c */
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
    if (at >= (int)sizeof line) { /* it was too long */
        at = sizeof line - 1;
        line[at - 1] = '\n';
    }
    if (at && line[at - 1] == '\n') {
        fd = open("/dev/kmsg", O_WRONLY);
        write(fd, line, at);
        close(fd);
        at = 0;
    }
}

static u32 calls[0x100];
static u32 rom_root, rom_euser; /* the first folder of Z:, and EUSER.DLL */
#define EUSER rom_euser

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

#include "socket.h" /* needs sound.h */

#include "network.h" /* needs that */

#include "vibra.h"

/* The ROM's header has where its folders are, on every version */
static void known_rom(void)
{
    u32 at = ((u32 *)ROM_HEADER)[37], version;

    if (!(at & 0xfff) && at >= ROM && at < ROM_END) {
        rom_root = ((u32 *)at)[2];
        rom_root = rom_root >= ROM && rom_root < ROM_END && !(rom_root & 3) ? rom_root : 0;
    }
    rom_euser = rom_path("system/libs/euser.dll");
    if (!rom_euser || ((u32 *)EUSER)[2] != 0x100039e5) {
        say("no firmware of an N-Gage that I know in the flash (%x, %x, %x)\n", at, rom_root, rom_euser);
        exit(1);
    }
    /* V 4.03, 26-11-2003, NEM-4: for reports of what does not work */
    version = rom_path("system/versions/sw.txt");
    if (version) {
        const u8 *s = (const u8 *)version;
        int i, step = s[0] == 0xff ? 2 : 1; /* 16 bits a character, after a mark */

        s += step == 2 ? 2 : 0;
        say("firmware ");
        for (i = 0; i < 26 && s[i * step]; i++) {
            say("%c", s[i * step] > ' ' && s[i * step] < 127 ? s[i * step] : ' ');
        }
        say("\n");
    }
}

/* The numbers of the kernel calls have to be those that kernel.h knows. */
static void known_calls(const u32 *stub)
{
    u32 sum = 0;
    int n;

    for (n = 0; n < 254 && stub[4 * n] == 0xe59fc000; n++) {
        sum = sum * 31 + stub[4 * n + 2];
    }
    if (n != 229 || sum != 0x91b3537du) {
        say("other kernel calls than in V4.03: %d, %x\n", n, sum);
    }
}

/* On Symbian the kernel's page with the vectors is at address 0, twice, and games
 * read it through null pointers. It begins with seven times the same instruction.
 * With ENOS the kernel puts it there (enos.c). */
static void null_page(int memory)
{
    u32 at, i;

    for (at = ROM + 0x10000; at < ROM + 0x40000; at += 0x1000) {
        for (i = 0; i < 7 && ((u32 *)at)[i] == 0xe59ff028; i++) {
        }
        if (i == 7) {
            for (i = 0; i < 0x2000; i += 0x1000) {
                map(i, 0x1000, PROT_READ, MAP_SHARED | MAP_FIXED, memory, at - 0x50000000);
            }
            return;
        }
    }
    say("no page for address 0 in this firmware\n");
}

static void libraries(void)
{
    int fd = open("/dev/mem", O_RDONLY);
    u32 page, *copy, *stub, a, i, n;

    if (fd < 0) {
        say("no /dev/mem\n");
        exit(1);
    }
    open_counter(fd);
    if (mmap((void *)ROM_HEADER, 0x1000, PROT_READ, MAP_SHARED | MAP_FIXED, fd, 0) == MAP_FAILED) {
        /* With ENOS the kernel has the ROM there, and sends the calls to ROM_CALL */
        stub = map(ROM_CALL, 0x1000, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        stub[0] = 0xe51ff004; /* ldr pc, entered */
        stub[1] = (u32)entered;
        flush(ROM_CALL, ROM_CALL + 8);
        /* And it puts there what Symbian has at address 0, for null pointers */
        i = (u32)open("/sys/module/enos/parameters/symbian", O_WRONLY);
        if ((int)i < 0 || write((int)i, "1", 1) != 1) {
            say("the kernel did not find what programs need in this firmware\n");
            exit(1);
        }
        close((int)i);
        known_rom();
        known_calls((const u32 *)STUBS_ENOS);
        return;
    }
    /* The ROM's parts, one in each flash chip: an N-Gage QD has two, the first of 16 MB */
    if (is_qd) {
        map(ROM, 0x50f00000 - ROM, PROT_READ | PROT_EXEC, MAP_SHARED | MAP_FIXED, fd, 0x300000);
        map(0x50f00000, ROM_END - 0x50f00000, PROT_READ | PROT_EXEC, MAP_SHARED | MAP_FIXED, fd, 0x02000000);
    } else {
        map(ROM, 0x400000, PROT_READ | PROT_EXEC, MAP_SHARED | MAP_FIXED, fd, 0x300000);
        map(0x50700000, 0x400000, PROT_READ | PROT_EXEC, MAP_SHARED | MAP_FIXED, fd, 0x02000000);
        map(0x50b00000, ROM_END - 0x50b00000, PROT_READ | PROT_EXEC, MAP_SHARED | MAP_FIXED, fd, 0x04000000);
    }
    known_rom();
    null_page(fd);
    /* Its calls: more than 200 SWI instructions, one after the other */
    for (a = rom_euser, n = 0; n < 200; a += 4) {
        n = ((u32 *)a)[0] >> 24 == 0xef ? n + 1 : 0;
        if (a > rom_euser + 0x40000) {
            say("no kernel calls in EUSER\n");
            exit(1);
        }
    }
    for (; ((u32 *)a)[0] >> 24 == 0xef && n < 254; a += 4, n++) {
    }
    a -= n * 4;
    page = a & ~0xfffu;
    copy = map(0, 0x2000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    memcpy(copy, (void *)page, 0x2000);
    stub = map(STUBS, 0x2000, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    for (i = 0; i < 4 * n; a += 4, i += 4) {
        u32 *p = &copy[(a - page) / 4];
        stub[i] = 0xe59fc000;     /* ldr r12, the number */
        stub[i + 1] = 0xe59ff000; /* ldr pc, entered */
        stub[i + 2] = *p & 0xffffff;
        stub[i + 3] = (u32)entered;
        *p = 0xea000000 | (((STUBS + i * 4 - a - 8) >> 2) & 0xffffff);
    }
    known_calls(stub);
    map(page, 0x2000, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    memcpy((void *)page, copy, 0x2000);
    flush(page, page + 0x2000);
    flush(STUBS, STUBS + 0x2000);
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

/* A program of its own in the folder: .exe, or .nax as some games call it */
static int has_program(const char *folder)
{
    struct dirent entry, *e;
    int found = 0, n;
    char *p;
    DIR *d = opendir(folder);

    while (d && !found && !readdir_r(d, &entry, &e) && e) {
        n = (int)strlen(e->d_name);
        p = e->d_name + n - 4;
        if (n > 4 && p[0] == '.') {
            found = (upper((u8)p[1]) == 'E' && upper((u8)p[2]) == 'X' && upper((u8)p[3]) == 'E') ||
                    (upper((u8)p[1]) == 'N' && upper((u8)p[2]) == 'A' && upper((u8)p[3]) == 'X');
        }
    }
    if (d) {
        closedir(d);
    }
    return found;
}

/* An .app with such a program beside it. Colin McRae Rally's is in 6r66_1 and starts
 * the one in 6r66. */
static int is_starter(const char *path)
{
    char folder[300], *p;

    strlcpy(folder, path, sizeof folder);
    *strrchr(folder, '/') = 0;
    if (has_program(folder)) {
        return 1;
    }
    p = strrchr(folder, '_');
    if (!p || strchr(p, '/')) {
        return 0;
    }
    *p = 0;
    return has_program(folder);
}

int main(int argc, char **argv)
{
    static char name[80];
    struct program *g = programs;
    u32 at, *h;
    int error, n;

    if (argc > 1) {
        strlcpy(program_path, argv[1], sizeof program_path);
    } else {
        find(program_path, sizeof program_path);
    }
    own_card(program_path);
    n = (int)strlen(program_path);
    if (n < 5 || !strrchr(program_path, '/')) {
        say("no Symbian program in " PROGRAMS "\n");
        return 1;
    }
    read_card_number(card_folder, program_path);
    libraries();
    if (upper((u8)program_path[n - 1]) == 'P') {
        /* An .app is a library. Symbian's own program for that starts it */
        with_interface = 1;
        only_starts = is_starter(program_path);
        at = rom_path("system/programs/AppRun.exe");
        g->length = symbian_name(g->file, "Z:/System/Programs/AppRun.exe");
        g->command_length = symbian_name(g->command, program_path);
        g->command[g->command_length++] = ' ';
        g->command[g->command_length++] = 'R';
        memmove(g->file, g->file + 2, (u32)(g->length -= 2) * 2);
    } else {
        at = load_module(program_path, &error);
        g->length = symbian_name(g->file, program_path);
    }
    if (!at) {
        say("%s cannot be loaded\n", program_path);
        return 1;
    }
    /* The process is called as on Symbian: file name, UID and a number */
    h = (u32 *)at;
    memcpy(g->uids, h, 12);
    n = (int)snprintf(name, sizeof name, "%s", strrchr(program_path, '/') + 1);
    if (n > 4 && n < 60) {
        snprintf(name + n - 4, 20, "[%08x]0001", h[2]);
    }
    say("starting at %x\n", h[ROM_ENTRY]);
    run(name, h[ROM_ENTRY], h[ROM_STACK], h[ROM_HEAP_MIN], h[ROM_HEAP_MAX]);
    return 0;
}

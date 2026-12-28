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

#define SWIS     0x503ac504u
#define SWIS_END 0x503ac898u
#define STUBS    0x51900000u
#define EUSER    0x50397d20u
#define PROGRAMS "/card/nglinux/symbian"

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

static u32 heap, trap_handler, calls[0x100];
static u32 trap[64], scheduler;
static int traps;
static int waiting; /* the thread's request semaphore */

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

static void done(u32 *status, u32 result)
{
    *status = result;
    waiting++;
}

static void ended(int why)
{
    int i, n = 0;
    for (i = 0; i < 0x100; i++) {
        n += calls[i] != 0;
    }
    say("the program ended with %d; it used %d different kernel calls:", why, n);
    for (i = 0; i < 0x100; i++) {
        if (calls[i]) {
            say(" %x(%u)", i, calls[i]);
        }
    }
    say("\n");
    exit(0);
}
static void text16(const u16 *p, int n)
{
    char b[256];
    int i;
    for (i = 0; i < n && i < 255; i++) {
        b[i] = (char)p[i];
    }
    b[i] = 0;
    say("\"%s\"\n", b);
}

static void descriptor(u32 *d)
{
    u32 type = d[0] >> 28; /* see e32des16.h: TBufC, TPtrC, TPtr, TBuf, HBufC's pointer */
    text16(type == 0 ? (u16 *)(d + 1) : type == 1 ? (u16 *)d[1]
                                    : type == 2   ? (u16 *)d[2]
                                    : type == 3   ? (u16 *)(d + 2)
                                                  : (u16 *)(d[2] + 4),
           (int)(d[0] & 0xfffffff));
}

static u32 upper(u32 c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }

/* TChar::TCategory, for ASCII only */
static u32 category(u32 c)
{
    if (c >= 'A' && c <= 'Z') {
        return 0x00;
    }
    if (c >= 'a' && c <= 'z') {
        return 0x01;
    }
    if (c >= '0' && c <= '9') {
        return 0x40;
    }
    return c == ' ' ? 0x70 : c < ' ' ? 0x80
                                     : 0x56;
}

/* What the kernel does for a call. Returns the new r0. */
u32 __attribute__((used)) call(u32 *r, u32 swi)
{
    u32 old, n = swi & 0xff, *a = (u32 *)r[1];

    calls[n]++;
    switch (swi) {
    case 0x4d: /* wait for any request */
        if (!waiting) {
            say("waits for ever\n");
            ended(-1);
        }
        waiting--;
        return 0;
    case 0x4f:
    case 0x50:
        return upper(r[0]); /* fold, collate */
    case 0x51:
        return r[0] >= 'A' && r[0] <= 'Z' ? r[0] + 32 : r[0];
    case 0x52:
        return upper(r[0]);
    case 0x53:
        return category(r[0]);
    case 0x72: /* TRAP, and its end or a leave */
        if (traps == 64) {
            ended(-3);
        }
        trap[traps++] = r[0];
        ((u32 *)r[0])[0x48 / 4] = trap_handler;
        return 0;
    case 0x73:
        return traps ? trap[--traps] : 0;
    case 0x74:
        return scheduler;
    case 0x75:
        scheduler = r[0];
        return 0;
    case 0x81:
        return trap_handler;
    case 0x6c:
        return heap;
    case 0x82:
        old = trap_handler;
        trap_handler = r[0];
        return old;
    case 0xc00097:
        if (*(u32 *)r[0] == 14) {
            descriptor((u32 *)r[1]);
        }
        return 0; /* RDebug::Print */
    case 0x8d:
        old = *(u32 *)r[0];
        *(u32 *)r[0] = old + 1;
        return old;
    case 0x8e:
        old = *(u32 *)r[0];
        *(u32 *)r[0] = old - 1;
        return old;
    case 0xc0005e:
        usleep(r[0]);
        done((u32 *)r[1], 0);
        return 0;
    case 0xc00076:
        switch (r[0] & 0xff) {
        case 0x02:
            done((u32 *)r[2], (u32)-1);
            return 0; /* open a chunk: not found */
        case 0x2d:
            ended((int)a[1]);
        }
        say("request %x is missing: %x %x %x %x\n", r[0], a[0], a[1], a[2], a[3]);
        done((u32 *)r[2], (u32)-5);
        return 0;
    }
    say("kernel call %06x is missing: %x %x %x %x from %x\n", swi, r[0], r[1], r[2], r[3], r[5]);
    ended(-2);
    return 0;
}
asm(".globl entered\nentered:\n push {r0-r3,r12,lr}\n mov r0,sp\n mov r1,r12\n bl call\n add sp,sp,#4\n pop {r1-r3,r12,lr}\n bx lr\n");
extern void entered(void);

static void libraries(void)
{
    int fd = open("/dev/mem", O_RDONLY);
    u32 page = SWIS & ~0xfffu, *copy, *stub, a, i;

    if (fd < 0) {
        say("no /dev/mem\n");
        exit(1);
    }
    map(0x50300000, 0x200000, PROT_READ | PROT_EXEC, MAP_SHARED | MAP_FIXED, fd, 0x300000);
    if (((u32 *)EUSER)[2] != 0x100039e5) {
        say("no firmware V4.03 in the flash\n");
        exit(1);
    }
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

/* The first one on the card, in PROGRAMS */
static void find(char *path, int size)
{
    DIR *d = opendir(PROGRAMS);
    struct dirent e, *p;

    while (d && !readdir_r(d, &e, &p) && p) {
        int n = (int)strlen(e.d_name);

        if (n > 4 && !strcmp(e.d_name + n - 4, ".exe")) {
            snprintf(path, (u32)size, "%s/%s", PROGRAMS, e.d_name);
            break;
        }
    }
}

int main(int argc, char **argv)
{
    static u8 file[1024 * 1024];
    static char path[300];
    u32 h[31], code, data, size, i, n, *p, end, slot, entry;
    int fd, got = 0, k;

    if (argc > 1) {
        strlcpy(path, argv[1], sizeof path);
    } else {
        find(path, sizeof path);
    }
    fd = open(path, O_RDONLY);
    while (fd >= 0 && (k = read(fd, file + got, sizeof file - got)) > 0) {
        got += k;
    }
    memcpy(h, file, sizeof h);
    if (got < 124 || h[4] != 0x434f5045) {
        say("no Symbian program in " PROGRAMS "\n");
        return 1;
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
        const char *name = (const char *)file + h[27] + p[0];
        u32 lib = strstr(name, "100039e5") ? EUSER : 0;
        n = p[1];
        for (end = 0; end < n; end++, slot += 4) {
            *(u32 *)slot = lib ? export(lib, p[2 + end]) : 0xdead0000 + p[2 + end];
        }
        say("%s: %u imports%s\n", name, n, lib ? "" : ", not there yet");
    }
    flush(code, code + size);
    heap = (u32)map(0x00800000, 0x100000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    heap = ((u32 (*)(u32, u32))export(EUSER, 453))(heap, 0x100000); /* UserHeap::FixedHeap */
    entry = code + h[18];
    say("heap at %x, starting at %x\n", heap, entry);
    n = ((u32 (*)(u32))entry)(0);
    ended((int)n);
    return 0;
}

/* The first program on the N-Gage's Linux: shows where it runs and takes a
 * few commands. Built with the kernel's nolibc, so it needs no C library. */
#include "nolibc.h"
#include <sys/utsname.h>

/* The ARMv4T has no division, and nolibc brings none. */
unsigned long long __aeabi_uidivmod(unsigned int n, unsigned int d);
unsigned int __aeabi_uidiv(unsigned int n, unsigned int d);
int __aeabi_idiv(int n, int d);
long long __aeabi_idivmod(int n, int d);

unsigned long long __aeabi_uidivmod(unsigned int n, unsigned int d)
{
    unsigned int q = 0, r = 0;
    int i;

    for (i = 31; i >= 0 && d; i--) {
        r = r << 1 | (n >> i & 1);
        if (r >= d) {
            r -= d;
            q |= 1u << i;
        }
    }
    return (unsigned long long)r << 32 | q;
}

unsigned int __aeabi_uidiv(unsigned int n, unsigned int d)
{
    return (unsigned int)__aeabi_uidivmod(n, d);
}

long long __aeabi_idivmod(int n, int d)
{
    unsigned long long u = __aeabi_uidivmod(n < 0 ? -(unsigned int)n : (unsigned int)n,
                                            d < 0 ? -(unsigned int)d : (unsigned int)d);
    unsigned int q = (unsigned int)u, r = (unsigned int)(u >> 32);

    if ((n < 0) != (d < 0)) {
        q = -q;
    }
    if (n < 0) {
        r = -r;
    }
    return (long long)((unsigned long long)r << 32 | q);
}

int __aeabi_idiv(int n, int d)
{
    return (int)__aeabi_idivmod(n, d);
}

static void cat(const char *path)
{
    char b[256];
    int fd = open(path, O_RDONLY), n;

    if (fd < 0) {
        printf("%s: error %d\n", path, errno);
        return;
    }
    while ((n = read(fd, b, sizeof(b))) > 0) {
        write(1, b, n);
    }
    close(fd);
}

static void ls(const char *path)
{
    DIR *d = opendir(path);
    struct dirent e, *p;

    if (!d) {
        printf("%s: error %d\n", path, errno);
        return;
    }
    while (!readdir_r(d, &e, &p) && p) {
        printf("%s  ", e.d_name);
    }
    printf("\n");
    closedir(d);
}

/* Several processes at once, each with work of its own. */
static void forks(void)
{
    int i, status, good = 0;

    for (i = 0; i < 8; i++) {
        if (!fork()) {
            static unsigned int m[16384];
            unsigned int k, bad = 0;

            for (k = 0; k < 16384; k++) {
                m[k] = k * 2654435761u + i;
            }
            sched_yield();
            for (k = 0; k < 16384; k++) {
                bad |= m[k] != k * 2654435761u + i;
            }
            exit(bad);
        }
    }
    while (wait(&status) > 0) {
        good += !status;
    }
    printf("%d of 8 processes well\n", good);
}

static void run(char *line)
{
    char *arg = strchr(line, ' ');

    if (arg) {
        *arg++ = 0;
    }
    if (!strcmp(line, "cat") && arg) {
        cat(arg);
    } else if (!strcmp(line, "ls")) {
        ls(arg ? arg : "/");
    } else if (!strcmp(line, "mem")) {
        cat("/proc/meminfo");
    } else if (!strcmp(line, "cpu")) {
        cat("/proc/cpuinfo");
    } else if (!strcmp(line, "irq")) {
        cat("/proc/interrupts");
    } else if (!strcmp(line, "up")) {
        cat("/proc/uptime");
    } else if (!strcmp(line, "forks")) {
        forks();
    } else if (!strcmp(line, "reboot")) {
        reboot(LINUX_REBOOT_CMD_RESTART);
    } else if (!strcmp(line, "off")) {
        reboot(LINUX_REBOOT_CMD_POWER_OFF);
    } else if (*line) {
        printf("cat FILE, ls DIR, mem, cpu, irq, up, forks, reboot, off\n");
    }
}

static void hello(const struct utsname *u)
{
    printf("\n%s %s on the N-Gage (%s)\n", u->sysname, u->release, u->machine);
    forks();
}

int main(void)
{
    struct utsname u;
    char line[128];
    int n, serial, screen;

    mount("proc", "/proc", "proc", 0, 0);
    mount("sysfs", "/sys", "sysfs", 0, 0);
    mount("dev", "/dev", "devtmpfs", 0, 0);
    uname(&u);
    /* Once on the screen, too; the prompt is on the serial port only. */
    serial = dup(1);
    screen = open("/dev/tty0", O_WRONLY);
    if (screen >= 0) {
        dup2(screen, 1);
        hello(&u);
        dup2(serial, 1);
        close(screen);
    }
    hello(&u);
    for (;;) {
        printf("ngage# ");
        n = read(0, line, sizeof(line) - 1);
        if (n <= 0) {
            sleep(1);
            continue;
        }
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) {
            n--;
        }
        line[n] = 0;
        run(line);
    }
}

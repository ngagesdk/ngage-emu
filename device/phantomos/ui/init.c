/* The first program on the N-Gage's Linux: starts the user interface and has
 * a prompt with a few commands on the serial port. */
#include "ng.h"
#include <sys/utsname.h>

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
static volatile int forking;

static void forks(void)
{
    int pids[8], i, status, good = 0;

    forking = 1;
    for (i = 0; i < 8; i++) {
        pids[i] = fork();
        if (!pids[i]) {
            static unsigned int m[16384];
            unsigned int k, bad = 0;

            for (k = 0; k < 16384; k++) {
                m[k] = k * 2654435761u + (unsigned int)i;
            }
            sched_yield();
            for (k = 0; k < 16384; k++) {
                bad |= m[k] != k * 2654435761u + (unsigned int)i;
            }
            exit((int)bad);
        }
    }
    for (i = 0; i < 8; i++) {
        if (pids[i] > 0 && waitpid(pids[i], &status, 0) == pids[i]) {
            good += !status;
        }
    }
    forking = 0;
    printf("%d of 8 processes well\n", good);
}

/* These run whatever happens to them, until they are done. */
static struct
{
    char *path;
    int pid;
} kept[] = { { "/bin/ui", 0 }, { "/bin/link", 0 } };

static void start(int i)
{
    char *argv[2] = { kept[i].path, NULL }, *envp[1] = { NULL };

    while ((kept[i].pid = fork()) < 0) { /* no memory now */
        sleep(1);
    }
    if (!kept[i].pid) {
        unsigned long none[2] = { 0, 0 };

        my_syscall4(__NR_rt_sigprocmask, 2 /* SIG_SETMASK */, none, 0, 8);
        execve(argv[0], argv, envp);
        exit(127);
    }
}

/* SIGCHLD. A process for each that only waits would take some 40 KB. */
static void ended(int number)
{
    int i, status, pid;

    (void)number;
    while (!forking && (pid = waitpid(-1, &status, WNOHANG)) > 0) { /* also those whose parent has ended */
        for (i = 0; i < 2; i++) {
            if (kept[i].pid != pid) {
                continue;
            }
            kept[i].pid = 0;
            if (status) {
                printf("\n%s ended (%d), starting it again\n", kept[i].path, status);
                sleep(2);
                start(i);
            }
        }
    }
}

static void keep(void)
{
    struct
    {
        void (*handler)(int);
        unsigned long flags;
        void *restorer;
        unsigned long mask[2];
    } action = { ended, SA_RESTART, 0, { 0, 0 } };
    int i;

    my_syscall4(__NR_rt_sigaction, SIGCHLD, &action, 0, 8);
    for (i = 0; i < 2; i++) {
        start(i);
    }
    ended(SIGCHLD); /* one that ended before its number was here */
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

int main(void)
{
    struct utsname u;
    char line[128];
    int n;

    mount("proc", "/proc", "proc", 0, 0);
    mount("sysfs", "/sys", "sysfs", 0, 0);
    mount("dev", "/dev", "devtmpfs", 0, 0);
    uname(&u);
    printf("\n%s %s on the N-Gage (%s)\n", u.sysname, u.release, u.machine);
    keep();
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

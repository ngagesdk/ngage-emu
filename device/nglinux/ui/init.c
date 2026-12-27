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
static void forks(void)
{
    int pids[8], i, status, good = 0;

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
    printf("%d of 8 processes well\n", good);
}

/* Keeps a program running, whatever happens to it, until it is done. */
static void keep(const char *path)
{
    char *argv[2] = { (char *)path, NULL }, *envp[1] = { NULL };

    if (fork()) {
        return;
    }
    for (;;) {
        int status, pid = fork();

        if (!pid) {
            execve(argv[0], argv, envp);
            exit(127);
        }
        waitpid(pid, &status, 0);
        if (!status) {
            exit(0);
        }
        printf("\n%s ended (%d), starting it again\n", path, status);
        sleep(2);
    }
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
    keep("/bin/ui");
    keep("/bin/link");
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

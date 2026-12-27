/* The user interface: a launcher in the place of Symbian's menu. It has the
 * things every phone needs (files, tasks, log, power) and starts whatever
 * program is in /apps. The End key ends a running program. */
#include "ng.h"
#include <linux/reboot.h>
#include <sys/utsname.h>

#define C_BACK   0x012
#define C_BAR    0x135
#define C_TEXT   0xEEF
#define C_DIM    0x89A
#define C_ACCENT 0xF80
#define C_SELECT 0x357

#define TOP    16 /* status bar */
#define BOTTOM 16 /* softkeys */
#define AREA   (NG_H_PX - TOP - BOTTOM)
#define ROW    14 /* list */
#define ROWS   (AREA / ROW)
#define LINE   10 /* text */
#define LINES  (AREA / LINE)
#define CHARS  (NG_W / 6)

#define ITEMS    64
#define NAME     40
#define TEXT_MAX 32768

/* --- small helpers --- */

static int read_file(const char *path, char *b, int max)
{
    int fd = open(path, O_RDONLY), n = 0, k;

    if (fd < 0) {
        b[0] = 0;
        return -1;
    }
    while (n < max - 1 && (k = read(fd, b + n, max - 1 - n)) > 0) {
        n += k;
    }
    close(fd);
    b[n] = 0;
    return n;
}

/* The number after a name in /proc/meminfo, in KB. */
static int meminfo(const char *b, const char *name)
{
    const char *p = strstr(b, name);

    if (!p) {
        return 0;
    }
    for (p += strlen(name); *p == ' ' || *p == ':'; p++) {
    }
    return atoi(p);
}

static void uptime(char *b, int max)
{
    char t[32];
    unsigned int s;

    read_file("/proc/uptime", t, sizeof t);
    s = (unsigned int)atoi(t);
    snprintf(b, max, "%u:%u%u:%u%u", s / 3600, s / 600 % 6, s / 60 % 10, s / 10 % 6, s % 10);
}

/* --- frame: status bar, softkeys --- */

static void frame(const char *title, const char *left, const char *right)
{
    char t[24];

    ng_rect(0, 0, NG_W, NG_H_PX, C_BACK);
    ng_rect(0, 0, NG_W, TOP, C_BAR);
    ng_rect(0, TOP - 1, NG_W, 1, C_ACCENT);
    ng_text(&ng_small, 4, 3, 114, C_TEXT, title);
    uptime(t, sizeof t);
    ng_text(&ng_small, NG_W - 4 - (int)strlen(t) * 6, 3, 60, C_DIM, t);
    ng_rect(0, NG_H_PX - BOTTOM, NG_W, BOTTOM, C_BAR);
    ng_text(&ng_small, 4, NG_H_PX - 13, 84, C_TEXT, left);
    ng_text(&ng_small, NG_W - 4 - (int)strlen(right) * 6, NG_H_PX - 13, 84, C_TEXT, right);
}

static int is_back(int key)
{
    return key == NG_RSOFT || key == NG_CLEAR || key == KEY_END;
}

static int is_ok(int key)
{
    return key == NG_LSOFT || key == NG_SELECT || key == KEY_5;
}

/* --- list: returns the item chosen, or -1 --- */

typedef struct List
{
    int n;
    char name[ITEMS][NAME];
} List;

static void list_add(List *l, const char *s)
{
    if (l->n < ITEMS) {
        strlcpy(l->name[l->n++], s, NAME);
    }
}

/* With ms the list comes back with -2 after that time, to be filled anew. */
static int list_run(const char *title, const List *l, int *at, const char *ok, int ms)
{
    for (;;) {
        int first, i, key;

        if (*at >= l->n) {
            *at = l->n ? l->n - 1 : 0;
        }
        first = *at - *at % ROWS;
        frame(title, l->n ? ok : "", "Back");
        if (!l->n) {
            ng_text_mid(&ng_small, 0, 96, NG_W, C_DIM, "Nothing here");
        }
        for (i = first; i < l->n && i < first + ROWS; i++) {
            int y = TOP + (i - first) * ROW;

            if (i == *at) {
                ng_rect(0, y, NG_W - 3, ROW, C_SELECT);
                ng_rect(0, y, 3, ROW, C_ACCENT);
            }
            ng_text(&ng_small, 8, y + 2, NG_W - 14, C_TEXT, l->name[i]);
        }
        if (l->n > ROWS) {
            ng_rect(NG_W - 2, TOP + AREA * first / l->n, 2, AREA * ROWS / l->n, C_DIM);
        }
        ng_show();
        key = ng_key(ms ? ms : -1);
        if (!key) {
            return -2;
        } else if (key == KEY_UP) {
            *at = *at ? *at - 1 : l->n - 1;
        } else if (key == KEY_DOWN) {
            *at = *at + 1 < l->n ? *at + 1 : 0;
        } else if (is_back(key)) {
            return -1;
        } else if (is_ok(key) && l->n) {
            return *at;
        }
    }
}

/* --- text viewer --- */

static char text[TEXT_MAX];

/* The start of the next line on the screen. */
static const char *next_line(const char *p)
{
    int i;

    for (i = 0; i < CHARS && *p; i++) {
        if (*p++ == '\n') {
            return p;
        }
    }
    return *p == '\n' ? p + 1 : p;
}

static void view(const char *title, int from_end)
{
    int total = 0, top, i, j;
    const char *p;

    for (p = text; *p; p = next_line(p)) {
        total++;
    }
    top = from_end && total > LINES ? total - LINES : 0;
    for (;;) {
        int key;

        frame(title, "", "Back");
        for (p = text, i = 0; *p && i < top; i++) {
            p = next_line(p);
        }
        for (i = 0; *p && i < LINES; i++) {
            const char *n = next_line(p);
            char b[CHARS + 1];

            for (j = 0; j < CHARS && p + j < n && p[j] != '\n'; j++) {
                b[j] = p[j] >= ' ' && p[j] < 127 ? p[j] : p[j] == '\t' ? ' '
                                                                       : '.';
            }
            b[j] = 0;
            ng_text(&ng_small, 1, TOP + 1 + i * LINE, NG_W, C_TEXT, b);
            p = n;
        }
        ng_show();
        key = ng_key(-1);
        if (key == KEY_UP || key == KEY_LEFT) {
            top -= key == KEY_UP ? 1 : LINES - 1;
        } else if (key == KEY_DOWN || key == KEY_RIGHT) {
            top += key == KEY_DOWN ? 1 : LINES - 1;
        } else if (is_back(key)) {
            return;
        }
        if (top > total - LINES) {
            top = total - LINES;
        }
        if (top < 0) {
            top = 0;
        }
    }
}

static void message(const char *title, const char *s)
{
    strlcpy(text, s, sizeof text);
    view(title, 0);
}

/* --- starting programs --- */

static void run_program(const char *path)
{
    char *argv[2], *envp[1] = { NULL }, b[64];
    int status = 0, pid;

    argv[0] = (char *)path;
    argv[1] = NULL;
    pid = fork();
    if (!pid) {
        close(ng_fb);
        close(ng_keys);
        execve(path, argv, envp);
        exit(127);
    }
    if (pid < 0) {
        message("Error", "Not enough memory for another program.");
        return;
    }
    while (waitpid(pid, &status, WNOHANG) != pid) {
        if (ng_key(200) == KEY_END) {
            kill(pid, SIGKILL);
        }
    }
    while (ng_key(0)) { /* keys that were the program's */
    }
    if (WIFEXITED(status) && WEXITSTATUS(status)) {
        snprintf(b, sizeof b, "The program ended with error %d.", WEXITSTATUS(status));
        message("Error", b);
    } else if (WIFSIGNALED(status) && WTERMSIG(status) != SIGKILL) {
        snprintf(b, sizeof b, "The program crashed (signal %d).", WTERMSIG(status));
        message("Error", b);
    }
}

/* --- files --- */

static void list_dir(const char *path, List *l)
{
    DIR *d = opendir(path);
    struct dirent e, *p;

    l->n = 0;
    if (!d) {
        return;
    }
    while (!readdir_r(d, &e, &p) && p) {
        if (strcmp(e.d_name, ".") && strcmp(e.d_name, "..")) {
            list_add(l, e.d_name);
        }
    }
    closedir(d);
}

static void files(void)
{
    static List l;
    char path[256] = "/";
    int at = 0, i;

    for (;;) {
        struct stat st;
        int n = (int)strlen(path);

        list_dir(path, &l);
        i = list_run(path, &l, &at, "Open", 0);
        if (i < 0) {
            if (n == 1) {
                return;
            }
            path[n - 1] = 0; /* up: cut "name/" */
            strrchr(path, '/')[1] = 0;
            at = 0;
            continue;
        }
        if (n + (int)strlen(l.name[i]) + 2 > (int)sizeof path) {
            continue;
        }
        strlcat(path, l.name[i], sizeof path);
        if (!stat(path, &st) && S_ISDIR(st.st_mode)) {
            strlcat(path, "/", sizeof path);
            at = 0;
            continue;
        }
        if (!stat(path, &st) && S_ISREG(st.st_mode) && st.st_mode & 0111) {
            run_program(path);
        } else if (S_ISREG(st.st_mode)) {
            if (read_file(path, text, sizeof text) < 0) {
                strlcpy(text, "This file cannot be read.", sizeof text);
            }
            view(l.name[i], 0);
        } else {
            message(l.name[i], "This is a device, not a file with text.");
        }
        path[n] = 0;
    }
}

/* --- system, tasks, log, power --- */

static void bar(int y, const char *name, int part, int all, const char *unit)
{
    char b[40];

    ng_text(&ng_small, 8, y, 80, C_DIM, name);
    snprintf(b, sizeof b, "%d of %d %s", part, all, unit);
    ng_text(&ng_small, NG_W - 8 - (int)strlen(b) * 6, y, 120, C_TEXT, b);
    ng_rect(8, y + 12, NG_W - 16, 6, C_BAR);
    ng_rect(8, y + 12, all ? (NG_W - 16) * part / all : 0, 6, C_ACCENT);
}

/* Time the processor worked and all time since the start, in 1/100 s. */
static void cpu_time(unsigned int *busy, unsigned int *all)
{
    static char b[2048];
    const char *p = b;
    int i;

    read_file("/proc/stat", b, sizeof b);
    *busy = *all = 0;
    for (i = 0; i < 8; i++) {
        unsigned int v;

        while (*p && *p != ' ') {
            p++;
        }
        while (*p == ' ') {
            p++;
        }
        v = (unsigned int)atoi(p);
        *all += v;
        *busy += i == 3 || i == 4 ? 0 : v; /* idle, waiting */
    }
}

static void row(int y, const char *name, const char *value)
{
    ng_text(&ng_small, 8, y, 60, C_DIM, name);
    ng_text(&ng_small, 62, y, NG_W - 62, C_TEXT, value);
}

static void system_info(void)
{
    static char b[2048];
    unsigned int busy, all, was_busy, was_all;
    struct utsname u;

    uname(&u);
    cpu_time(&was_busy, &was_all);
    for (;;) {
        int total, key, percent;

        key = ng_key(1000);
        if (is_back(key)) {
            return;
        }
        read_file("/proc/meminfo", b, sizeof b);
        total = meminfo(b, "MemTotal");
        cpu_time(&busy, &all);
        percent = all > was_all ? (int)((busy - was_busy) * 100 / (all - was_all)) : 0;
        was_busy = busy;
        was_all = all;
        frame("System", "", "Back");
        ng_text(&ng_large, 8, 24, NG_W, C_TEXT, "Nokia N-Gage");
        bar(48, "Memory", total - meminfo(b, "MemAvailable"), total, "KB");
        bar(76, "Processor", percent, 100, "%");
        row(108, "System", u.sysname);
        row(122, "Version", u.release);
        row(136, "Machine", u.machine);
        row(150, "Chip", "ARM915T, 104 MHz");
        ng_show();
    }
}

static void tasks(void)
{
    static List all, l;
    int at = 0, i;

    for (;;) {
        list_dir("/proc", &all);
        l.n = 0;
        for (i = 0; i < all.n; i++) {
            char path[64], b[256], *name, *end;

            if (all.name[i][0] < '0' || all.name[i][0] > '9') {
                continue;
            }
            snprintf(path, sizeof path, "/proc/%s/statm", all.name[i]);
            if (read_file(path, b, sizeof b) <= 0 || b[0] == '0') {
                continue; /* the kernel's own: no memory of its own */
            }
            snprintf(path, sizeof path, "/proc/%s/stat", all.name[i]);
            read_file(path, b, sizeof b);
            name = strchr(b, '(');
            end = strrchr(b, ')');
            if (name && end) {
                char s[NAME];

                *end = 0;
                snprintf(s, sizeof s, "%s  %s", all.name[i], name + 1);
                list_add(&l, s);
            }
        }
        i = list_run("Tasks", &l, &at, "End task", 2000);
        if (i == -1) {
            return;
        }
        if (i >= 0) {
            int pid = atoi(l.name[i]);

            if (pid == 1 || pid == getpid()) {
                message("Tasks", "The system needs this one.");
            } else {
                kill(pid, SIGKILL);
            }
        }
    }
}

static void kernel_log(void)
{
    int n = (int)syscall(__NR_syslog, 3, text, sizeof text - 1);

    text[n > 0 ? n : 0] = 0;
    view("Log", 1);
}

static void power(void)
{
    static List l;
    int at = 0;

    l.n = 0;
    list_add(&l, "Switch off");
    list_add(&l, "Restart into Symbian");
    switch (list_run("Power", &l, &at, "Choose", 0)) {
    case 0:
        reboot(LINUX_REBOOT_CMD_POWER_OFF);
        break;
    case 1:
        reboot(LINUX_REBOOT_CMD_RESTART);
        break;
    default:
        break;
    }
}

/* --- home: 12 x 12 pictures, drawn twice as large --- */

typedef struct Tile
{
    const char *name;
    void (*open)(void);
    int color;
    unsigned short icon[12]; /* bit 11 is the left pixel */
} Tile;

static const Tile tiles[] = {
    { "Files", files, 0xFC4, { 0x000, 0x780, 0xFC0, 0xFFF, 0x801, 0xBFD, 0xBFD, 0xBFD, 0xBFD, 0x801, 0xFFF, 0x000 } },
    { "System", system_info, 0x6CF, { 0x294, 0x294, 0xFFF, 0x402, 0xDFB, 0x50A, 0x50A, 0xDFB, 0x402, 0xFFF, 0x294, 0x294 } },
    { "Tasks", tasks, 0x7E7, { 0x000, 0xCFF, 0xCFF, 0x000, 0xCFC, 0xCFC, 0x000, 0xCFF, 0xCFF, 0x000, 0xCF0, 0xCF0 } },
    { "Log", kernel_log, 0xDDE, { 0x7F0, 0x418, 0x5CC, 0x40E, 0x5FA, 0x402, 0x5FA, 0x402, 0x5FA, 0x402, 0x7FE, 0x000 } },
    { "Power", power, 0xF66, { 0x060, 0x060, 0x36C, 0x66E, 0xC63, 0xC63, 0xC03, 0xC03, 0xC03, 0x606, 0x3FC, 0x0F0 } },
};
#define TILES ((int)(sizeof tiles / sizeof tiles[0]))
static const unsigned short app_icon[12] = {
    0x000, 0x3FC, 0x7FE, 0xDFF, 0x8ED, 0xDFF, 0xFF7, 0xFFF, 0xF0F, 0xE07, 0x603, 0x000
};

#define COLS   3
#define CELL_W 58
#define CELL_H 58

static void home(void)
{
    static List apps;
    static int at;

    for (;;) {
        int n, i, j, k, first, key;

        list_dir("/apps", &apps);
        n = TILES + apps.n;
        if (at >= n) {
            at = 0;
        }
        first = at / (COLS * 3) * (COLS * 3);
        frame("N-Gage", "Open", n > COLS * 3 ? "More" : "");
        for (i = first; i < n && i < first + COLS * 3; i++) {
            const Tile *t = i < apps.n ? NULL : &tiles[i - apps.n]; /* programs first */
            const unsigned short *icon = t ? t->icon : app_icon;
            const char *name = t ? t->name : apps.name[i];
            int x = 1 + (i - first) % COLS * CELL_W, y = TOP + 1 + (i - first) / COLS * CELL_H;

            if (i == at) {
                ng_rect(x, y, CELL_W, CELL_H, C_ACCENT);
                ng_rect(x + 1, y + 1, CELL_W - 2, CELL_H - 2, C_SELECT);
            }
            for (j = 0; j < 12; j++) {
                for (k = 0; k < 12; k++) {
                    if (icon[j] >> (11 - k) & 1) {
                        ng_rect(x + 17 + k * 2, y + 10 + j * 2, 2, 2, t ? t->color : 0xF8C);
                    }
                }
            }
            ng_text_mid(&ng_small, x + 2, y + 42, CELL_W - 4, C_TEXT, name);
        }
        ng_show();
        key = ng_key(1000); /* the time in the corner moves */
        if (key == KEY_LEFT) {
            at = at ? at - 1 : n - 1;
        } else if (key == KEY_RIGHT) {
            at = at + 1 < n ? at + 1 : 0;
        } else if (key == KEY_UP && at >= COLS) {
            at -= COLS;
        } else if (key == KEY_DOWN && at + COLS < n) {
            at += COLS;
        } else if (key == NG_RSOFT) {
            at = first + COLS * 3 < n ? first + COLS * 3 : 0;
        } else if (is_ok(key)) {
            if (at < apps.n) {
                char path[NAME + 8];

                snprintf(path, sizeof path, "/apps/%s", apps.name[at]);
                run_program(path);
            } else {
                tiles[at - apps.n].open();
            }
        }
    }
}

int main(void)
{
    int tty = open("/dev/tty0", O_RDWR);

    if (ng_open()) {
        return 1;
    }
    /* The screen and the keys are ours, not the console's. */
    if (tty >= 0) {
        ioctl(tty, KDSETMODE, KD_GRAPHICS);
        ioctl(tty, KDSKBMODE, K_OFF);
    }
    home();
    return 0;
}

/* The part of Symbian's window server that a program needs which has the screen
 * for itself, like a game. For kernel.h.
 *
 * Its client library (ws32), the library for drawing (bitgdi), the screen driver
 * (scdv) and the bitmap server (fbserv) are the phone's own. */

#include <linux/input-event-codes.h>
#include <poll.h>

#define WIDTH        176
#define HEIGHT       208
#define TWIPS_X      1984 /* its size in 1/1440 inches */
#define TWIPS_Y      2324
#define UNKNOWN      (-1000)
#define GROUP        100    /* a window group's number for other programs is its handle and this */
#define REPEAT_FIRST 600000 /* microseconds until a key repeats, and from then on */
#define REPEAT_NEXT  166666

enum
{
    WINDOW_GROUP = 1,
    WINDOW,
    SCREEN,
    DIRECT /* drawing without the server */
};

static struct window
{
    int type;
    struct object *session;
    u32 parent, client; /* what events for it carry */
    int x, y, width, height, visible;
    u32 mode;
} windows[64];

/* What the server tells a program; TWsEvent */
struct event
{
    u32 type, window;
    u64 time;
    u32 data[6];
};
enum
{
    KEY = 1,
    KEY_IS_UP,
    KEY_IS_DOWN,
    FOCUS_GAINED = 11
};
static struct
{
    struct object *thread;
    u32 *status; /* of who waits for an event */
    struct event event[32];
    u32 first, last;
    int keys; /* Linux's, 0: not open yet */
    u32 modifiers;
    u32 held, scan; /* the key that repeats */
    u64 repeat;     /* when; 0: there is none */
} input;

/* For the phone's window server, which wants the keys as they are: TRawEvent */
static struct
{
    struct object *thread;
    u32 *status, *buffer;
    struct
    {
        u32 type, ticks, data[2];
    } event[32];
    u32 first, last;
} raw;
enum
{
    RAW_KEY_DOWN = 3,
    RAW_KEY_UP = 4
};

static void give_raw_event(void)
{
    u32 *status = raw.status;
    if (status && raw.first != raw.last) {
        memcpy(text_of(raw.buffer), &raw.event[raw.first++ % 32], 16);
        set_length(raw.buffer, 16);
        raw.status = 0;
        done(raw.thread, status, 0);
    }
}

static void put_raw_event(u32 type, u32 data)
{
    if (raw.last - raw.first < 32) {
        raw.event[raw.last % 32].type = type;
        raw.event[raw.last % 32].ticks = ticks();
        raw.event[raw.last++ % 32].data[0] = data;
    }
    give_raw_event();
}

static void open_keys(void)
{
    if (!input.keys) {
        input.keys = open("/dev/input/event0", O_RDONLY | O_NONBLOCK);
        if (input.keys > 0) { /* it gets a signal for each key, and need not look */
            my_syscall3(__NR_fcntl64, input.keys, F_SETOWN, getpid());
            my_syscall3(__NR_fcntl64, input.keys, F_SETFL, O_RDONLY | O_NONBLOCK | FASYNC);
        }
    }
}

static struct object *nobody; /* the window server's thread, as programs see it */
static u32 nothing;

static int new_window(struct object *session, int type, u32 parent)
{
    int i;
    for (i = 0; i < 64; i++) {
        if (!windows[i].type) {
            memset(&windows[i], 0, sizeof windows[i]);
            windows[i].type = type;
            windows[i].session = session;
            windows[i].parent = parent;
            windows[i].width = WIDTH;
            windows[i].height = HEIGHT;
            windows[i].visible = 1;
            windows[i].mode = 10;
            return i + 1;
        }
    }
    return E_NO_MEMORY;
}

static void put_event(u32 type, u32 code, u32 scan, u32 repeats)
{
    struct event *e = &input.event[input.last % 32];
    int i;

    for (i = 0; i < 64 && windows[i].type != WINDOW_GROUP; i++) {
    }
    if (i == 64 || input.last - input.first == 32) {
        return;
    }
    memset(e, 0, sizeof *e);
    e->type = type;
    e->window = windows[i].client;
    e->time = utc();
    e->data[0] = code;
    e->data[1] = scan;
    e->data[2] = input.modifiers | (type == KEY); /* it may repeat */
    e->data[3] = repeats;
    input.last++;
    if (input.status) {
        u32 *status = input.status;
        input.status = 0;
        done(input.thread, status, 0);
    }
}

/* The keys since the last time. The red key ends the program. */
static void read_keys(void)
{
    static const struct
    {
        u16 linux_code, scan, code;
    } keys[] = {
        { KEY_LEFT, 0x0e, 0xf807 },
        { KEY_RIGHT, 0x0f, 0xf808 },
        { KEY_UP, 0x10, 0xf809 },
        { KEY_DOWN, 0x11, 0xf80a },
        { KEY_ENTER, 0xa7, 0xf845 },
        { KEY_F1, 0xa4, 0xf842 },
        { KEY_F2, 0xa5, 0xf843 },
        { KEY_BACKSPACE, 0x01, 0x08 },
        { KEY_LEFTSHIFT, 0x12, 0xf80b },
        { KEY_MENU, 0xb4, 0xf852 },
        { KEY_SEND, 0xc4, 0xf862 },
        { KEY_NUMERIC_STAR, 0x2a, 0x2a },
        { KEY_NUMERIC_POUND, 0x7f, 0x23 },
        { KEY_0, 0x30, 0x30 },
    };
    struct
    {
        u32 time[2];
        u16 type, code;
        int value;
    } e;
    u32 i, scan, code;
    int is;

    is = keys_there;
    keys_there = 0;
    while (is && input.keys > 0 && read(input.keys, &e, sizeof e) == sizeof e) {
        if (e.type != EV_KEY || e.value > (forget_keys ? 0 : 1)) {
            continue;
        }
        if (e.code == KEY_END && e.value) {
            ended(0);
        }
        scan = code = 0;
        if (e.code >= KEY_1 && e.code <= KEY_9) {
            scan = code = (u32)('1' + e.code - KEY_1);
        }
        for (i = 0; i < sizeof keys / sizeof keys[0]; i++) {
            if (keys[i].linux_code == e.code) {
                scan = keys[i].scan;
                code = keys[i].code;
            }
        }
        if (scan && with_interface) {
            put_raw_event(e.value ? RAW_KEY_DOWN : RAW_KEY_UP, scan);
        } else if (scan) {
            if (e.code == KEY_LEFTSHIFT) {
                input.modifiers = e.value ? 0x500 : 0;
            }
            put_event(e.value ? KEY_IS_DOWN : KEY_IS_UP, 0, scan, 0);
            input.repeat = 0;
            if (e.value) {
                put_event(KEY, code, scan, 0);
                input.held = code;
                input.scan = scan;
                input.repeat = e.code == KEY_LEFTSHIFT ? 0 : now() + REPEAT_FIRST;
            }
        }
    }
    forget_keys = 0;
    if (input.repeat && now() >= input.repeat) {
        if (input.first == input.last) { /* not faster than the program takes them */
            put_event(KEY, input.held, input.scan, 1);
        }
        input.repeat = now() + REPEAT_NEXT;
    }
}

/* Until there is a key, or for some microseconds */
static void wait_for_keys(u32 time)
{
    struct pollfd p = { input.keys, POLLIN, 0 };
    if (input.keys <= 0 || time < 2000) {
        usleep(time);
    } else {
        keys_there |= poll(&p, 1, (int)((time * 65) >> 16)) > 0; /* rather less than a 1000th */
    }
    read_keys();
}

#define SCREEN_SIZE ((WIDTH * HEIGHT * 2 + 0xfff) & ~0xfff)
#define FRAME_TOP   48 /* lines for the status bar and the title */

static struct
{
    u32 at;
    int device, hidden;
    int counts; /* pictures a second are to be shown */
    int plain;  /* the memory is mapped as it is: lcd.c sees only pictures it is told of */
    u64 looked, ready;
} display;

/* After a picture, a program waits as on Symbian until the display has it. That is
 * only needed if it draws on the next one in that time. Most games have their own
 * memory for that, and copy it when it is done. So now and then the screen may not
 * be written to, which tells when the program does. */
#define DISPLAY_TIME 5600 /* microseconds */
static struct
{
    int armed, pictures, later; /* later: so often in a row was it long after */
} touch;

static void let_touch(void)
{
    if (touch.armed) {
        touch.armed = 0;
        protect((void *)display.at, SCREEN_SIZE, PROT_READ | PROT_WRITE);
    }
}

static int screen_touched(u32 at)
{
    if (!touch.armed || at - display.at >= SCREEN_SIZE) {
        return 0;
    }
    let_touch();
    touch.later = now() - display.ready > DISPLAY_TIME + 10000 ? touch.later + 1 : 0;
    return 1;
}

/* Another picture is ready: is there no need to wait? */
static int no_touch(void)
{
    if (!display.plain) {
        touch.later = 0;
        return 0;
    }
    if (!(touch.pictures++ & 15) && !touch.armed) {
        touch.armed = 1;
        protect((void *)display.at, SCREEN_SIZE, PROT_READ);
        return 0;
    }
    return touch.later > 1 && !touch.armed;
}

static void show_screen(int plain)
{
    touch.armed = 0;
    display.plain = plain;
    map(display.at, SCREEN_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, display.device, plain ? 0x100000 : 0);
}

/* A program that has stopped saying when a picture is ready may draw on */
static void still_ready(void)
{
    if (display.plain && now() - display.ready > 300000) {
        show_screen(0);
        ioctl(display.device, _IO('N', 1), 0);
    }
}

/* An .app is given a screen with a status bar by Symbian's application framework,
 * and the rest in one colour, before it draws anything. That stays hidden, and what the menu shows stays. */
static void look_at_screen(void)
{
    u16 *p = (u16 *)display.at + FRAME_TOP * WIDTH, *end = (u16 *)display.at + WIDTH * HEIGHT, first = *p;
    static u16 line[WIDTH];
    int y;
    display.looked = now();
    while (p < end && *p == first) {
        p++;
    }
    if (p < end) {
        display.hidden = 0;
        lseek(display.device, 0, SEEK_SET);
        for (y = 0; y < HEIGHT; y++) { /* not from this memory at once: it goes with the next step */
            memcpy(line, (u16 *)display.at + y * WIDTH, sizeof line);
            write(display.device, line, sizeof line);
        }
        show_screen(0);
    }
}

/* A number of the menu's settings, by its name and the tab behind it */
static int setting(const char *name, int otherwise)
{
    static char b[1024];
    int fd = open("/card/nglinux/settings.txt", O_RDONLY), n = fd < 0 ? 0 : (int)read(fd, b, sizeof b - 1);
    char *at;
    if (fd >= 0) {
        close(fd);
    }
    b[n > 0 ? n : 0] = 0;
    at = strstr(b, name);
    return at ? atoi(at + strlen(name)) : otherwise;
}

/* The screen has the format of Symbian's 4096 colours, 16 bits each. The picture
 * begins 32 bytes after the address that a program gets. */
static u32 screen(void)
{
    if (!display.at) {
        display.device = open("/dev/fb0", O_RDWR);
        display.at = (u32)map(0, SCREEN_SIZE + 0x2000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) + 0x1000;
        display.counts = setting("fps\t", 0) == 1;
        display.hidden = with_interface;
        if (!display.hidden) {
            show_screen(0);
        }
    }
    return display.at - 32;
}

/* How many pictures there were in the last second, in the upper right corner */
static void count_picture(void)
{
    static const u16 digits[] = { 0x7b6f, 0x2c97, 0x73e7, 0x73cf, 0x5bc9, 0x79cf, 0x79ef, 0x7249, 0x7bef, 0x7bcf }; /* 3 x 5 */
    static u64 since_when;
    static u32 count, shown;
    u64 time = now();
    u16 *to;
    u32 n, i, k;
    count++;
    if (time - since_when >= 1000000) {
        shown = time - since_when < 2000000 ? count : 0;
        since_when = time;
        count = 0;
    }
    for (n = shown > 99 ? 99 : shown, k = 0; k < 2; k++, n /= 10) {
        to = (u16 *)display.at + WIDTH - 10 - 8 * k;
        for (i = 0; i < 8 * 12; i++) {
            u32 x = i & 7, y = i >> 3;
            int on = x < 6 && y && y < 11 && digits[n % 10] >> (14 - ((y - 1) / 2 * 3 + x / 2)) & 1;
            to[y * WIDTH + x] = on ? 0xff0 : 0;
        }
    }
}

/* A program has finished a picture */
static void picture_ready(void)
{
    if (display.hidden) {
        look_at_screen();
    }
    if (!display.hidden && display.at) {
        if (display.counts) {
            count_picture();
        }
        if (!display.plain && now() - display.ready < 200000) { /* one after the other */
            show_screen(1);
        }
        display.ready = now();
        ioctl(display.device, _IO('N', 1), 0); /* FBIO_NGAGE_READY of lcd.c */
    }
}

/* The screen's driver. scdv draws into the memory itself and says then which
 * lines have changed, which Linux notices anyway. */
static int screen_driver(u32 number, u32 *a)
{
    if (number != 0x10002 && number != 0x1000d && number != 0x2001 && number != 0x2002 && number != 0x100d) {
        say("screen driver: request %x is missing: %x\n", number, a ? a[0] : 0);
    }
    if (number == 0x2002) {
        picture_ready();
        /* On Symbian the thread waits until the display
         * has it, and games count on threads of a lower priority, such as one
         * that mixes the sound, to run in that time. */
        start_timer(&current->timer, now() + DISPLAY_TIME, 0);
        current->timer.early = no_touch() ? now() : 0; /* at once if nobody else runs */
        wait_for(0);
    }
    return 0;
}

static void reply_with(u32 *reply, const void *value, int n)
{
    if (reply) {
        n = n > (int)reply[1] ? (int)reply[1] : n;
        memcpy(text_of(reply), value, (u32)n);
        set_length(reply, n);
    }
}

static int session_command(struct object *session, int number, u32 *a, u32 *reply)
{
    static const struct event no_event;
    static const u32 colours[] = { 4096, 0, 10 }, repeat[] = { REPEAT_FIRST, REPEAT_NEXT };
    int i;
    switch (number) {
    case 0x05: /* tell me when there is an event */
        read_keys();
        if (input.first != input.last) {
            done(current, (u32 *)a[0], 0);
        } else {
            input.thread = current;
            input.status = (u32 *)a[0];
        }
        return 0;
    case 0x06:
        if (input.status) {
            u32 *status = input.status;
            input.status = 0;
            done(input.thread, status, (u32)E_CANCEL);
        }
        return 0;
    case 0x07:
        reply_with(reply, input.first == input.last ? &no_event : &input.event[input.first % 32], sizeof(struct event));
        input.first += input.first != input.last;
        return 0;
    case 0x12:
        reply_with(reply, repeat, 8);
        return 0;
    case 0x15:
        i = new_window(session, WINDOW_GROUP, 0);
        if (i > 0) {
            windows[i - 1].client = a[0];
            open_keys();
            put_event(FOCUS_GAINED, 0, 0, 0);
        }
        return i;
    case 0x16:
        i = new_window(session, WINDOW, a[0]);
        if (i > 0) {
            windows[i - 1].client = a[1];
        }
        return i;
    case 0x19:
        return new_window(session, SCREEN, 0);
    case 0x26: /* the group with the keys */
        for (i = 0; i < 64 && windows[i].type != WINDOW_GROUP; i++) {
        }
        return i < 64 ? i + 1 + GROUP : 0;
    case 0x31:
        return (int)input.modifiers;
    case 0x3d: /* how many colours and greys, and as what mode */
        reply_with(reply, colours, 12);
        return 10;
    case 0x37: /* an event from the program: SDL only keeps the light on with it */
        return 0;
    case 0x3e: /* so many kinds of colours */
        return 1;
    case 0x4f:
        return new_window(session, DIRECT, 0);
    }
    return UNKNOWN;
}

static int screen_command(int number, u32 *reply)
{
    static const u32 size[] = { WIDTH, HEIGHT, 0 }, all[] = { WIDTH, HEIGHT, TWIPS_X, TWIPS_Y, 0 };
    switch (number) {
    case 0x02:
        reply_with(reply, all + 2, 8);
        return 0;
    case 0x03:
        reply_with(reply, size, 8);
        return 0;
    case 0x09:
        return 10; /* 4096 colours */
    case 0x12:     /* so many modes */
        return 1;
    case 0x10:
        reply_with(reply, all, 20);
        return 0;
    case 0x11:
        reply_with(reply, size, 12);
        return 0;
    }
    return UNKNOWN;
}

static int window_command(struct window *w, int number, u32 *a, u32 *reply)
{
    switch (number) {
    case 0x01:
        w->x = (int)a[0];
        w->y = (int)a[1];
        w->width = (int)a[2];
        w->height = (int)a[3];
        return 0;
    case 0x08:
        w->x = (int)a[0];
        w->y = (int)a[1];
        return 0;
    case 0x03:
        return 0;
    case 0x05: /* its place in the order, its name, its background */
    case 0x06:
    case 0x3d:
    case 0x1d:
    case 0x26:
        return 0;
    case 0x09:
    case 0x0a:
        w->width = (int)a[0];
        w->height = (int)a[1];
        return 0;
    case 0x0b:
        reply_with(reply, &w->x, 8);
        return 0;
    case 0x0c:
        reply_with(reply, &w->width, 8);
        return 0;
    case 0x0d: /* it is ready */
        return 0;
    case 0x1f:
        w->visible = (int)a[0];
        return 0;
    case 0x40:
    case 0x61:
        return (int)w->mode;
    case 0x57:
        return (int)(w - windows) + 1 + GROUP;
    }
    return UNKNOWN;
}

/* Drawing on the screen without the server. It is asked for the part of the
 * window that can be seen, and would say when that changes, which it never does. */
static int direct_command(int number, u32 *reply)
{
    static const u32 all[] = { 0, 0, WIDTH, HEIGHT };
    u32 d[2];
    switch (number) {
    case 0x01: /* the server's thread, and where it waits for the answer */
        if (!nobody) {
            nobody = new_object(THREAD, 0);
            nobody->refs = 1;
            nobody->exit = 0; /* so nothing is told to it */
        }
        d[0] = (u32)(nobody - objects) + 1;
        d[1] = (u32)&nothing;
        reply_with(reply, d, 8);
        return 0;
    case 0x02:
        return 1; /* so many rectangles */
    case 0x04:
        reply_with(reply, all, 16);
        return 0;
    case 0x03:
    case 0x05:
        return 0;
    }
    return UNKNOWN;
}

static int window_server(struct object *session, u32 number, u32 *a)
{
    u32 *d, *reply, handle = 0;
    u8 *p, *end;
    int r = 0;

    if (number || !a) {
        return 0; /* the connection itself */
    }
    d = (u32 *)a[0];
    reply = (u32 *)a[1];
    p = (u8 *)text_of(d);
    end = p + length_of(d);
    while (p + 4 <= end) {
        u16 h[2];
        u32 data[8];
        struct window *w;
        int i, n;
        memcpy(h, p, 4);
        p += 4;
        if (h[0] & 0x8000) {
            memcpy(&handle, p, 4);
            p += 4;
        }
        memset(data, 0, sizeof data);
        memcpy(data, p, h[1] < sizeof data ? h[1] : sizeof data);
        p += h[1];
        n = h[0] & 0x7fff;
        w = handle - 1 < 64 && windows[handle - 1].type ? &windows[handle - 1] : 0;
        if (w && !n) {
            w->type = 0;
            r = 0;
            continue;
        }
        r = !w                  ? session_command(session, n, data, reply)
            : w->type == SCREEN ? screen_command(n, reply)
            : w->type == DIRECT ? direct_command(n, reply)
                                : window_command(w, n, data, reply);
        if (r == UNKNOWN) {
            r = 0;
            say("window server: request %x for type %d is missing, %u bytes:", n, w ? w->type : 0, h[1]);
            for (i = 0; i < 8 && i * 4 < h[1]; i++) {
                say(" %x", data[i]);
            }
            say(reply ? ", with a reply of %d\n" : "\n", reply ? (int)reply[1] : 0);
        }
    }
    return r;
}

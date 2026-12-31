/* Servers that a program starts itself, and the part of Symbian's loader that
 * finds libraries in the phone's flash. For kernel.h. */

enum
{
    E_OVERFLOW = -9,
    E_SERVER_TERMINATED = -15,
    E_BAD_DESCRIPTOR = -38,
    CONNECT = -1,
    DISCONNECT = -2
};

/* --- A program's own servers --- */

/* A message on its way. A server gets the function, the four values, the client's
 * thread, what it gave for the session, and the message's number. */
static struct message
{
    int state; /* 0: free, 1: waits for the server, 2: the server has it, 3: later once more */
    struct object *server, *session, *thread;
    u32 *status; /* 0: nobody waits for the answer */
    u32 function, a[4], order;
} messages[64];
static u32 messages_sent;

static void deliver(struct object *server)
{
    struct message *m, *next = 0;
    u32 *to = (u32 *)server->size;

    if (!server->base) {
        return; /* it does not receive now */
    }
    for (m = messages; m < messages + 64; m++) {
        if (m->state == 1 && m->server == server && (!next || (int)(m->order - next->order) < 0)) {
            next = m;
        }
    }
    if (!next) {
        return;
    }
    next->state = 2;
    to[0] = next->function;
    memcpy(to + 1, next->a, 16);
    to[5] = OBJECT_HANDLE | (u32)(next->thread - objects);
    to[6] = next->session ? next->session->base : 0;
    to[7] = (u32)(next - messages) + 1;
    to = (u32 *)server->base;
    server->base = 0;
    done(server->owner, to, 0);
}

static int send(struct object *server, struct object *session, u32 function, u32 *a, u32 *status)
{
    struct message *m;

    if (server->type != SERVER) {
        return E_SERVER_TERMINATED;
    }
    for (m = messages; m < messages + 64 && m->state; m++) {
    }
    if (m == messages + 64) {
        return E_NO_MEMORY;
    }
    memset(m, 0, sizeof *m);
    m->state = 1;
    m->server = server;
    m->session = session;
    m->thread = current;
    m->status = status;
    m->function = function;
    m->order = messages_sent++;
    if (a) {
        memcpy(m->a, a, 16);
    }
    deliver(server);
    return 0;
}

static int is_text(const u16 *name, int n, const char *text)
{
    int i;
    for (i = 0; i < n && text[i] == (char)name[i]; i++) {
    }
    return i == n && !text[i];
}

/* Symbian's SystemAgent keeps the phone's state, which the phone's own programs tell
 * it. They do not run here, so it says "unknown" (-19), and Pathway to Glory stays
 * silent because it is not told that there is no call. Instead: what it says on
 * Symbian while nothing happens [states.cpp in the emulator] */
static int phone_state(u32 uid)
{
    enum
    {
        NO = -19
    };
    static const int state[] = { /* from 0x100052c5: phone on, SIM card, network, its strength, charger,
                                    battery, no call, ... */
                                 1, 0, 0, 3, 1, 2, 0, NO, 0, 0, NO, 0, NO, 703171, 7, 7, 0, NO, 0, NO, NO, 0, 0, 0, 0, NO, 0, NO, NO, NO, NO, 0, NO, NO, NO, 1, 7, 1, NO, NO, NO, NO, NO, 0, NO, 0
    };
    static const int nokia[] = { 2, 0, 0, NO, 0 }; /* from 0x101f5ce2 */

    return uid - 0x100052c5 < sizeof state / sizeof *state   ? state[uid - 0x100052c5]
           : uid - 0x101f5ce2 < sizeof nokia / sizeof *nokia ? nokia[uid - 0x101f5ce2]
                                                             : NO;
}

/* An event of the window server for the game: the one that it is in front (11), or
 * behind (10), with its time after the handle. On Symbian the application framework
 * runs before any game; here it starts with it, and its windows are in front for a
 * moment. The game learns all of that later, with its first event, and The Elder
 * Scrolls Travels ends when it is behind. So what is older than that is nothing (0). */
static void hide_old_focus(u32 *event)
{
    static u64 first;
    u64 at;

    if (*event != 10 && *event != 11) {
        return;
    }
    memcpy(&at, event + 2, 8);
    if (!first) {
        first = utc();
        *event = 11;
    } else if (at < first) {
        *event = 0;
    }
}

/* With a game's empty C: the phone's MailInit.exe makes its accounts now, and locks
 * the folder for new messages for some seconds. Call of Duty's library for the Arena
 * writes a message there when the game starts, was refused, and the game ended. So a
 * game's request that is refused then comes once more after that. Returns whether
 * it does. */
static int mail_is_locked(struct message *m, int result)
{
    enum
    {
        LOCK = 14,
        UNLOCK = 15
    };
    static int locked;
    struct message *w;

    if (area_of(m->thread->process) == GAME) {
        if (locked && result == E_ACCESS_DENIED) {
            m->state = 3;
        }
        return m->state == 3;
    }
    if (m->function == LOCK && !result) {
        locked = 1;
    } else if (locked && (m->function == UNLOCK || m->function == (u32)DISCONNECT)) {
        locked = 0;
        for (w = messages; w < messages + 64; w++) {
            if (w->state == 3) {
                w->state = 1;
                w->order = messages_sent++;
            }
        }
    }
    return 0;
}

static int complete(u32 number, u32 result)
{
    struct message *m = &messages[number - 1];
    if (number - 1 >= 64 || m->state != 2) {
        return E_BAD_HANDLE;
    }
    if (!result && !m->function && m->status && m->a[1] && is_text(m->server->name, m->server->length, "SystemAgent")) {
        u32 *state = text_of((u32 *)m->a[1]);
        if (*state == (u32)-19) {
            *state = (u32)phone_state(m->a[0]);
        }
    }
    if (!result && !m->function && m->a[1] && area_of(m->thread->process) == GAME && is_text(m->server->name, m->server->length, "Windowserver") && length_of((u32 *)m->a[1]) == 40) {
        hide_old_focus(text_of((u32 *)m->a[1]));
    }
    /* News about messages. With a game's empty C:, the phone's MailInit.exe makes its
     * accounts now, and not when the phone was new. Rayman 3 takes them for a message,
     * says so and ends. Accounts are in the root, where no message is. */
    if (!result && m->function == 0xb && m->a[0] && area_of(m->thread->process) == GAME && is_text(m->server->name, m->server->length, "MsvServer")) {
        enum
        {
            CREATED = 1,
            CHANGED = 2,
            ROOT = 0x1000
        };
        u32 *news = text_of((u32 *)m->a[0]);
        if (news[0] == CREATED && news[1] == ROOT) {
            news[0] = CHANGED;
        }
    }
    if (is_text(m->server->name, m->server->length, "MsvServer") && mail_is_locked(m, (int)result)) {
        return 0;
    }
    m->state = 0;
    if (m->status) {
        done(m->thread, m->status, result);
    }
    return 0;
}

/* The last handle for a session is closed: the server hears of it */
static void end_own_session(struct object *session)
{
    struct message *m;
    u32 its = session->base;

    for (m = messages; m < messages + 64; m++) {
        if ((m->state == 1 || m->state == 3) && m->session == session) {
            m->state = 0;
        } else if (m->session == session) {
            m->session = 0; /* its answer still comes: High Seize waits for that */
        }
    }
    if (its && session->owner->type == SERVER) {
        /* The session's place is free now, so the message has to keep the number */
        static struct object gone[16];
        static u32 next;
        struct object *o = &gone[next++ % 16];
        o->base = its;
        send(session->owner, o, (u32)DISCONNECT, 0, 0);
    }
}

static void end_server(struct object *server)
{
    struct message *m;
    for (m = messages; m < messages + 64; m++) {
        if (m->state && m->server == server) {
            m->state = 0;
            if (m->status) {
                done(m->thread, m->status, (u32)E_SERVER_TERMINATED);
            }
        }
    }
}

/* Between a client's and a server's descriptors: which one, the other, from where */
static int copy_text(u32 *r, int write_it, int wide)
{
    u32 *client = (u32 *)r[0], *own = (u32 *)r[1];
    int at = (int)r[2], n;

    if (!client || (write_it && *client >> 28 != 1 && *client >> 28 != 2 && *client >> 28 != 3 && *client >> 28 != 4)) {
        return E_BAD_DESCRIPTOR;
    }
    if (at < 0) {
        return E_ARGUMENT;
    }
    if (write_it) {
        n = length_of(own);
        if (at + n > (int)client[1]) {
            return E_OVERFLOW;
        }
        memcpy((u8 *)text_of(client) + (at << wide), text_of(own), (u32)n << wide);
        set_length(client, at + n);
        return 0;
    }
    n = length_of(client) - at;
    n = n<0 ? 0 : n>(int) own[1] ? (int)own[1]
                                 : n;
    memcpy(text_of(own), (u8 *)text_of(client) + (at << wide), (u32)n << wide);
    set_length(own, n);
    return 0;
}

/* --- Libraries --- */

/* The file of a loader's request. The request begins with the UIDs it must have. */
static u32 *file_of(u32 *info) { return (u32 *)((u8 *)text_of(info) + 0x50); }

static int give_loaded(struct object *o, u32 *info)
{
    u32 d[2] = { 0, 0 };
    int error = give(o, d, 0);
    ((u32 *)text_of(info))[0x674 / 4] = d[1];
    return error;
}

/* Where the header of this program or library is, or 0. With a folder in the name
 * it is only searched there. */
static u32 header_of(const u16 *name, int n, const char *folder, int *error)
{
    char path[PATH_SIZE], file[80];
    int i, k = 0;

    *error = E_NOT_FOUND;
    for (i = 0; i < n; i++) {
        k = name[i] == '\\' ? i + 1 : k;
    }
    if (k && n > 3 && name[1] == ':') {
        if (upper(name[0]) == 'Z') {
            return in_rom(name, n);
        }
        return linux_path(path, name, n) ? 0 : load_module(path, error);
    }
    name += k;
    n -= k;
    i = (int)rom_file(rom_path(folder), name, n);
    if (i || n >= (int)sizeof file) {
        return (u32)i;
    }
    for (i = 0; i < n; i++) {
        file[i] = (char)name[i];
    }
    file[n] = 0;
    return find_module(file, error);
}

/* In the folders that the program names, with ; between them. One without a drive
 * is searched on all that have libraries. */
static u32 in_folders(const u16 *folders, int length, const u16 *file, int file_length)
{
    static const char drive[] = "CEZ";
    u16 name[MAX_NAME];
    int from, to, n, k, error;
    u32 at;

    for (from = 0; from < length; from = to + 1) {
        for (to = from; to < length && folders[to] != ';'; to++) {
        }
        n = to - from;
        if (!n || n + file_length + 3 >= MAX_NAME) {
            continue;
        }
        for (k = 0; k < 3; k++) {
            int whole = n > 1 && folders[from + 1] == ':', m = whole ? 0 : 2;
            name[0] = (u8)drive[k];
            name[1] = ':';
            memcpy(name + m, folders + from, (u32)n * 2);
            m += n;
            if (name[m - 1] != '\\') {
                name[m++] = '\\';
            }
            memcpy(name + m, file, (u32)file_length * 2);
            at = header_of(name, m + file_length, "", &error);
            if (at) {
                return at;
            }
            if (whole) {
                break;
            }
        }
    }
    return 0;
}

static int load_library(u32 *info)
{
    u32 *d = file_of(info), at;
    struct object *o;
    u32 *folder = (u32 *)((u8 *)text_of(info) + 0x460);
    static u16 last[64];
    static int last_length;
    int error, i, n = (int)length_of(d);

    /* Once: without sound a game asks for the same one again and again */
    if (n != last_length || n > 64 || memcmp(last, text_of(d), (u32)n * 2)) {
        say("library ");
        text16(text_of(d), length_of(d));
        last_length = n;
        memcpy(last, text_of(d), (u32)(n < 64 ? n : 64) * 2);
    }
    at = ((u16 *)text_of(d))[1] == ':' ? 0 : in_folders(text_of(folder), length_of(folder), text_of(d), length_of(d));
    if (!at) {
        at = header_of(text_of(d), length_of(d), "system/libs", &error);
    }
    if (is_vibra_driver(text_of(d), length_of(d))) {
        at = vibra_driver();
    }
    if (at && at == rom_path("system/media/SoundDevice.mda")) {
        /* The media server's way to the phone's sound hardware, which is Linux'
         * here. Programs get their sound from sound.h. */
        at = 0;
        error = E_NOT_FOUND;
    }
    if (!at) {
        return error;
    }
    for (i = 0; i < 3; i++) {
        /* None on one of the sides is no difference, as in Symbian's loader (EFile.exe) */
        u32 wanted = ((u32 *)text_of(info))[i], is = ((u32 *)at)[i];
        if (wanted && is && wanted != is) {
            return E_NOT_SUPPORTED;
        }
    }
    o = new_object(LIBRARY, 0);
    if (!o) {
        return E_NO_MEMORY;
    }
    o->base = at;
    set_name(o, d);
    return give_loaded(o, info);
}

/* Starts a program as a process of its own: another thread here, as all of them
 * share the memory. Its header is at "at"; the thread waits until it is resumed. */
/* With ENOS, 0x80200000 and what follows is the kernel's, which has some pages there
 * for a program that asks for them (enos-vars.c). */
static int high_variables(u32 at)
{
    static int there;
    int fd;

    if (at >= 0x80000000 && !there) {
        fd = open("/dev/symbian-vars", O_RDWR);
        there = fd >= 0 && mmap(0, 6 * 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) != MAP_FAILED ? 1 : -1;
        if (fd >= 0) {
            close(fd);
        }
    }
    return at >= 0x80000000 && there == 1;
}

static struct object *start(u32 at, const u16 *file, int length, const u16 *command, int command_length)
{
    static u32 started[8]; /* those with variables, which are at a fixed place */
    u32 *h = (u32 *)at;
    struct object *p, *t;
    struct program *g;
    char number[20];
    int i, k, n;

    for (g = programs + 1; g < programs + PROCESSES && g->length; g++) {
    }
    p = g < programs + PROCESSES ? new_object(PROCESS, 0) : 0;
    t = p ? new_object(THREAD, 0) : 0;
    if (!t) {
        if (p) {
            p->type = FREE;
        }
        return 0;
    }
    if (h[ROM_DATA_SIZE] + h[ROM_BSS] && at >= ROM) {
        for (i = 0; i < 8 && started[i] && started[i] != at; i++) {
        }
        if (i < 8 && !started[i]) {
            started[i] = at;
            if (!high_variables(h[ROM_DATA_BASE])) {
                map(h[ROM_DATA_BASE] & ~0xfffu, (h[ROM_DATA_SIZE] + h[ROM_BSS] + 0x1fff) & ~0xfffu, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
            }
        }
        memcpy((void *)h[ROM_DATA_BASE], (void *)h[ROM_DATA], h[ROM_DATA_SIZE]);
        memset((void *)(h[ROM_DATA_BASE] + h[ROM_DATA_SIZE]), 0, h[ROM_BSS]);
    }
    length = length < 255 ? length : 255;
    command_length = command_length < 255 ? command_length : 255;
    memcpy(g->file, file, (u32)length * 2);
    memcpy(g->command, command, (u32)command_length * 2);
    g->length = length;
    memcpy(g->uids, h, 12);
    g->command_length = command_length;
    for (i = k = 0; i < length; i++) {
        k = file[i] == '\\' ? i + 1 : k;
    }
    for (n = 0; k < length && file[k] != '.' && n < NAME - 20; k++) {
        p->name[n++] = file[k];
    }
    snprintf(number, sizeof number, "[%08x]0001", h[2]);
    for (i = 0; number[i]; i++) {
        p->name[n++] = (u8)number[i];
    }
    p->length = n;
    p->program = g;
    p->owner = t;
    t->process = p;
    p->refs = 1;
    memcpy(t->name, main_name, sizeof main_name);
    t->length = 4;
    t->refs = 1;
    t->size = (h[ROM_STACK] + 0x5fff) & ~0xfffu; /* Linux's signals take some of it, too */
    t->exit = EXIT_PENDING;
    t->priority = NORMAL;
    t->suspended = 1;
    t->ready = 1;
    t->function = h[ROM_ENTRY];
    t->heap_min = h[ROM_HEAP_MIN];
    t->heap_max = h[ROM_HEAP_MAX] < HEAP_MOST ? h[ROM_HEAP_MAX] : HEAP_MOST;
    place_stack(t, area_of(p));
    begin_at(t);
    return t;
}

/* A program of the phone with a server, which runs at once */
static struct object *start_server(const char *file)
{
    u32 at = rom_path(file), i;
    u16 name[80];
    struct object *t;

    for (i = 0; file[i] && i < 77; i++) {
        name[i + 3] = file[i] == '/' ? '\\' : (u8)file[i];
    }
    name[0] = 'Z';
    name[1] = ':';
    name[2] = '\\';
    t = at ? start(at, name, (int)i + 3, name, 0) : 0;
    if (t) {
        say("%s starts\n", file);
        t->priority = NORMAL + 20;
        t->suspended = 0;
        changed = 1;
    }
    return t;
}

/* RProcess::Create() */
static int load_program(u32 *info, u32 *command)
{
    static const u16 starter[] = { 'S', 'T', 'A', 'R', 'T', 'E', 'R', '.', 'E', 'X', 'E' };
    u32 *d = file_of(info), at;
    u16 *name = text_of(d);
    int n = length_of(d), i, error;
    struct object *t;

    at = header_of(name, n, "system/programs", &error);
    if (!at) {
        at = header_of(name, n, "system/libs", &error);
    }
    say(at ? "program " : "no program ");
    text16(name, n);
    if (!at) {
        return error;
    }
    t = start(at, name, n, text_of(command), length_of(command));
    if (!t) {
        return E_NO_MEMORY;
    }
    /* The window server starts Nokia's program that brings up the phone, and wants
     * it to stay. Here everything starts when somebody asks for it. */
    for (i = 0; i < 11 && n >= 11 && upper(name[n - 11 + i]) == starter[i]; i++) {
    }
    t->suspended = i == 11 ? 2 : 1;
    return give_loaded(t->process, info);
}

static int loader(u32 number, u32 *a)
{
    if (number == 2) {
        return load_library((u32 *)a[0]);
    }
    if (number == 1) {
        return load_program((u32 *)a[0], (u32 *)a[1]);
    }
    return number == 0xffffffffu ? 0 : E_NOT_SUPPORTED;
}

/* Servers of the phone, which start when a program wants them. Which is first in
 * the list is only for programs with Symbian's user interface; others have the
 * one in screen.h. */
static struct
{
    const char *name, *file;
    int started;
} phone_servers[] = {
    { "Windowserver", "system/libs/ewsrv.exe", 0 },
    { "Fontbitmapserver", "system/libs/fbserv.exe", 0 },
    /* The network's: a thread that a game's library starts itself, in the process
     * for communication. On Symbian that one runs from the start. */
    { "SocketServer", "system/libs/c32exe.exe", 0 },
    /* Its library starts it itself if it is not there, and then waits for a word
     * from it that it never sends: it runs from the start on a phone, too */
    { "BTServer", "system/programs/btserver.exe", 0 },
};
#define SOCKETS       2
#define PHONE_SERVERS ((int)(sizeof phone_servers / sizeof phone_servers[0]))

/* Who wants a session with a server that is still starting */
static struct
{
    struct object *thread;
    u32 a[4], request, *status;
} waiting[16];

/* A session with a server: this program is the only one here */
static int connect(u32 *a, u32 request)
{
    static const char *const servers[] = { "FileServer", "Windowserver", "Loader", "EtelServer" };
    const u16 *name = text_of((u32 *)a[1]);
    int n = length_of((u32 *)a[1]), i, k;
    struct object *o;

    for (i = 0; i < used; i++) {
        struct object *own = &objects[i];
        if (own->type == SERVER && own->length == n && same(own->name, name, n)) {
            o = new_object(SESSION, 0);
            if (!o) {
                return E_NO_MEMORY;
            }
            o->owner = own;
            return give(o, (u32 *)a[0], request);
        }
    }
    for (k = !with_interface; k < PHONE_SERVERS && !is_text(name, n, phone_servers[k].name); k++) {
    }
    if (k == SOCKETS && phone_servers[k].started == 2) {
        return E_NOT_FOUND; /* now it can start it */
    }
    if (k < PHONE_SERVERS) {
        for (i = 0; i < 16 && waiting[i].thread; i++) {
        }
        if (i == 16) {
            return E_NOT_FOUND;
        }
        if (!phone_servers[k].started) {
            o = start_server(phone_servers[k].file);
            if (!o) {
                return E_NOT_FOUND;
            }
            o->is_network = k == SOCKETS;
            phone_servers[k].started = 1;
        }
        waiting[i].thread = current;
        waiting[i].request = request;
        waiting[i].status = request_status;
        memcpy(waiting[i].a, a, sizeof waiting[i].a);
        current->ready = 0;
        changed = 1;
        return 0;
    }
    for (k = 0; k < 4 && !is_text(name, n, servers[k]); k++) {
    }
    if (k == 4) {
        say("no server ");
        text16(name, n);
        return E_NOT_FOUND;
    }
    o = new_object(SESSION, 0);
    if (!o) {
        return E_NO_MEMORY;
    }
    o->count = k;
    i = k ? 0 : new_session(o);
    if (i) {
        o->type = FREE;
        return i;
    }
    return give(o, (u32 *)a[0], request);
}

static void server_is_there(void)
{
    struct object *server = current;
    int i;
    if (server->is_network) {
        phone_servers[SOCKETS].started = 2;
    }
    for (i = 0; i < 16; i++) {
        if (waiting[i].thread) {
            current = waiting[i].thread;
            waiting[i].thread = 0;
            current->ready = 1;
            changed = 1;
            request_status = waiting[i].status; /* it has 0 from before */
            *request_status = (u32)connect(waiting[i].a, waiting[i].request);
        }
    }
    current = server;
}

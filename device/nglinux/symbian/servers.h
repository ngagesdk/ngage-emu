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
    int state; /* 0: free, 1: waits for the server, 2: the server has it */
    struct object *server, *session, *thread;
    u32 *status; /* 0: nobody waits for the answer */
    u32 function, a[4], order;
} messages[64];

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
    static u32 order;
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
    m->order = order++;
    if (a) {
        memcpy(m->a, a, 16);
    }
    deliver(server);
    return 0;
}

static int complete(u32 number, u32 result)
{
    struct message *m = &messages[number - 1];
    if (number - 1 >= 64 || m->state != 2) {
        return E_BAD_HANDLE;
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
        if (m->state == 1 && m->session == session) {
            m->state = 0;
        } else if (m->session == session) {
            m->session = 0;
            m->status = 0;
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

static int load_library(u32 *info)
{
    u32 *d = (u32 *)((u8 *)text_of(info) + 0x50), at;
    const u16 *name = text_of(d);
    int n = length_of(d), i;
    struct object *o;

    for (i = n; i--;) {
        if (name[i] == '\\' || name[i] == ':') {
            name += i + 1;
            n -= i + 1;
            break;
        }
    }
    say("library ");
    text16(name, n);
    at = rom_file(rom_path("system/libs"), name, n);
    if (!at) {
        return E_NOT_FOUND;
    }
    o = new_object(LIBRARY, 0);
    if (!o) {
        return E_NO_MEMORY;
    }
    o->base = at;
    return give(o, (u32 *)((u8 *)text_of(info) + 0x674), 0);
}

/* Programs of the phone, like its server for serial ports, are not started */
static int loader(u32 number, u32 *a)
{
    if (number == 2) {
        return load_library((u32 *)a[0]);
    }
    if (number == 1) {
        u32 *d = (u32 *)((u8 *)text_of((u32 *)a[0]) + 0x50);
        say("no program ");
        text16(text_of(d), length_of(d));
        return E_NOT_FOUND;
    }
    return number == 0xffffffffu ? 0 : E_NOT_SUPPORTED;
}

/* A program of the phone with a server, as a thread of this program. It must not
 * have variables of its own: they would have no place. */
static struct object *start_server(const char *file, u32 heap)
{
    u32 at = rom_path(file), i;
    struct object *t = at ? new_object(THREAD, 0) : 0;

    if (!t) {
        return 0;
    }
    for (i = 0; file[i] && i < NAME; i++) {
        t->name[i] = (u8)file[i];
    }
    t->length = (int)i;
    t->refs = 1;
    t->size = 0x6000;
    t->base = (u32)map(0, t->size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    protect((void *)t->base, 0x1000, PROT_NONE);
    t->exit = EXIT_PENDING;
    t->priority = NORMAL + 20;
    t->ready = 1;
    t->function = ((u32 *)at)[4];
    t->heap_min = 0x1000;
    t->heap_max = heap;
    begin_at(t);
    changed = 1;
    return t;
}

/* Who wants a session with a server that is still starting */
static struct
{
    struct object *thread;
    u32 a[4], request;
} waiting[4];

/* A session with a server: this program is the only one here */
static int connect(u32 *a, u32 request)
{
    static const char *const servers[] = { "FileServer", "Windowserver", "Loader", "Fontbitmapserver" };
    static int started;
    const u16 *name = text_of((u32 *)a[1]);
    int n = length_of((u32 *)a[1]), i;
    u32 k;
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
    for (k = 0; k < 4; k++) {
        for (i = 0; servers[k][i] && i < n && name[i] == (u8)servers[k][i]; i++) {
        }
        if (!servers[k][i] && i == n) {
            break;
        }
    }
    if (k == 4) {
        say("no server ");
        text16(name, n);
        return E_NOT_FOUND;
    }
    if (k == 3) {
        for (i = 0; i < 4 && waiting[i].thread; i++) {
        }
        if (i == 4 || (!started && !start_server("system/libs/fbserv.exe", 0x100000))) {
            return E_NOT_FOUND;
        }
        started = 1;
        waiting[i].thread = current;
        waiting[i].request = request;
        memcpy(waiting[i].a, a, sizeof waiting[i].a);
        current->ready = 0;
        changed = 1;
        return 0;
    }
    o = new_object(SESSION, 0);
    if (!o) {
        return E_NO_MEMORY;
    }
    o->count = (int)k;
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
    for (i = 0; i < 4; i++) {
        if (waiting[i].thread) {
            current = waiting[i].thread;
            waiting[i].thread = 0;
            ((u32 *)current->sp)[0] = (u32)connect(waiting[i].a, waiting[i].request);
            current->ready = 1;
            changed = 1;
        }
    }
    current = server;
}

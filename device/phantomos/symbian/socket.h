/* Symbian's sockets for PhantomLink's GameComms (link.h), in place of its server for
 * them: a Bluetooth serial connection of Linux. Only what that library uses is here.
 * As sound.h, the program calls these functions like a library's. */
#define AF_BLUETOOTH   31
#define BTPROTO_RFCOMM 3
#define SOCKETS_MAX    2
#define LINK_GAME      "/link.game" /* lets link.c answer the bridge's question for a PIN, see ui/link.h */
#define LINK_ADDRESS   8            /* where the address is in a TBTSockAddr */
#ifndef SOCK_STREAM
#define SOCK_STREAM 1
#endif
#ifndef SOCK_NONBLOCK
#define SOCK_NONBLOCK 04000
#endif

enum
{
    E_DISCONNECTED = -36,
    E_COULD_NOT_CONNECT = -34
};

enum /* what a program asks for */
{
    LINK_CONNECT,
    LINK_READ,
    LINK_WRITE,
    LINK_CANCEL
};

/* Linux's struct sockaddr_rc. Symbian's has the address the other way round. */
struct rfcomm_address
{
    u16 family;
    u8 address[6], channel, unused;
};

static struct link_socket
{
    int used, fd;
    struct object *thread;
    u32 *connecting; /* status words of who waits */
    u32 *reading, *read_to, *read_length;
    u32 *writing, *write_from;
    int written;
} link_sockets[SOCKETS_MAX];

static int link_error(int e) { return e == ENOMEM ? E_NO_MEMORY : e == ECONNRESET || e == ENOTCONN || e == EPIPE ? E_DISCONNECTED
                                                                                                                 : E_COULD_NOT_CONNECT; }

/* The thread has ended, and its memory goes */
static void link_forget(const struct object *t)
{
    struct link_socket *s;

    for (s = link_sockets; s < link_sockets + SOCKETS_MAX; s++) {
        if (s->thread == t) {
            s->connecting = s->reading = s->writing = 0;
        }
    }
}

/* On the kernel's stack: ends what can end now */
static void link_look(void)
{
    struct link_socket *s;

    net_look();
    for (s = link_sockets; s < link_sockets + SOCKETS_MAX; s++) {
        struct pollfd p = { s->fd, 0, 0 };
        u32 *status;
        int n;

        if (!s->used || (!s->connecting && !s->reading && !s->writing)) {
            continue;
        }
        p.events = (short)((s->reading ? POLLIN : 0) | (s->connecting || s->writing ? POLLOUT : 0));
        if (poll(&p, 1, 0) <= 0) {
            continue;
        }
        if (s->connecting) {
            int e = 0, size = sizeof e;
            status = s->connecting;
            s->connecting = 0;
            unlink(LINK_GAME);
            my_syscall5(__NR_getsockopt, s->fd, 1 /* SOL_SOCKET */, 4 /* SO_ERROR */, &e, &size);
            if (e) {
                say("no connection to PhantomLink's bridge: %d\n", e);
            }
            done(s->thread, status, (u32)(e ? link_error(e) : 0));
            continue;
        }
        if (s->writing && (p.revents & (POLLOUT | POLLERR | POLLHUP))) {
            int length = length_of(s->write_from);
            n = (int)write(s->fd, (u8 *)text_of(s->write_from) + s->written, (size_t)(length - s->written));
            if (n >= 0) {
                s->written += n;
            }
            if ((n < 0 && errno != EAGAIN) || s->written >= length) {
                status = s->writing;
                s->writing = 0;
                done(s->thread, status, (u32)(n < 0 ? link_error(errno) : 0));
            }
        }
        if (s->reading && (p.revents & (POLLIN | POLLERR | POLLHUP))) {
            n = (int)read(s->fd, text_of(s->read_to), s->read_to[1]);
            if (n < 0 && errno == EAGAIN) {
                continue;
            }
            if (n > 0) {
                set_length(s->read_to, n);
                *s->read_length = (u32)n;
            }
            status = s->reading;
            s->reading = 0;
            done(s->thread, status, (u32)(n > 0 ? 0 : n ? link_error(errno)
                                                        : E_DISCONNECTED));
        }
    }
}

/* Is there a request that link_look has to see to? */
static int link_waits(void)
{
    int i;
    if (net_waits()) {
        return 1;
    }
    for (i = 0; i < SOCKETS_MAX; i++) {
        if (link_sockets[i].used && (link_sockets[i].connecting || link_sockets[i].reading || link_sockets[i].writing)) {
            return 1;
        }
    }
    return 0;
}

/* On the kernel's stack: a request, or the end of one */
static u32 link_call(u32 what, u32 *a)
{
    struct link_socket *s = &link_sockets[a[0]];
    u32 **wait = what == LINK_CONNECT ? &s->connecting : what == LINK_READ ? &s->reading
                                                                           : &s->writing,
        *status = *wait;

    if (what == LINK_CANCEL) {
        wait = a[1] == LINK_CONNECT ? &s->connecting : a[1] == LINK_READ ? &s->reading
                                                                         : &s->writing;
        status = *wait;
        *wait = 0;
        if (wait == &s->connecting) {
            unlink(LINK_GAME);
        }
        if (status) {
            done(s->thread, status, (u32)E_CANCEL);
        }
        return 0;
    }
    status = (u32 *)a[1];
    *status = PENDING;
    s->thread = current;
    if (what == LINK_READ) {
        s->read_to = (u32 *)a[2];
        s->read_length = (u32 *)a[3];
    } else if (what == LINK_WRITE) {
        s->write_from = (u32 *)a[2];
        s->written = 0;
    } else {
        int fd = open(LINK_GAME, O_WRONLY | O_CREAT, 0600);
        if (fd >= 0) {
            close(fd);
        }
        /* Also if it is done or has failed already: the next look finds out which */
        my_syscall3(__NR_connect, s->fd, a[2], sizeof(struct rfcomm_address));
    }
    *wait = status;
    link_look();
    return 0;
}

/* --- The library's functions. An RSocket here: the number of the socket and one. --- */

static u32 link_nothing(u32 a) { return a; }
static int link_yes(void) { return 0; }
static int link_no(void) { return E_NOT_SUPPORTED; }

static int link_open(u32 *socket, u32 *server, u32 *name)
{
    int i;
    (void)server, (void)name; /* "RFCOMM" */
    for (i = 0; i < SOCKETS_MAX && link_sockets[i].used; i++) {
    }
    if (i == SOCKETS_MAX) {
        return E_NO_MEMORY;
    }
    memset(&link_sockets[i], 0, sizeof link_sockets[i]);
    link_sockets[i].fd = my_syscall3(__NR_socket, AF_BLUETOOTH, SOCK_STREAM | SOCK_NONBLOCK, BTPROTO_RFCOMM);
    if (link_sockets[i].fd < 0) {
        return E_NOT_SUPPORTED;
    }
    link_sockets[i].used = 1;
    socket[0] = (u32)i + 1;
    return 0;
}

static void link_request(u32 what, u32 *socket, u32 b, u32 c, u32 d)
{
    u32 a[4] = { socket[0] - 1, b, c, d };
    if (socket[0] - 1 < SOCKETS_MAX) {
        ask_kernel(LINK, what, (u32)a, 0);
    }
}

/* TBTSockAddr: a descriptor with family, port, then the address, highest byte first */
static void link_connect(u32 *socket, u32 *to, u32 *status)
{
    struct rfcomm_address a = { AF_BLUETOOTH, { 0 }, 0, 0 };
    const u8 *p = text_of(to);
    int i;
    a.channel = p[4];
    for (i = 0; i < 6; i++) {
        a.address[i] = p[LINK_ADDRESS + 5 - i];
    }
    link_request(LINK_CONNECT, socket, (u32)status, (u32)&a, 0);
}
static void link_read(u32 *socket, u32 *to, u32 flags, u32 *status, u32 *length)
{
    (void)flags;
    link_request(LINK_READ, socket, (u32)status, (u32)to, (u32)(length + 2));
}
static void link_write(u32 *socket, u32 *from, u32 *status) { link_request(LINK_WRITE, socket, (u32)status, (u32)from, 0); }
static void link_cancel_connect(u32 *socket) { link_request(LINK_CANCEL, socket, LINK_CONNECT, 0, 0); }
static void link_cancel_read(u32 *socket) { link_request(LINK_CANCEL, socket, LINK_READ, 0, 0); }
static void link_cancel_write(u32 *socket) { link_request(LINK_CANCEL, socket, LINK_WRITE, 0, 0); }
static void link_close(u32 *socket)
{
    link_cancel_connect(socket);
    link_cancel_read(socket);
    link_cancel_write(socket);
    if (socket[0] - 1 < SOCKETS_MAX) {
        close(link_sockets[socket[0] - 1].fd);
        link_sockets[socket[0] - 1].used = 0;
    }
    socket[0] = 0;
}

/* What stands for a function of ESOCK.DLL, 0: its own */
static u32 link_function(u32 ordinal)
{
    switch (ordinal) {
    case 27:
        return (u32)link_cancel_connect;
    case 29:
        return (u32)link_cancel_read;
    case 32:
        return (u32)link_cancel_write;
    case 42:
        return (u32)link_nothing; /* RHostResolver::Close */
    case 45:
        return (u32)link_close;
    case 48:
        return (u32)link_yes; /* RSocketServ::Connect */
    case 49:
        return (u32)link_connect;
    case 85:
        return (u32)link_no; /* RHostResolver::GetHostName */
    case 124:
        return (u32)link_yes; /* RHostResolver::Open */
    case 128:
        return (u32)link_open;
    case 152:
        return (u32)link_read;
    case 201:
        return (u32)link_write;
    }
    return 0;
}

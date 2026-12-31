/* The internet for games with an online mode (N-Gage Arena), through PhantomLink's
 * bridge: there is no TCP/IP on the phone. Connections and datagrams go to the bridge
 * in the messages that it sends to PhantomLink's server itself when a phone with
 * Symbian dials in (gc_net.h, PhantomLink's docs/ARENA.md), and the server answers for
 * all of Arena's computers. Only when a bridge was chosen in "Link".
 *
 * Symbian's own server for sockets keeps all that is not the internet. As in sound.h
 * and socket.h the program calls the functions at the end like a library's; what is
 * marked "On the kernel's stack" is not for it. */
#define AF_INET_SYMBIAN 0x0800
#define NET_SOCKETS     8
#define NET_BUFFER      8192
#define NET_SOCKET      0x7ea50000u /* the handle of a socket that is one of these; Symbian has none like it */
#define NET_ADDRESS     0x0a400001u /* 10.64.0.1: the server, as the bridge says it for all names */
#define NET_OWN_ADDRESS 0x0a400002u /* 10.64.0.2: what the bridge gives a phone with Symbian */
#define NET_RETRY       3000000     /* microseconds until the bridge is tried again */
#define NET_PATIENCE    30000000    /* so long without the server is no connection */
#define NET_REFUSALS    6           /* of the server until it means it */
#define NET_ASK_AGAIN   5000000
#define NET_UNUSED      30000000 /* one that dialled by itself ends when no socket is open for so long */

enum
{
    E_TIMED_OUT = -33,
    E_NAME_NOT_FOUND = -5120,
    STREAM = 1,
    DATAGRAM = 2
};

enum /* what a program asks for */
{
    NET_START, /* the connection to the bridge */
    NET_STOP,
    NET_STATE, /* 1: it is there, 0: not yet, below 0: an error */
    NET_OPEN,
    NET_CONNECT, /* these: socket, status, .. */
    NET_READ,
    NET_WRITE,
    NET_CANCEL, /* socket, which */
    NET_CLOSE,
    NET_ANSWER /* status, result */
};

enum /* how a read ends */
{
    SOME, /* with the first that comes */
    FULL  /* when there is no more room */
};

static struct net_socket
{
    int used, type, local;
    u16 id; /* of a connection: with a count, so that nothing late gets to the next one */
    u8 count, open, ended, broken;
    u32 address;
    u16 port;
    struct object *thread;
    u32 *reading, *read_to, *read_length, *read_from;
    int read_how;
    u32 *writing, *write_from;
    int written;
    u32 write_address;
    u16 write_port;
    u32 first, last; /* in the buffer, which goes round. Datagrams: length, address, port before each */
    u8 buffer[NET_BUFFER];
} net_sockets[NET_SOCKETS];

/* The thread has ended, and its memory goes */
static void net_forget(const struct object *t)
{
    struct net_socket *s;

    for (s = net_sockets; s < net_sockets + NET_SOCKETS; s++) {
        if (s->thread == t) {
            s->reading = s->writing = 0;
        }
    }
}

static struct
{
    int wanted, fd, open, registered, error, by_itself; /* the last: no program asked for it */
    u64 since, again, unused;                           /* wanted since; when to try again; the last socket closed */
    gc_link link;
    u8 out[4096]; /* what Bluetooth did not take yet */
    int waits;
    int refusals;
    u64 ask_again;                            /* when, 0: not */
    u16 part_id, parts, parts_port, parts_to; /* a datagram in pieces */
    int parts_length;
    u8 part[GCN_UDP_MAX];
} net = { .fd = -1 };

/* Without a division of 64 bits, which there is no function for */
static u32 net_ms(void)
{
    static u64 last; /* in microseconds: when it was that time */
    static u32 ms;
    u64 is = now();
    if (is - last > 0x7fffffff) {
        last = is;
    }
    ms += (u32)(is - last) / 1000;
    last += (u32)(is - last) / 1000 * 1000;
    return ms;
}

/* All on the kernel's stack, down to "The library's functions" */

static void net_put(struct net_socket *s, const u8 *p, u32 n)
{
    while (n--) {
        s->buffer[s->last++ % NET_BUFFER] = *p++;
    }
}
static void net_take(struct net_socket *s, u8 *p, u32 n)
{
    while (n--) {
        *p++ = s->buffer[s->first++ % NET_BUFFER];
    }
}
static u32 net_room(struct net_socket *s) { return NET_BUFFER - (s->last - s->first); }

static struct net_socket *net_connection(u16 id)
{
    struct net_socket *s = &net_sockets[id % NET_SOCKETS];
    return (id & 0xff) < NET_SOCKETS && s->used && s->type == STREAM && s->id == id ? s : 0;
}

static void net_flush(void)
{
    int n;
    if (net.waits && net.open) {
        n = (int)write(net.fd, net.out, (size_t)net.waits);
        if (n > 0) {
            net.waits -= n;
            memmove(net.out, net.out + n, (size_t)net.waits);
        }
    }
}

/* What has no room is lost: the link sends it again */
static void net_write(void *ctx, const gc_u8 *data, size_t length)
{
    (void)ctx;
    if (net.waits + length <= sizeof net.out) {
        memcpy(net.out + net.waits, data, length);
        net.waits += (int)length;
    }
    net_flush();
}

static void net_datagram(u32 address, u16 port, u16 to, const u8 *data, u32 length)
{
    struct net_socket *s;
    u8 head[8];
    for (s = net_sockets; s < net_sockets + NET_SOCKETS; s++) {
        if (s->used && s->type == DATAGRAM && s->local == to) {
            if (net_room(s) >= length + sizeof head) { /* else it is lost, as datagrams are */
                memcpy(head, &address, 4);
                memcpy(head + 4, &port, 2);
                head[6] = (u8)length;
                head[7] = (u8)(length >> 8);
                net_put(s, head, sizeof head);
                net_put(s, data, length);
            }
            return;
        }
    }
}

static u32 net_address(const u8 *a) { return (u32)a[0] << 24 | (u32)a[1] << 16 | (u32)a[2] << 8 | a[3]; }

static void net_message(void *ctx, const gc_u8 *d, size_t length)
{
    struct net_socket *s;
    gcn_msg m;
    gc_msg g;

    (void)ctx;
    if (!length) {
        return;
    }
    if (d[0] == GC_MT_REGISTERED && gc_msg_decode(d, length, &g)) {
        /* It keeps a connection that was lost for 20 s, and refuses a phone that it still
         * has, with the same answer as for a wrong access key */
        if (g.u.registered.result == GC_R_REJECTED && ++net.refusals < NET_REFUSALS) {
            net.ask_again = now() + NET_ASK_AGAIN;
            return;
        }
        net.registered = g.u.registered.result == GC_R_OK;
        net.error = net.registered ? 0 : E_COULD_NOT_CONNECT;
        say("PhantomLink's server %s\n", net.registered ? "is there" : "refused");
        return;
    }
    if (!gcn_decode(d, length, &m)) {
        return;
    }
    switch (m.type) {
    case GCN_MT_TCP_DATA:
        s = net_connection(m.id);
        if (s && net_room(s) >= m.len) {
            net_put(s, m.data, m.len);
        }
        return;
    case GCN_MT_TCP_CLOSE:
        s = net_connection(m.id);
        if (s) {
            s->ended = 1;
            s->broken |= m.how == GCN_CLOSE_RESET;
        }
        return;
    case GCN_MT_UDP:
        net_datagram(net_address(m.addr), m.port, m.peer_port, m.data, m.len);
        return;
    case GCN_MT_UDP_PART: /* they come in order */
        if (!m.offset) {
            net.parts = m.part_id;
            net.parts_length = 0;
        }
        if (m.part_id != net.parts || m.offset != net.parts_length || m.offset + m.len > m.total || m.total > sizeof net.part) {
            net.parts_length = -1;
            return;
        }
        memcpy(net.part + m.offset, m.data, m.len);
        net.parts_length += (int)m.len;
        if (net.parts_length == m.total) {
            net_datagram(net_address(m.addr), m.port, m.peer_port, net.part, m.total);
            net.parts_length = -1;
        }
        return;
    }
}

/* No room for it: the bridge keeps it and sends it again */
static int net_can_take(void *ctx, const gc_u8 *d, size_t length)
{
    struct net_socket *s;
    (void)ctx;
    if (length < GCN_HDR_DATA || d[0] != GCN_MT_TCP_DATA) {
        return 1;
    }
    s = net_connection((u16)(d[1] << 8 | d[2]));
    return !s || net_room(s) >= length - GCN_HDR_DATA;
}

static int net_send(const gcn_msg *m)
{
    u8 b[GC_LINK_MAX_MSG];
    size_t n = gcn_encode(m, b, sizeof b);
    return n && gc_link_send(&net.link, b, n, net_ms()) == GC_LINK_OK;
}

static void net_all_break(void)
{
    struct net_socket *s;
    for (s = net_sockets; s < net_sockets + NET_SOCKETS; s++) {
        if (s->used && s->type == STREAM && s->open) {
            s->ended = s->broken = 1;
        }
    }
}

static void net_register(void)
{
    gc_msg m;
    u8 b[256];
    size_t n;

    net.ask_again = 0;
    memset(&m, 0, sizeof m);
    m.type = GC_MT_REGISTER;
    m.u.reg.api = GC_API_ARENA; /* the bridge adds the phone's address */
    strcpy(m.u.reg.name, "N-Gage (Linux)");
    n = gc_msg_encode(&m, b, sizeof b);
    gc_link_send(&net.link, b, n, net_ms());
}

static void net_link_is(void *ctx, int event, int reason)
{
    (void)ctx;
    if (event == GC_LE_UP_FRESH) { /* whoever is there knows nothing of before */
        net_all_break();
        net.registered = 0;
        net_register();
    } else if (event == GC_LE_CLOSED) {
        say("PhantomLink's bridge closed the connection: %d\n", reason);
    }
}

static void net_hang_up(void)
{
    if (net.fd >= 0) {
        close(net.fd);
        net.fd = -1;
        unlink(LINK_GAME);
    }
    net.open = net.waits = 0;
}

static void net_dial(void)
{
    struct rfcomm_address a = { AF_BLUETOOTH, { 0 }, 0, 0 };
    int i, r;

    net.again = now() + NET_RETRY;
    if (!link_bridge(a.address, &a.channel)) {
        net.error = E_NOT_FOUND;
        return;
    }
    net.fd = my_syscall3(__NR_socket, AF_BLUETOOTH, SOCK_STREAM | SOCK_NONBLOCK, BTPROTO_RFCOMM);
    if (net.fd < 0) {
        net.error = E_NOT_SUPPORTED;
        return;
    }
    i = open(LINK_GAME, O_WRONLY | O_CREAT, 0600);
    if (i >= 0) {
        close(i);
    }
    r = my_syscall3(__NR_connect, net.fd, &a, sizeof a);
    if (r < 0 && r != -EINPROGRESS && r != -EAGAIN) {
        net_hang_up();
    }
}

static void net_start(void)
{
    gc_link_cfg cfg;
    gc_link_ops ops = { net_write, net_message, net_link_is, 0, net_can_take };

    if (net.wanted) {
        return;
    }
    gc_link_default_cfg(&cfg, GC_ROLE_DEVICE, 1);
    cfg.rto_ms = 1000; /* as the bridge has it for Bluetooth */
    cfg.ka_ms = 5000;
    cfg.dead_ms = 20000;
    cfg.hello_ms = 2000;
    gc_link_init(&net.link, &cfg, &ops, 0);
    net.wanted = 1;
    net.registered = net.error = net.refusals = 0;
    net.ask_again = 0;
    net.parts_length = -1;
    net.since = now();
    net_dial();
}

static void net_stop(void)
{
    if (net.wanted) {
        if (net.open) {
            gc_link_close(&net.link, GC_LR_LOCAL);
        }
        net_all_break();
        net_hang_up();
        net.wanted = net.registered = net.by_itself = 0;
    }
}

static void net_read_link(void)
{
    struct pollfd p = { net.fd, (short)(net.open ? POLLIN : POLLOUT), 0 };
    u8 b[512];
    u32 id = 0;
    int n;

    if (poll(&p, 1, 0) <= 0) {
        return;
    }
    if (!net.open) {
        int e = 0, size = sizeof e;
        my_syscall5(__NR_getsockopt, net.fd, 1 /* SOL_SOCKET */, 4 /* SO_ERROR */, &e, &size);
        if (e || (p.revents & (POLLERR | POLLHUP))) {
            say("no connection to PhantomLink's bridge: %d\n", e);
            net_hang_up();
            return;
        }
        unlink(LINK_GAME);
        net.open = 1;
        my_syscall3(__NR_getrandom, &id, 4, 4 /* GRND_INSECURE: never wait */);
        gc_link_start(&net.link, id | 1, net_ms());
        return;
    }
    while ((n = (int)read(net.fd, b, sizeof b)) > 0) {
        gc_link_input(&net.link, b, (size_t)n, net_ms());
    }
    if (n == 0 || errno != EAGAIN) {
        say("the connection to PhantomLink's bridge is lost\n");
        net_hang_up();
        gc_link_transport_lost(&net.link, net_ms());
        net.again = now() + 500000;
    }
}

static void net_done(struct net_socket *s, u32 **which, int result)
{
    u32 *status = *which;
    *which = 0;
    done(s->thread, status, (u32)result);
}

/* TSockAddr: a descriptor with family, port, address */
static void net_name(u32 *to, u32 address, u16 port)
{
    u32 *d = text_of(to);
    d[0] = AF_INET_SYMBIAN;
    d[1] = port;
    d[2] = address;
    if (length_of(to) < 12) {
        set_length(to, 12);
    }
}

static void net_try_read(struct net_socket *s)
{
    u32 have = s->last - s->first, room = s->read_to[1], at, n;
    u8 *to = text_of(s->read_to), head[8];

    if (s->type == DATAGRAM) {
        if (have) {
            u32 address, length;
            u16 port;
            net_take(s, head, sizeof head);
            memcpy(&address, head, 4);
            memcpy(&port, head + 4, 2);
            length = head[6] | (u32)head[7] << 8;
            n = length < room ? length : room;
            net_take(s, to, n);
            s->first += length - n; /* a datagram's rest is lost */
            set_length(s->read_to, (int)n);
            if (s->read_from) {
                net_name(s->read_from, address, port);
            }
            net_done(s, &s->reading, 0);
        }
        return;
    }
    at = s->read_how == FULL ? (u32)length_of(s->read_to) : 0;
    n = have < room - at ? have : room - at;
    if (n) {
        net_take(s, to + at, n);
        set_length(s->read_to, (int)(at + n));
        if (s->read_length) {
            *s->read_length = at + n;
        }
        if (s->read_how == SOME || at + n == room) {
            net_done(s, &s->reading, 0);
            return;
        }
    }
    if (s->ended && s->first == s->last) {
        net_done(s, &s->reading, s->broken ? E_DISCONNECTED : E_EOF);
    }
}

static int net_emit(void *ctx, const gc_u8 *d, size_t n) { return (void)ctx, gc_link_send(&net.link, d, n, net_ms()) == GC_LINK_OK; }

static void net_split(u8 *to, u32 address)
{
    int i;
    for (i = 0; i < 4; i++) {
        to[i] = (u8)(address >> (24 - 8 * i));
    }
}

static void net_try_write(struct net_socket *s)
{
    int length = length_of(s->write_from), n;
    const u8 *from = text_of(s->write_from);
    gcn_msg m = { 0 };

    m.id = s->id;
    if (s->type == DATAGRAM) {
        if (!net.registered) { /* it waits for the connection */
            if (net.error) {
                net_done(s, &s->writing, E_NOT_READY);
            }
            return;
        }
        m.type = GCN_MT_UDP;
        net_split(m.addr, s->write_address);
        m.port = s->write_port;
        m.peer_port = (u16)s->local;
        m.data = from;
        m.len = (size_t)length;
        n = length > GCN_UDP_MAX ? E_ARGUMENT : 0;
        if (!n) {
            if (gc_link_free_slots(&net.link) < length / (int)(GC_LINK_MAX_MSG - GCN_HDR_PART) + 1) {
                return;
            }
            gcn_send_udp(&m, GC_LINK_MAX_MSG, ++net.part_id, net_emit, 0);
        }
        net_done(s, &s->writing, n);
        return;
    }
    if (s->broken) {
        net_done(s, &s->writing, E_DISCONNECTED);
        return;
    }
    m.type = GCN_MT_TCP_DATA;
    while (s->written < length) {
        n = length - s->written;
        if (n > (int)(GC_LINK_MAX_MSG - GCN_HDR_DATA)) {
            n = GC_LINK_MAX_MSG - GCN_HDR_DATA;
        }
        m.data = from + s->written;
        m.len = (size_t)n;
        if (gc_link_free_slots(&net.link) < 2 || !net_send(&m)) { /* one stays for the end of a connection */
            return;
        }
        s->written += n;
    }
    net_done(s, &s->writing, 0);
}

/* Called every LINK_TIME while there is a connection */
static void net_look(void)
{
    struct net_socket *s;

    if (!net.wanted) {
        return;
    }
    if (net.fd < 0 && now() > net.again) {
        net_dial();
    }
    if (net.fd >= 0) {
        net_read_link();
    }
    if (net.open) {
        if (net.ask_again && now() > net.ask_again) {
            net_register();
        }
        gc_link_poll(&net.link, net_ms());
        net_flush();
    }
    if (net.registered) {
        net.since = now();
    } else if (!net.error && now() - net.since > NET_PATIENCE) {
        net.error = E_TIMED_OUT;
    }
    if (net.by_itself) { /* and nobody else ends it */
        for (s = net_sockets; s < net_sockets + NET_SOCKETS && !s->used; s++) {
        }
        if (s == net_sockets + NET_SOCKETS && now() - net.unused > NET_UNUSED) {
            net_stop();
            return;
        }
    }
    for (s = net_sockets; s < net_sockets + NET_SOCKETS; s++) {
        if (s->used && s->reading) {
            net_try_read(s);
        }
        if (s->used && s->writing) {
            net_try_write(s);
        }
    }
}

static int net_waits(void) { return net.wanted; }

static u32 net_call(u32 what, u32 *a)
{
    static u16 ports = 49152;
    struct net_socket *s = &net_sockets[a[0] % NET_SOCKETS];
    gcn_msg m = { 0 };
    int i;

    switch (what) {
    case NET_START:
        net_start();
        return 0;
    case NET_STOP:
        net_stop();
        return 0;
    case NET_STATE:
        net_look();
        return (u32)(net.registered ? 1 : net.error);
    case NET_ANSWER:
        done(current, (u32 *)a[0], a[1]);
        return 0;
    case NET_OPEN:
        for (i = 0; i < NET_SOCKETS && net_sockets[i].used; i++) {
        }
        if (i == NET_SOCKETS) {
            return (u32)E_NO_MEMORY;
        }
        s = &net_sockets[i];
        a[1] = s->count + 1u;
        memset(s, 0, (u32)((u8 *)s->buffer - (u8 *)s));
        s->used = 1;
        s->type = (int)a[0];
        s->count = (u8)a[1];
        s->id = (u16)(s->count << 8 | i);
        s->local = ++ports < 49152 ? (ports = 49152) : ports;
        return (u32)i;
    case NET_CONNECT:
        s->address = a[2];
        s->port = (u16)a[3];
        i = 0;
        if (s->type == STREAM) {
            m.type = GCN_MT_TCP_OPEN;
            m.id = s->id;
            net_split(m.addr, s->address);
            m.port = s->port;
            m.peer_port = (u16)s->local;
            i = !net.registered ? E_NOT_READY : s->open || !net_send(&m) ? E_COULD_NOT_CONNECT
                                                                         : 0;
            s->open = !i || s->open;
        }
        /* The server says at once if nobody is there; that ends the connection */
        done(current, (u32 *)a[1], (u32)i);
        return 0;
    case NET_READ:
        s->thread = current;
        s->reading = (u32 *)a[1];
        *s->reading = PENDING;
        s->read_to = (u32 *)a[2];
        s->read_length = (u32 *)a[3];
        s->read_from = (u32 *)a[4];
        s->read_how = (int)a[5];
        set_length(s->read_to, 0);
        if (!s->read_to[1] || (s->type == STREAM && !s->open)) {
            net_done(s, &s->reading, s->read_to[1] ? E_NOT_READY : 0);
        } else {
            net_try_read(s);
        }
        return 0;
    case NET_WRITE:
        s->thread = current;
        s->writing = (u32 *)a[1];
        *s->writing = PENDING;
        s->write_from = (u32 *)a[2];
        s->write_address = a[3];
        s->write_port = (u16)a[4];
        s->written = 0;
        if (s->type == STREAM && (!net.registered || !s->open)) {
            net_done(s, &s->writing, E_NOT_READY);
        } else {
            /* On Symbian the first datagram dials, if the program has not: SSX counts on it */
            if (!net.wanted) {
                net_start();
                net.by_itself = 1;
            }
            net_try_write(s);
        }
        return 0;
    case NET_CANCEL:
        if (a[1] == NET_READ && s->reading) {
            net_done(s, &s->reading, E_CANCEL);
        } else if (a[1] == NET_WRITE && s->writing) {
            net_done(s, &s->writing, E_CANCEL);
        }
        return 0;
    case NET_CLOSE:
        if (s->type == STREAM && s->open && !s->broken && net.registered) {
            m.type = GCN_MT_TCP_CLOSE;
            m.id = s->id;
            m.how = GCN_CLOSE_FIN;
            net_send(&m);
        }
        s->used = 0;
        net.unused = now();
        return 0;
    }
    return 0;
}

/* --- The library's functions --- */

static u32 network_library; /* ESOCK.DLL */

static u32 net_ask(u32 what, u32 a, u32 b, u32 c, u32 d, u32 e, u32 f)
{
    u32 words[6] = { a, b, c, d, e, f };
    return ask_kernel(NETWORK, what, (u32)words, 0);
}
static int net_is_ours(u32 *socket) { return socket[0] - NET_SOCKET < NET_SOCKETS; }
#define NET_OWN(socket)            ((socket)[0] - NET_SOCKET)
#define NET_SYMBIAN(type, ordinal) ((type) export(network_library, ordinal))

typedef int (*net_f1)(u32 *);
typedef int (*net_f3)(u32 *, u32, u32);
typedef int (*net_f4)(u32 *, u32, u32, u32);
typedef int (*net_f5)(u32 *, u32, u32, u32, u32);
typedef int (*net_f6)(u32 *, u32, u32, u32, u32, u32);

/* Many games ask whether the phone has a Bluetooth connection: they look for the
 * protocol L2CAP, open a socket of it and ask for the number of connections. Symbian's
 * Bluetooth does not start here, and The Roots could not be left for the error. There is
 * none, and to say so needs no server. */
#define NET_BLUETOOTH 0x101u
#define NET_L2CAP     0x100u
#define NET_NO_LINKS  0x4c324341u /* such a socket */

static int network_bridge; /* there is one, else only these questions are answered here */

static int net_find_protocol(u32 *server, u32 *name, u32 *about)
{
    if (!is_name(name, "L2CAP")) {
        return NET_SYMBIAN(net_f3, 62)(server, (u32)name, (u32)about);
    }
    about[18] = NET_BLUETOOTH; /* after its name: the family, the type, the protocol */
    about[19] = 5;
    about[20] = NET_L2CAP;
    return 0;
}

static int net_get_option(u32 *socket, u32 option, u32 level, u32 *value)
{
    if (socket[0] != NET_NO_LINKS) {
        return NET_SYMBIAN(net_f4, 87)(socket, option, level, (u32)value);
    }
    memset(text_of(value), 0, (u32)length_of(value));
    return 0;
}

static int net_open(u32 *socket, u32 server, u32 family, u32 type, u32 protocol)
{
    int i;
    if (family == NET_BLUETOOTH && protocol == NET_L2CAP) {
        socket[0] = NET_NO_LINKS;
        return 0;
    }
    if (family != AF_INET_SYMBIAN || !network_bridge) {
        return NET_SYMBIAN(net_f5, 129)(socket, server, family, type, protocol);
    }
    i = type == STREAM || type == DATAGRAM ? (int)net_ask(NET_OPEN, type, 0, 0, 0, 0, 0) : E_NOT_SUPPORTED;
    if (i < 0) {
        return i;
    }
    socket[0] = socket[1] = NET_SOCKET + (u32)i;
    return 0;
}
static void net_connect(u32 *socket, u32 *to, u32 *status)
{
    if (net_is_ours(socket)) {
        const u32 *d = text_of(to);
        net_ask(NET_CONNECT, NET_OWN(socket), (u32)status, d[2], d[1], 0, 0);
    } else {
        NET_SYMBIAN(net_f3, 49)
        (socket, (u32)to, (u32)status);
    }
}
static void net_read_as(u32 *socket, u32 *to, u32 *status, u32 *length, u32 *from, int how)
{
    net_ask(NET_READ, NET_OWN(socket), (u32)status, (u32)to, (u32)(length ? length + 2 : 0), (u32)from, (u32)how);
}
static void net_read(u32 *socket, u32 *to, u32 *status)
{
    if (net_is_ours(socket)) {
        net_read_as(socket, to, status, 0, 0, FULL);
    } else {
        NET_SYMBIAN(net_f3, 149)
        (socket, (u32)to, (u32)status);
    }
}
static void net_receive(u32 *socket, u32 *to, u32 flags, u32 *status)
{
    if (net_is_ours(socket)) {
        net_read_as(socket, to, status, 0, 0, FULL);
    } else {
        NET_SYMBIAN(net_f4, 153)
        (socket, (u32)to, flags, (u32)status);
    }
}
static void net_receive_length(u32 *socket, u32 *to, u32 flags, u32 *status, u32 *length)
{
    if (net_is_ours(socket)) {
        net_read_as(socket, to, status, length, 0, FULL);
    } else {
        NET_SYMBIAN(net_f5, 154)
        (socket, (u32)to, flags, (u32)status, (u32)length);
    }
}
static void net_receive_some(u32 *socket, u32 *to, u32 flags, u32 *status, u32 *length)
{
    if (net_is_ours(socket)) {
        net_read_as(socket, to, status, length, 0, SOME);
    } else {
        NET_SYMBIAN(net_f5, 152)
        (socket, (u32)to, flags, (u32)status, (u32)length);
    }
}
static void net_receive_from(u32 *socket, u32 *to, u32 *from, u32 flags, u32 *status)
{
    if (net_is_ours(socket)) {
        net_read_as(socket, to, status, 0, from, SOME);
    } else {
        NET_SYMBIAN(net_f5, 150)
        (socket, (u32)to, (u32)from, flags, (u32)status);
    }
}
static void net_receive_from_length(u32 *socket, u32 *to, u32 *from, u32 flags, u32 *status, u32 *length)
{
    if (net_is_ours(socket)) {
        net_read_as(socket, to, status, length, from, SOME);
    } else {
        NET_SYMBIAN(net_f6, 151)
        (socket, (u32)to, (u32)from, flags, (u32)status, (u32)length);
    }
}
static void net_write_to(u32 *socket, u32 *data, u32 *status, u32 *to)
{
    const struct net_socket *s = &net_sockets[NET_OWN(socket)];
    const u32 *d = to ? text_of(to) : 0;
    net_ask(NET_WRITE, NET_OWN(socket), (u32)status, (u32)data, d ? d[2] : s->address, d ? d[1] : s->port, 0);
}
static void net_write_all(u32 *socket, u32 *data, u32 *status)
{
    if (net_is_ours(socket)) {
        net_write_to(socket, data, status, 0);
    } else {
        NET_SYMBIAN(net_f3, 201)
        (socket, (u32)data, (u32)status);
    }
}
static void net_send_data(u32 *socket, u32 *data, u32 flags, u32 *status)
{
    if (net_is_ours(socket)) {
        net_write_to(socket, data, status, 0);
    } else {
        NET_SYMBIAN(net_f4, 172)
        (socket, (u32)data, flags, (u32)status);
    }
}
static void net_send_length(u32 *socket, u32 *data, u32 flags, u32 *status, u32 *length)
{
    if (net_is_ours(socket)) {
        length[2] = (u32)length_of(data);
        net_write_to(socket, data, status, 0);
    } else {
        NET_SYMBIAN(net_f5, 173)
        (socket, (u32)data, flags, (u32)status, (u32)length);
    }
}
static void net_send_to(u32 *socket, u32 *data, u32 *to, u32 flags, u32 *status)
{
    if (net_is_ours(socket)) {
        net_write_to(socket, data, status, to);
    } else {
        NET_SYMBIAN(net_f5, 168)
        (socket, (u32)data, (u32)to, flags, (u32)status);
    }
}
static void net_send_to_length(u32 *socket, u32 *data, u32 *to, u32 flags, u32 *status, u32 *length)
{
    if (net_is_ours(socket)) {
        length[2] = (u32)length_of(data);
        net_write_to(socket, data, status, to);
    } else {
        NET_SYMBIAN(net_f6, 169)
        (socket, (u32)data, (u32)to, flags, (u32)status, (u32)length);
    }
}

#define NET_CANCELS(name, ordinal, what)                                   \
    static void name(u32 *socket)                                          \
    {                                                                      \
        if (!net_is_ours(socket)) {                                        \
            NET_SYMBIAN(net_f1, ordinal)                                   \
            (socket);                                                      \
        } else if (what) {                                                 \
            net_ask(NET_CANCEL, NET_OWN(socket), (u32)(what), 0, 0, 0, 0); \
        }                                                                  \
    }
NET_CANCELS(net_cancel_accept, 25, 0)
NET_CANCELS(net_cancel_connect, 27, 0) /* it never waits */
NET_CANCELS(net_cancel_read, 29, NET_READ)
NET_CANCELS(net_cancel_receive, 30, NET_READ)
NET_CANCELS(net_cancel_send, 31, NET_WRITE)
NET_CANCELS(net_cancel_write, 32, NET_WRITE)
static void net_cancel_all(u32 *socket)
{
    if (net_is_ours(socket)) {
        net_cancel_read(socket);
        net_cancel_write(socket);
    } else {
        NET_SYMBIAN(net_f1, 26)
        (socket);
    }
}
static void net_close(u32 *socket)
{
    if (socket[0] == NET_NO_LINKS) {
        socket[0] = 0;
        return;
    }
    if (net_is_ours(socket)) {
        net_cancel_all(socket);
        net_ask(NET_CLOSE, NET_OWN(socket), 0, 0, 0, 0, 0);
        socket[0] = socket[1] = 0;
    } else {
        NET_SYMBIAN(net_f1, 45)
        (socket);
    }
}
static int net_set_port(u32 *socket, u32 port)
{
    if (!net_is_ours(socket)) {
        return NET_SYMBIAN(net_f3, 177)(socket, port, 0);
    }
    if (port) {
        net_sockets[NET_OWN(socket)].local = (u16)port;
    }
    return 0;
}
/* RSocket::Bind: the same with an address, of which the port counts. The program that
 * connects SSX to Arena wants port 0, any, for its datagrams. */
static int net_bind(u32 *socket, u32 *name)
{
    return net_is_ours(socket) ? net_set_port(socket, ((u32 *)text_of(name))[1] & 0xffff) : NET_SYMBIAN(net_f3, 23)(socket, (u32)name, 0);
}
static int net_local_port(u32 *socket)
{
    return net_is_ours(socket) ? net_sockets[NET_OWN(socket)].local : NET_SYMBIAN(net_f1, 109)(socket);
}
static void net_remote_name(u32 *socket, u32 *name)
{
    if (net_is_ours(socket)) {
        net_name(name, net_sockets[NET_OWN(socket)].address, net_sockets[NET_OWN(socket)].port);
    } else {
        NET_SYMBIAN(net_f3, 157)
        (socket, (u32)name, 0);
    }
}
static int net_option(u32 *socket, u32 option, u32 level, u32 *value)
{
    if (!net_is_ours(socket)) {
        return NET_SYMBIAN(net_f4, 88)(socket, option, level, (u32)value);
    }
    *value = 0;
    return 0;
}
static int net_listen(u32 *socket, u32 queue) { return net_is_ours(socket) ? E_NOT_SUPPORTED : NET_SYMBIAN(net_f3, 106)(socket, queue, 0); }

static int net_open_resolver(u32 *resolver, u32 server, u32 family, u32 protocol)
{
    if (family != AF_INET_SYMBIAN) {
        return NET_SYMBIAN(net_f4, 124)(resolver, server, family, protocol);
    }
    resolver[0] = resolver[1] = NET_SOCKET;
    return 0;
}
static void net_close_resolver(u32 *resolver)
{
    if (net_is_ours(resolver)) {
        resolver[0] = resolver[1] = 0;
    } else {
        NET_SYMBIAN(net_f1, 42)
        (resolver);
    }
}
NET_CANCELS(net_cancel_resolver, 34, 0) /* it never waits */
static int net_set_host(u32 *resolver, u32 *name) { return net_is_ours(resolver) ? 0 : NET_SYMBIAN(net_f3, 176)(resolver, (u32)name, 0); }

/* The phone's own name. Ashen asks for it, and then for its address */
static const char net_own_name[] = "localhost";
static void net_host_name(u32 *resolver, u32 *name, u32 *status)
{
    if (net_is_ours(resolver)) {
        u16 text[sizeof net_own_name - 1];
        u32 i;
        for (i = 0; i < sizeof text / 2; i++) {
            text[i] = (u8)net_own_name[i];
        }
        write16(name, text, sizeof text / 2);
        net_ask(NET_ANSWER, (u32)status, 0, 0, 0, 0, 0);
    } else {
        NET_SYMBIAN(net_f3, 86)
        (resolver, (u32)name, (u32)status);
    }
}

/* A name's address: Arena's computers are all PhantomLink's server */
static int net_find(u32 *name, u32 *entry)
{
    const u16 *text = text_of(name);
    u32 *record = entry + 2, address = 0, part = 0;
    char lower[128];
    int n = length_of(name), i, dots = 0, number = n > 0;

    if (n > 127) {
        return E_NAME_NOT_FOUND;
    }
    for (i = 0; i < n; i++) {
        u16 c = text[i] >= 'A' && text[i] <= 'Z' ? text[i] + 32 : text[i];
        lower[i] = c < 128 ? (char)c : '?';
        if (c == '.') {
            address = address << 8 | part;
            part = 0;
            dots++;
        } else if (c >= '0' && c <= '9' && part * 10 + c - '0' < 256) {
            part = part * 10 + c - '0';
        } else {
            number = 0;
        }
    }
    lower[n] = 0;
    if (!number || dots != 3) {
        if (!strcmp(lower, net_own_name)) {
            address = NET_OWN_ADDRESS;
        } else if (gcn_arena_name(lower)) {
            address = NET_ADDRESS;
        } else {
            say("PhantomLink does not know %s\n", lower);
            return E_NAME_NOT_FOUND;
        }
    } else {
        address = address << 8 | part;
    }
    memset(record, 0, 564);
    record[0] = 3u << 28; /* a TBuf<256>: the name */
    record[1] = 256;
    write16(record, text, n);
    record += 520 / 4;
    record[0] = 3u << 28 | 12; /* a TSockAddr */
    record[1] = 32;
    net_name(record, address, 0);
    return 0;
}
static void net_get_by_name(u32 *resolver, u32 *name, u32 *entry, u32 *status)
{
    if (net_is_ours(resolver)) {
        net_ask(NET_ANSWER, (u32)status, (u32)net_find(name, entry), 0, 0, 0, 0);
    } else {
        NET_SYMBIAN(net_f4, 79)
        (resolver, (u32)name, (u32)entry, (u32)status);
    }
}
/* The other way round nobody needs a name: there is none */
static void net_get_by_address(u32 *resolver, u32 *name, u32 *entry, u32 *status)
{
    if (net_is_ours(resolver)) {
        net_ask(NET_ANSWER, (u32)status, (u32)E_NAME_NOT_FOUND, 0, 0, 0, 0);
    } else {
        NET_SYMBIAN(net_f4, 77)
        (resolver, (u32)name, (u32)entry, (u32)status);
    }
}
static int net_get_by_name_now(u32 *resolver, u32 *name, u32 *entry)
{
    return net_is_ours(resolver) ? net_find(name, entry) : NET_SYMBIAN(net_f3, 78)(resolver, (u32)name, (u32)entry);
}

/* RGenericAgent and RNif: who dials. Their own data stays as it is. */
static int net_agent_open(u32 *agent) { return (void)agent, 0; }
static int net_agent_start(u32 *agent) { return (void)agent, (int)net_ask(NET_START, 0, 0, 0, 0, 0, 0); }
static void net_agent_start_and_say(u32 *agent, u32 *status)
{
    (void)agent;
    net_ask(NET_START, 0, 0, 0, 0, 0, 0);
    net_ask(NET_ANSWER, (u32)status, 0, 0, 0, 0, 0);
}
static void net_agent_start_with(u32 *agent, u32 *settings, u32 *status) { (void)settings, net_agent_start_and_say(agent, status); }
static int net_agent_stop(u32 *agent) { return (void)agent, (int)net_ask(NET_STOP, 0, 0, 0, 0, 0, 0); }
static int net_agent_active(u32 *agent, u32 *active) { return (void)agent, *active = (int)net_ask(NET_STATE, 0, 0, 0, 0, 0, 0) > 0, 0; }
static int net_agent_number(u32 *agent, u32 *table, u32 *column, u32 *number) { return (void)agent, (void)table, (void)column, *number = 1, 0; }
/* What says that the connection is there: 14 is EConnectionOpen of the agent that dials,
 * and Arena's first library, arenafoundation.dll, waits for just that. From 1000 on
 * they are the interface's, which the later one, arenabase.dll, compares it with. Only
 * the later one uses RNif::NetworkActive. */
static int network_stage = 14;
static int net_agent_progress(u32 *agent, int *progress) /* TNifProgress */
{
    int state = (int)net_ask(NET_STATE, 0, 0, 0, 0, 0, 0);
    (void)agent;
    progress[0] = state > 0 ? network_stage : 0;
    progress[1] = state < 0 ? state : 0;
    return 0;
}

/* The phone's access points (COMMDB and APENGINE): there is one, for the bridge. The
 * objects are on Symbian's cleanup stack, which deletes them: a table of functions
 * first, as in sound.h. */
static void net_delete(u32 *object, int how) { (void)object, (void)how; }
static const void *const net_object_table[] = { 0, 0, (const void *)net_delete };
static const void *const *net_object[1] = { net_object_table };

static u32 net_new(void) { return (u32)net_object; }
static u32 net_new_on_stack(void)
{
    ((void (*)(u32)) export(EUSER, 858))((u32)net_object); /* CleanupStack::PushL */
    return (u32)net_object;
}
static int net_yes(void) { return 0; }
static int net_last_record(void) { return E_NOT_FOUND; }
static void net_read_number(u32 *table, u32 *column, u32 *number) { (void)table, (void)column, *number = 1; }
static void net_read_name(u32 *table, u32 *column, u32 *name)
{
    static const u16 own[] = { 'P', 'h', 'a', 'n', 't', 'o', 'm', 'L', 'i', 'n', 'k' };
    (void)table, (void)column;
    write16(name, own, sizeof own / 2);
}
static void net_no_text(u32 *item, u32 member, u32 *text) { (void)item, (void)member, set_length(text, 0); }
static const void *net_no_long_text(void)
{
    static u32 cell[8] = { sizeof cell }; /* a HBufC: before it is how large it is */
    return cell + 1;
}
static int net_no_number(u32 *item, u32 member, u32 *number) { return (void)item, (void)member, *number = 0, 0; }
/* CApSelect, a list of them, and CApUtils: Habbo Islands looks through it */
static int net_one(void) { return 1; }
static int net_none(void) { return 0; }
static const void *net_list_name(void)
{
    static const struct
    {
        u32 length; /* a TBufC */
        u16 text[11];
    } name = { 11, { 'P', 'h', 'a', 'n', 't', 'o', 'm', 'L', 'i', 'n', 'k' } };
    return &name;
}

/* What stands for a function of a library that a game uses, 0: its own */
static u32 network_function(u32 library, u32 uid, u32 ordinal)
{
    static const struct
    {
        u32 uid, ordinal;
        const void *own;
    } functions[] = {
        { 0x10003d3f, 23, (void *)net_bind }, /* ESOCK */
        { 0x10003d3f, 25, (void *)net_cancel_accept },
        { 0x10003d3f, 26, (void *)net_cancel_all },
        { 0x10003d3f, 27, (void *)net_cancel_connect },
        { 0x10003d3f, 29, (void *)net_cancel_read },
        { 0x10003d3f, 30, (void *)net_cancel_receive },
        { 0x10003d3f, 31, (void *)net_cancel_send },
        { 0x10003d3f, 32, (void *)net_cancel_write },
        { 0x10003d3f, 34, (void *)net_cancel_resolver },
        { 0x10003d3f, 42, (void *)net_close_resolver },
        { 0x10003d3f, 45, (void *)net_close },
        { 0x10003d3f, 49, (void *)net_connect },
        { 0x10003d3f, 62, (void *)net_find_protocol },
        { 0x10003d3f, 77, (void *)net_get_by_address },
        { 0x10003d3f, 78, (void *)net_get_by_name_now },
        { 0x10003d3f, 79, (void *)net_get_by_name },
        { 0x10003d3f, 86, (void *)net_host_name },
        { 0x10003d3f, 87, (void *)net_get_option },
        { 0x10003d3f, 88, (void *)net_option },
        { 0x10003d3f, 106, (void *)net_listen },
        { 0x10003d3f, 109, (void *)net_local_port },
        { 0x10003d3f, 124, (void *)net_open_resolver },
        { 0x10003d3f, 129, (void *)net_open },
        { 0x10003d3f, 149, (void *)net_read },
        { 0x10003d3f, 150, (void *)net_receive_from },
        { 0x10003d3f, 151, (void *)net_receive_from_length },
        { 0x10003d3f, 152, (void *)net_receive_some },
        { 0x10003d3f, 153, (void *)net_receive },
        { 0x10003d3f, 154, (void *)net_receive_length },
        { 0x10003d3f, 157, (void *)net_remote_name },
        { 0x10003d3f, 168, (void *)net_send_to },
        { 0x10003d3f, 169, (void *)net_send_to_length },
        { 0x10003d3f, 172, (void *)net_send_data },
        { 0x10003d3f, 173, (void *)net_send_length },
        { 0x10003d3f, 176, (void *)net_set_host },
        { 0x10003d3f, 177, (void *)net_set_port },
        { 0x10003d3f, 201, (void *)net_write_all },
        { 0x10008b67, 14, (void *)net_agent_number }, /* GENCONN */
        { 0x10008b67, 44, (void *)net_agent_start },
        { 0x10008b67, 45, (void *)net_agent_start_and_say },
        { 0x10008b67, 46, (void *)net_agent_start },
        { 0x10008b67, 47, (void *)net_agent_start_with },
        { 0x10008b67, 82, (void *)net_agent_open },
        { 0x10003d40, 52, (void *)net_agent_progress }, /* NIFMAN */
        { 0x10003d40, 53, (void *)net_agent_active },
        { 0x10003d40, 66, (void *)net_agent_progress },
        { 0x10003d40, 76, (void *)net_agent_stop },
        { 0x10004e1c, 18, (void *)net_yes }, /* COMMDB: the first record, the next one */
        { 0x10004e1c, 19, (void *)net_last_record },
        { 0x10004e1c, 27, (void *)net_new },
        { 0x10004e1c, 31, (void *)net_new_on_stack }, /* a table */
        { 0x10004e1c, 45, (void *)net_read_name },
        { 0x10004e1c, 50, (void *)net_read_number },
        { 0x10008d3a, 58, (void *)net_new_on_stack }, /* APENGINE */
        { 0x10008d3a, 59, (void *)net_new_on_stack },
        { 0x10008d3a, 67, (void *)net_no_long_text },
        { 0x10008d3a, 70, (void *)net_no_text },
        { 0x10008d3a, 72, (void *)net_no_number },
        { 0x10008d3a, 120, (void *)net_yes }, /* has read it */
        { 0x10008d3a, 33, (void *)net_one },  /* the number of its settings for the Internet */
        { 0x10008d3a, 48, (void *)net_none }, /* the list: the next one */
        { 0x10008d3a, 50, (void *)net_one },  /* the first one */
        { 0x10008d3a, 53, (void *)net_list_name },
        { 0x10008d3a, 60, (void *)net_new_on_stack },
        { 0x10008d3a, 61, (void *)net_new_on_stack },
        { 0x10008d3a, 91, (void *)net_one }, /* its number */
    };
    u32 i;
    u8 address[6], channel;

    for (i = 0; i < sizeof functions / sizeof functions[0] && functions[i].uid != uid; i++) {
    }
    if (i == sizeof functions / sizeof functions[0]) {
        return 0;
    }
    if (uid == 0x10003d3f) {
        network_library = library;
    }
    network_bridge = link_bridge(address, &channel);
    if (!network_bridge && (uid != 0x10003d3f || (ordinal != 45 && ordinal != 62 && ordinal != 87 && ordinal != 129))) {
        return 0;
    }
    for (i = 0; i < sizeof functions / sizeof functions[0]; i++) {
        if (functions[i].uid == uid && functions[i].ordinal == ordinal) {
            if (functions[i].own == (void *)net_agent_active) {
                network_stage = 1000;
            }
            return (u32)functions[i].own;
        }
    }
    return 0;
}

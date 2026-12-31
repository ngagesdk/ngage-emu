/* A connection to PhantomLink's server through its bridge, for the user interface. There
 * is no TCP/IP on the phone: the bytes go in the messages that the bridge has for the
 * TCP/IP of a phone with Symbian (gc_net.h). The games layer does the same for games in
 * symbian/network.h. Only while no game is connected: a bridge takes one connection. */
#ifndef TUNNEL_H
#define TUNNEL_H

#include "../symbian/phantomlink/gc_codec.c"
#include "../symbian/phantomlink/gc_link.c"
#include "../symbian/phantomlink/gc_msg.c"
#include "../symbian/phantomlink/gc_net.c"
#include "link.h"
#include "ng.h"

#ifndef GC_API_ARENA
#define GC_API_ARENA 3 /* PhantomLink's gc_arena.h */
#endif
#define TUNNEL_CONNECT  25000 /* ms, for Bluetooth */
#define TUNNEL_PATIENCE 30000 /* for the server */
/* A bridge takes one connection, and needs a moment to notice that a game's is over:
 * until then it refuses the next one, or ends it at once. And it may only now look for
 * the server. So it is asked again. */
#define TUNNEL_AGAIN 1500  /* ms between two attempts */
#define TUNNEL_TRIES 20000 /* no new one after that */
/* The server keeps a connection that was lost for 20 s, and refuses a phone that it
 * still has, with the same answer as for a wrong access key. So it is asked again. */
#define TUNNEL_REFUSALS  6
#define TUNNEL_ASK_AGAIN 5000 /* ms */

#define TUNNEL_SAVES 9843 /* the server's port for them */
#define TUNNEL_PAGES 80

enum
{
    TUNNEL_NO_BRIDGE = -1, /* it is not there */
    TUNNEL_NO_SERVER = -2, /* the bridge does not reach it */
    TUNNEL_REFUSED = -3,   /* the server does not want this bridge */
    TUNNEL_CUT = -4,       /* the connection ended before its time */
    TUNNEL_STOPPED = -5    /* by the user */
};

static struct
{
    int fd, up, result, registered;
    gc_link link;
    unsigned char out[4096]; /* what Bluetooth did not take yet */
    int waits;
    unsigned short id, port;
    unsigned char *answer;
    int n, max, ended, cut;
    int refusals, asks_again;
    unsigned int refused; /* when */
} tunnel = { .fd = -1 };

#ifndef TUNNEL_TEST /* a test on a PC has its own */
static int tunnel_dial(void)
{
    struct
    {
        unsigned short family;
        unsigned char address[6], channel, unused;
    } to = { 31 /* AF_BLUETOOTH */, { 0 }, 0, 0 };
    char b[16];
    int fd = open(BRIDGE_FILE, O_RDONLY), n = fd < 0 ? 0 : (int)read(fd, b, 15), i, r;

    if (fd >= 0) {
        close(fd);
    }
    if (n < 15) {
        return -1;
    }
    for (i = 0; i < 12; i++) { /* the highest byte is first in the file, and last here */
        int c = b[i] | 32;

        to.address[5 - i / 2] = (unsigned char)(to.address[5 - i / 2] << 4 | (c >= 'a' ? c - 'a' + 10 : c - '0'));
    }
    to.channel = (unsigned char)((b[13] - '0') * 10 + b[14] - '0');
    fd = my_syscall3(__NR_socket, to.family, 1 /* SOCK_STREAM */ | O_NONBLOCK, 3 /* BTPROTO_RFCOMM */);
    if (fd < 0) {
        return -1;
    }
    i = open(LINK_GAME, O_WRONLY | O_CREAT, 0600); /* link.c may give the bridge its PIN */
    if (i >= 0) {
        close(i);
    }
    r = my_syscall3(__NR_connect, fd, &to, sizeof to);
    if (r < 0 && r != -EINPROGRESS && r != -EAGAIN) {
        close(fd);
        unlink(LINK_GAME);
        return -1;
    }
    return fd;
}

/* What became of it: 0 if it is there */
static int tunnel_error(void)
{
    int e = 0, size = sizeof e;

    my_syscall5(__NR_getsockopt, tunnel.fd, 1 /* SOL_SOCKET */, 4 /* SO_ERROR */, &e, &size);
    unlink(LINK_GAME);
    return e;
}

static unsigned int tunnel_random(void)
{
    unsigned int v = 0;

    my_syscall3(__NR_getrandom, &v, sizeof v, 4 /* GRND_INSECURE: never wait */);
    return v;
}
#endif

static void tunnel_flush(void)
{
    int n = tunnel.waits ? (int)write(tunnel.fd, tunnel.out, (size_t)tunnel.waits) : 0;

    if (n > 0) {
        tunnel.waits -= n;
        memmove(tunnel.out, tunnel.out + n, (size_t)tunnel.waits);
    }
}

/* What has no room is lost: the link sends it again */
static void tunnel_write(void *with, const gc_u8 *d, size_t n)
{
    (void)with;
    if (tunnel.waits + n <= sizeof tunnel.out) {
        memcpy(tunnel.out + tunnel.waits, d, n);
        tunnel.waits += (int)n;
    }
    tunnel_flush();
}

static int tunnel_send(int type, const unsigned char *d, int n)
{
    static unsigned char b[GC_LINK_MAX_MSG];
    gcn_msg m;
    size_t size;

    memset(&m, 0, sizeof m);
    m.type = (gc_u8)type;
    m.id = tunnel.id;
    m.addr[0] = 10; /* 10.64.0.1: the server, as the bridge says it for all names */
    m.addr[1] = 64;
    m.addr[3] = 1;
    m.port = tunnel.port;
    m.peer_port = 49152;
    m.how = GCN_CLOSE_FIN;
    m.data = d;
    m.len = (size_t)n;
    size = gcn_encode(&m, b, sizeof b);
    return size && gc_link_send(&tunnel.link, b, size, ng_ms()) == GC_LINK_OK;
}

static void tunnel_message(void *with, const gc_u8 *d, size_t n)
{
    gcn_msg m;
    gc_msg g;

    (void)with;
    if (n && d[0] == GC_MT_REGISTERED && gc_msg_decode(d, n, &g) && g.u.registered.result == GC_R_REJECTED && ++tunnel.refusals < TUNNEL_REFUSALS) {
        tunnel.asks_again = 1;
        tunnel.refused = ng_ms();
    } else if (n && d[0] == GC_MT_REGISTERED && gc_msg_decode(d, n, &g)) {
        tunnel.registered = g.u.registered.result == GC_R_OK;
        tunnel.result = tunnel.registered ? 0 : g.u.registered.result == GC_R_UNAVAILABLE ? TUNNEL_NO_SERVER
                                                                                          : TUNNEL_REFUSED;
    } else if (gcn_decode(d, n, &m) && m.id == tunnel.id && !tunnel.ended) {
        if (m.type == GCN_MT_TCP_CLOSE) {
            tunnel.ended = 1;
            tunnel.cut |= m.how != GCN_CLOSE_FIN;
        } else if (m.type == GCN_MT_TCP_DATA && m.len <= (size_t)(tunnel.max - tunnel.n)) {
            memcpy(tunnel.answer + tunnel.n, m.data, m.len);
            tunnel.n += (int)m.len;
        } else if (m.type == GCN_MT_TCP_DATA) {
            tunnel.ended = tunnel.cut = 1; /* more than there may be */
        }
    }
}

static void tunnel_register(void)
{
    unsigned char b[256];
    gc_msg m;
    size_t n;

    tunnel.asks_again = 0;
    memset(&m, 0, sizeof m);
    m.type = GC_MT_REGISTER;
    m.u.reg.api = GC_API_ARENA; /* the bridge adds the phone's address */
    strcpy(m.u.reg.name, "N-Gage (Linux)");
    n = gc_msg_encode(&m, b, sizeof b);
    gc_link_send(&tunnel.link, b, n, ng_ms());
}

static void tunnel_state(void *with, int event, int reason)
{
    (void)with;
    (void)reason;
    if (event == GC_LE_UP_FRESH) { /* whoever is there knows nothing of before */
        tunnel.ended = tunnel.cut = 1;
        tunnel.registered = 0;
        tunnel_register();
    } else if (event == GC_LE_CLOSED || event == GC_LE_DOWN) {
        tunnel.result = TUNNEL_CUT;
    }
}

/* Does what there is to do, and waits up to ms for it; below 0 when it is over. */
static int tunnel_work(int ms)
{
    static unsigned char b[1024];
    struct pollfd p = { tunnel.fd, (short)(tunnel.up ? POLLIN : POLLOUT), 0 };
    int n;

    if (poll(&p, 1, ms) > 0) {
        if (!tunnel.up) {
            if (tunnel_error() || p.revents & (POLLERR | POLLHUP)) {
                return TUNNEL_NO_BRIDGE;
            }
            tunnel.up = 1;
            gc_link_start(&tunnel.link, tunnel_random() | 1, ng_ms());
        } else {
            while ((n = (int)read(tunnel.fd, b, sizeof b)) > 0) {
                gc_link_input(&tunnel.link, b, (size_t)n, ng_ms());
            }
            if (!n || errno != EAGAIN) {
                return TUNNEL_CUT;
            }
        }
    }
    if (tunnel.up) {
        if (tunnel.asks_again && ng_ms() - tunnel.refused > TUNNEL_ASK_AGAIN) {
            tunnel_register();
        }
        gc_link_poll(&tunnel.link, ng_ms());
        tunnel_flush();
    }
    return tunnel.result;
}

/* The same for a moment, after step, which returns 0 to stop */
static int tunnel_turn(int (*step)(void))
{
    return step() ? tunnel_work(20) : TUNNEL_STOPPED;
}

static void tunnel_close(void)
{
    if (tunnel.fd < 0) {
        return;
    }
    if (tunnel.up) {
        gc_link_close(&tunnel.link, GC_LR_LOCAL);
        tunnel_flush();
    } else {
        tunnel_error();
    }
    close(tunnel.fd);
    tunnel.fd = -1;
}

/* Calls the bridge; 0 if that is not possible. */
static int tunnel_begin(void)
{
    gc_link_ops ops = { tunnel_write, tunnel_message, tunnel_state, 0, 0 };
    gc_link_cfg cfg;

    gc_link_default_cfg(&cfg, GC_ROLE_DEVICE, 1);
    cfg.rto_ms = 1000; /* as the bridge has it for Bluetooth */
    cfg.ka_ms = 5000;
    cfg.dead_ms = 20000;
    cfg.hello_ms = 2000;
    tunnel.up = tunnel.result = tunnel.waits = tunnel.registered = 0;
    gc_link_init(&tunnel.link, &cfg, &ops, 0);
    tunnel.fd = tunnel_dial();
    return tunnel.fd >= 0;
}

/* 0 when the server is there */
static int tunnel_open(int (*step)(void))
{
    unsigned int first = ng_ms(), start = first, again = first;
    int r = 0, up;

    tunnel.up = tunnel.registered = tunnel.refusals = tunnel.asks_again = 0;
    while (!r && !tunnel.registered) {
        if (tunnel.fd < 0) {
            if ((int)(ng_ms() - again) >= 0) {
                r = tunnel_begin() ? 0 : TUNNEL_NO_BRIDGE;
                start = ng_ms();
            } else if (!step()) {
                r = TUNNEL_STOPPED;
            } else {
                poll(NULL, 0, 20);
            }
        } else {
            up = tunnel.up;
            r = tunnel_turn(step);
            start = up == tunnel.up ? start : ng_ms();
            if (!r && ng_ms() - start > (tunnel.up ? TUNNEL_PATIENCE : TUNNEL_CONNECT)) {
                r = tunnel.up ? TUNNEL_NO_SERVER : TUNNEL_NO_BRIDGE;
            }
        }
        if (r == TUNNEL_NO_BRIDGE || r == TUNNEL_CUT || r == TUNNEL_NO_SERVER) {
            tunnel_close();
            if (ng_ms() - first > TUNNEL_TRIES) {
                /* After some wrong keys the server closes the bridge's connection */
                return tunnel.refusals ? TUNNEL_REFUSED : r == TUNNEL_CUT ? TUNNEL_NO_BRIDGE
                                                                          : r;
            }
            r = 0;
            again = ng_ms() + TUNNEL_AGAIN;
        }
    }
    if (r) {
        tunnel_close();
    }
    return r;
}

/* The next connection, which TCP_OPEN opens: what comes goes to answer */
static void tunnel_connect(int port, unsigned char *answer, int max)
{
    tunnel.id += 0x100;
    tunnel.port = (unsigned short)port;
    tunnel.answer = answer;
    tunnel.max = max;
    tunnel.n = tunnel.ended = tunnel.cut = 0;
}

/* One connection: sends all of it, and takes all until the server ends it. The length, or
 * below 0. */
static int tunnel_ask(int port, const unsigned char *d, int n, unsigned char *answer, int max, int (*step)(void))
{
    unsigned int start = ng_ms();
    int at = 0, r = 0, k, had = 0;

    tunnel_connect(port, answer, max);
    if (!tunnel_send(GCN_MT_TCP_OPEN, NULL, 0)) {
        return TUNNEL_CUT;
    }
    while (!r && !tunnel.ended) {
        while (at < n && gc_link_free_slots(&tunnel.link) > 1) { /* one stays for the end */
            k = n - at < GC_LINK_MAX_MSG - GCN_HDR_DATA ? n - at : GC_LINK_MAX_MSG - GCN_HDR_DATA;
            if (!tunnel_send(GCN_MT_TCP_DATA, d + at, k)) {
                break;
            }
            at += k;
            start = ng_ms();
        }
        r = tunnel_turn(step);
        if (had != tunnel.n) {
            had = tunnel.n;
            start = ng_ms();
        }
        if (!r && ng_ms() - start > TUNNEL_PATIENCE) {
            r = TUNNEL_CUT;
        }
    }
    if (!r && !tunnel.cut) {
        tunnel_send(GCN_MT_TCP_CLOSE, NULL, 0);
    }
    return r ? r : tunnel.cut && !tunnel.n ? TUNNEL_CUT
                                           : tunnel.n;
}

#endif

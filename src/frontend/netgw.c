/* ngage-emu: the phone's data connection on the host's network, see
 * netgw.h.
 *
 * TCP (RFC 9293) is ended here towards the phone: the gateway answers a SYN
 * only once the host's stream is connected, so that a refused connection is
 * refused to the phone too, and sends again what the phone does not
 * acknowledge. The radio link is slow (about 9 kbit/s with CS-1) but loses
 * next to nothing, so little is sent ahead and the time-out is long.
 *
 * SDL3_net can neither close one direction of a stream nor tell its end
 * from an error. When the phone closes its direction, the host's stream
 * stays open until the other side ends it or has been silent for LINGER_US. */
#if !defined(_WIN32) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE /* getaddrinfo */
#endif
#include "netgw.h"

#include "log.h"

#include <SDL3/SDL.h>
#include <SDL3_net/SDL_net.h>

#ifdef _WIN32
#include <winsock2.h>
/* After winsock2.h, which it needs. */
#include <ws2tcpip.h>
#else
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

#define PHONE 0x0A00020Fu /* 10.0.2.15 */
#define HOST  0x0A000202u /* 10.0.2.2 */
#define DNS   0x0A000203u /* 10.0.2.3 */
#define LOCAL 0x7F000001u /* 127.0.0.1 */

#define IP_ICMP 1u
#define IP_TCP  6u
#define IP_UDP  17u

#define MTU     1500u
#define OUT_MAX 32u /* packets that wait for the phone */

#define TCP_MAX   32u
#define TCP_BUF   16384u    /* octets from the host the phone has not acknowledged */
#define TCP_WND   8192u     /* octets taken from the phone ahead of the host */
#define TCP_AHEAD 4u        /* full segments sent without an acknowledgement */
#define RTO_US    10000000u /* first time-out; doubles up to RTO_MAX */
#define RTO_MAX   60000000u
#define TRIES     7u
#define LINGER_US 5000000u
#define CLOSE_US  120000000u /* for the phone to close its side after the host */

#define UDP_MAX     16u
#define UDP_PEERS   8u
#define UDP_IDLE_US 120000000u

#define DNS_MAX  8u
#define DNS_ADDR 8u  /* addresses in one answer */
#define DNS_TTL  60u /* seconds */

#define FIN 0x01u
#define SYN 0x02u
#define RST 0x04u
#define PSH 0x08u
#define ACK 0x10u

typedef enum
{
    TCP_FREE,
    TCP_CONNECTING, /* the host's stream is not connected yet */
    TCP_SYN,        /* SYN and ACK sent */
    TCP_OPEN
} TcpState;

typedef struct Tcp
{
    TcpState state;
    u32 addr; /* the other side, as the phone knows it */
    u16 port, phone_port;
    NET_StreamSocket *s; /* NULL once closed */
    u32 rcv;             /* next octet expected from the phone */
    u32 una, nxt;        /* oldest not acknowledged, next to send */
    u32 max;             /* next never sent yet */
    u32 wnd, mss;        /* the phone's window and segment size */
    u32 rto, tries;
    u64 rto_at;  /* 0: not running */
    u64 heard;   /* last data from the host */
    u8 ack;      /* an acknowledgement is due */
    u8 fin_in;   /* the phone closed its direction */
    u8 eof;      /* the host's side ended */
    u8 fin_sent; /* FIN is at una + n */
    u32 n;       /* octets in buf, the first is una's */
    u8 buf[TCP_BUF];
} Tcp;

typedef struct Udp
{
    NET_DatagramSocket *s; /* NULL: free */
    u16 phone_port;
    u64 used;
    u8 next; /* peer to replace */
    /* Where the phone sent to; others' datagrams are not let in. */
    u32 addr[UDP_PEERS];
    u16 port[UDP_PEERS];
} Udp;

/* A name lookup, shared with the thread that does it. */
typedef struct Lookup
{
    SDL_AtomicInt refs, done;
    char name[256];
    int failed; /* the name server's answer code */
    u32 n, addr[DNS_ADDR];
    /* The query to answer. */
    u16 phone_port;
    u32 qn;
    u8 q[512];
} Lookup;

struct NgNetGw
{
    NgNetGwOut *out;
    void *ctx;
    u64 now, cycles; /* the phone's time, microseconds and CPU cycles */
    u16 id;          /* IP identification */
    u32 iss;
    u32 head, n; /* packets that wait for the phone */
    u16 len[OUT_MAX];
    u8 pkt[OUT_MAX][MTU];
    Tcp tcp[TCP_MAX];
    Udp udp[UDP_MAX];
    Lookup *dns[DNS_MAX];
};

static u32 get16(const u8 *p)
{
    return (u32)p[0] << 8 | p[1];
}

static u32 get32(const u8 *p)
{
    return get16(p) << 16 | get16(p + 2);
}

static void put16(u8 *p, u32 v)
{
    p[0] = (u8)(v >> 8);
    p[1] = (u8)v;
}

static void put32(u8 *p, u32 v)
{
    put16(p, v >> 16);
    put16(p + 2, v);
}

/* The Internet checksum (RFC 1071), sum being what comes before p. */
static u32 sum16(u32 sum, const u8 *p, u32 n)
{
    for (; n > 1; n -= 2, p += 2) {
        sum += get16(p);
    }
    if (n) {
        sum += (u32)p[0] << 8;
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFFu) + (sum >> 16);
    }
    return sum;
}

static u32 pseudo(u32 src, u32 dst, u32 proto, u32 n)
{
    return (src >> 16) + (src & 0xFFFFu) + (dst >> 16) + (dst & 0xFFFFu) + proto + n;
}

/* --- Packets to the phone ----------------------------------------------- */

static u32 room(const NgNetGw *g)
{
    return OUT_MAX - g->n;
}

/* Queues an IP packet with n octets of payload p at offset off of its
 * datagram. */
static void ip_out(NgNetGw *g, u32 src, u32 proto, u32 id, u32 off, int more, const u8 *p, u32 n)
{
    u32 i = (g->head + g->n) % OUT_MAX;
    u8 *h = g->pkt[i];
    if (!room(g) || n > MTU - 20u) {
        return;
    }
    SDL_memset(h, 0, 20);
    h[0] = 0x45;
    put16(h + 2, 20u + n);
    put16(h + 4, id);
    put16(h + 6, (more ? 0x2000u : 0u) | off / 8u);
    h[8] = 64;
    h[9] = (u8)proto;
    put32(h + 12, src);
    put32(h + 16, PHONE);
    put16(h + 10, ~sum16(0, h, 20));
    SDL_memcpy(h + 20, p, n);
    g->len[i] = (u16)(20u + n);
    g->n++;
}

static void udp_out(NgNetGw *g, u32 src, u32 sport, u32 dport, const u8 *p, u32 n)
{
    static const u32 part = (MTU - 20u) & ~7u;
    u8 *d;
    u32 off, len = n + 8u, sum;
    if (len > 65515u || (len + part - 1u) / part > room(g)) {
        return; /* lost, as on any network that is too busy */
    }
    d = (u8 *)SDL_malloc(len);
    if (!d) {
        return;
    }
    put16(d, sport);
    put16(d + 2, dport);
    put16(d + 4, len);
    put16(d + 6, 0);
    SDL_memcpy(d + 8, p, n);
    sum = ~sum16(pseudo(src, PHONE, IP_UDP, len), d, len) & 0xFFFFu;
    put16(d + 6, sum ? sum : 0xFFFFu);
    g->id++;
    for (off = 0; off < len; off += part) {
        u32 k = SDL_min(part, len - off);
        ip_out(g, src, IP_UDP, g->id, off, off + k < len, d + off, k);
    }
    SDL_free(d);
}

/* Tells the phone that its packet pkt cannot be delivered. */
static void unreachable(NgNetGw *g, const u8 *pkt, u32 n, u32 code)
{
    u8 m[8 + 68] = { 3 };
    u32 k = SDL_min(n, (u32)(pkt[0] & 15u) * 4u + 8u);
    m[1] = (u8)code;
    SDL_memcpy(m + 8, pkt, k);
    put16(m + 2, ~sum16(0, m, 8u + k));
    ip_out(g, HOST, IP_ICMP, ++g->id, 0, 0, m, 8u + k);
}

static void tcp_out(NgNetGw *g, u32 src, u32 sport, u32 dport, u32 seq, u32 ack, u32 flags, u32 wnd, const u8 *p,
                    u32 n)
{
    u8 s[MTU - 20u] = { 0 };
    u32 h = flags & SYN ? 24u : 20u;
    if (n > sizeof s - h) {
        return;
    }
    put16(s, sport);
    put16(s + 2, dport);
    put32(s + 4, seq);
    put32(s + 8, ack);
    s[12] = (u8)(h / 4u << 4);
    s[13] = (u8)flags;
    put16(s + 14, wnd);
    if (flags & SYN) { /* the segment size taken */
        s[20] = 2;
        s[21] = 4;
        put16(s + 22, MTU - 40u);
    }
    if (n) {
        SDL_memcpy(s + h, p, n);
    }
    put16(s + 16, ~sum16(pseudo(src, PHONE, IP_TCP, h + n), s, h + n));
    ip_out(g, src, IP_TCP, ++g->id, 0, 0, s, h + n);
}

/* --- Addresses ---------------------------------------------------------- */

/* Whether the phone may send to addr: not to this network (but for the
 * gateway), to the host's loopback by its number, or to a group. */
static int routable(u32 addr)
{
    u32 net = addr >> 24;
    return addr == HOST || (addr >> 8 != HOST >> 8 && net != 0u && net != 127u && net < 224u);
}

static NET_Address *resolve(u32 addr)
{
    char s[16];
    NET_Address *a;
    if (addr == HOST) {
        addr = LOCAL;
    }
    SDL_snprintf(s, sizeof s, "%u.%u.%u.%u", (unsigned)(addr >> 24), (unsigned)(addr >> 16 & 255u),
                 (unsigned)(addr >> 8 & 255u), (unsigned)(addr & 255u));
    a = NET_ResolveHostname(s);
    /* A number needs no look-up, only the resolver thread's turn. */
    if (a && NET_WaitUntilResolved(a, 1000) != NET_SUCCESS) {
        NET_UnrefAddress(a);
        a = NULL;
    }
    return a;
}

/* The IPv4 address in a, as the phone knows it; 0 if it is none. */
static u32 address_of(NET_Address *a)
{
    int n = 0;
    const void *p = NET_GetAddressBytes(a, &n);
    struct sockaddr_in in;
    u32 v;
    if (!p || n < (int)sizeof in) {
        return 0;
    }
    SDL_memcpy(&in, p, sizeof in);
    if (in.sin_family != AF_INET) {
        return 0;
    }
    v = SDL_Swap32BE((u32)in.sin_addr.s_addr);
    return v == LOCAL ? HOST : v;
}

/* --- TCP ---------------------------------------------------------------- */

static void tcp_free(Tcp *t)
{
    NET_DestroyStreamSocket(t->s);
    t->s = NULL;
    t->state = TCP_FREE;
}

static u32 tcp_window(const Tcp *t)
{
    int held = t->s ? NET_GetStreamSocketPendingWrites(t->s) : 0;
    return held < 0 || held >= (int)TCP_WND ? 0u : TCP_WND - (u32)held;
}

static void tcp_reset(NgNetGw *g, Tcp *t)
{
    tcp_out(g, t->addr, t->port, t->phone_port, t->nxt, t->rcv, RST | ACK, 0, NULL, 0);
    tcp_free(t);
}

static void tcp_send_syn(NgNetGw *g, Tcp *t)
{
    tcp_out(g, t->addr, t->port, t->phone_port, t->una - 1u, t->rcv, SYN | ACK, TCP_WND, NULL, 0);
    t->ack = 0;
    t->rto_at = g->now + t->rto;
}

static void tcp_syn(NgNetGw *g, u32 dst, const u8 *s, u32 h)
{
    Tcp *t = NULL;
    NET_Address *a;
    u32 i;
    for (i = 0; i < TCP_MAX && !t; i++) {
        if (g->tcp[i].state == TCP_FREE) {
            t = &g->tcp[i];
        }
    }
    a = t && routable(dst) ? resolve(dst) : NULL;
    if (a) {
        SDL_memset(t, 0, sizeof *t);
        t->s = NET_CreateClient(a, (Uint16)get16(s + 2), 0);
        NET_UnrefAddress(a);
    }
    if (!t || !t->s) {
        tcp_out(g, dst, get16(s + 2), get16(s), 0, get32(s + 4) + 1u, RST | ACK, 0, NULL, 0);
        return;
    }
    t->state = TCP_CONNECTING;
    t->addr = dst;
    t->port = (u16)get16(s + 2);
    t->phone_port = (u16)get16(s);
    t->rcv = get32(s + 4) + 1u;
    g->iss += 64001u;
    t->una = t->nxt = t->max = g->iss;
    t->wnd = get16(s + 14);
    t->mss = 536;
    t->rto = RTO_US;
    for (i = 20; i < h && s[i];) { /* options */
        if (s[i] == 1) {
            i++;
        } else if (i + 1u >= h || s[i + 1u] < 2u || i + s[i + 1u] > h) {
            break;
        } else {
            if (s[i] == 2 && s[i + 1u] == 4) {
                t->mss = get16(s + i + 2u);
            }
            i += s[i + 1u];
        }
    }
    t->mss = SDL_clamp(t->mss, 64u, MTU - 40u);
    ng_log(NG_LOG_DEBUG, "net: tcp %u to %u.%u.%u.%u:%u", t->phone_port, (unsigned)(dst >> 24),
           (unsigned)(dst >> 16 & 255u), (unsigned)(dst >> 8 & 255u), (unsigned)(dst & 255u), t->port);
}

static void tcp_acked(NgNetGw *g, Tcp *t, u32 ack)
{
    u32 k = ack - t->una;
    if (!k || k > t->max - t->una) {
        return;
    }
    t->tries = 0;
    t->rto = RTO_US;
    if (k > t->n) { /* the FIN too */
        t->una += t->n + 1u;
        t->n = 0;
        t->fin_sent = 2;
        t->heard = g->now;
    } else {
        SDL_memmove(t->buf, t->buf + k, t->n - k);
        t->n -= k;
        t->una = ack;
    }
    if (t->nxt - t->una > t->max - t->una) { /* it had more than what is being sent again */
        t->nxt = t->una;
    }
    t->rto_at = t->nxt == t->una ? 0 : g->now + t->rto;
}

/* A TCP segment of n octets, h of them its header. */
static void tcp_in(NgNetGw *g, u32 dst, const u8 *s, u32 n, u32 h)
{
    u32 flags = s[13], seq = get32(s + 4), ack = get32(s + 8), len = n - h, skip, i;
    const u8 *data = s + h;
    Tcp *t = NULL;
    for (i = 0; i < TCP_MAX && !t; i++) {
        Tcp *c = &g->tcp[i];
        if (c->state != TCP_FREE && c->addr == dst && c->port == get16(s + 2) && c->phone_port == get16(s)) {
            t = c;
        }
    }
    if (flags & RST) {
        if (t) {
            tcp_free(t);
        }
        return;
    }
    if ((flags & (SYN | ACK)) == SYN) {
        if (t && t->rcv == seq + 1u && t->state != TCP_OPEN) { /* sent again */
            if (t->state == TCP_SYN) {
                tcp_send_syn(g, t);
            }
            return;
        }
        if (t) { /* the phone started over */
            tcp_free(t);
        }
        tcp_syn(g, dst, s, h);
        return;
    }
    if (!t) {
        if (flags & ACK) {
            tcp_out(g, dst, get16(s + 2), get16(s), ack, 0, RST, 0, NULL, 0);
        }
        return;
    }
    if (t->state == TCP_CONNECTING || !(flags & ACK)) {
        return;
    }
    if (t->state == TCP_SYN) {
        if (ack != t->una) {
            tcp_out(g, dst, t->port, t->phone_port, ack, 0, RST, 0, NULL, 0);
            return;
        }
        t->state = TCP_OPEN;
        t->rto_at = 0;
        t->rto = RTO_US;
        t->tries = 0;
        t->heard = g->now;
    }
    t->wnd = get16(s + 14);
    tcp_acked(g, t, ack);

    /* Data in order only; what is ahead comes again. */
    skip = t->rcv - seq;
    if (len || (flags & FIN)) {
        t->ack = 1;
    }
    if (skip > len || t->fin_in) {
        return;
    }
    data += skip;
    len -= skip;
    if (len) {
        u32 k = SDL_min(len, tcp_window(t));
        if (!t->s || !NET_WriteToStreamSocket(t->s, data, (int)k)) {
            tcp_reset(g, t);
            return;
        }
        t->rcv += k;
        t->heard = g->now;
        if (k < len) {
            return;
        }
    }
    if (flags & FIN) {
        t->rcv++;
        t->fin_in = 1;
        t->heard = g->now;
    }
}

/* Notes how far sending got. */
static void sent(Tcp *t)
{
    if (t->nxt - t->una > t->max - t->una) {
        t->max = t->nxt;
    }
}

/* Sends what the phone's window and the queue have room for. */
static void tcp_push(NgNetGw *g, Tcp *t)
{
    while (room(g) > OUT_MAX / 2u && t->fin_sent == 0) {
        u32 out = t->nxt - t->una, k = t->n - out;
        u32 wnd = SDL_min(t->wnd, TCP_AHEAD * t->mss);
        k = SDL_min(k, t->mss);
        k = SDL_min(k, wnd > out ? wnd - out : 0u);
        if (k && (k == t->mss || !out || (t->eof && out + k == t->n))) {
            u32 fin = t->eof && out + k == t->n ? FIN : 0u;
            tcp_out(g, t->addr, t->port, t->phone_port, t->nxt, t->rcv, ACK | PSH | fin, tcp_window(t), t->buf + out,
                    k);
            t->nxt += k + (fin ? 1u : 0u);
            t->fin_sent = fin ? 1u : 0u;
        } else if (t->eof && out == t->n) {
            tcp_out(g, t->addr, t->port, t->phone_port, t->nxt, t->rcv, ACK | FIN, tcp_window(t), NULL, 0);
            t->nxt++;
            t->fin_sent = 1;
        } else {
            break;
        }
        t->ack = 0;
        sent(t);
        if (!t->rto_at) {
            t->rto_at = g->now + t->rto;
        }
    }
    /* A closed window: ask again from time to time (below). */
    if (!t->rto_at && t->n && !t->wnd) {
        t->rto_at = g->now + t->rto;
    }
}

static void tcp_timeout(NgNetGw *g, Tcp *t)
{
    if (++t->tries > TRIES) {
        tcp_reset(g, t);
        return;
    }
    t->rto = SDL_min(t->rto * 2u, RTO_MAX);
    if (t->state == TCP_SYN) {
        tcp_send_syn(g, t);
        return;
    }
    t->rto_at = 0;
    if (t->n && !t->wnd) { /* one octet the phone need not take */
        t->nxt = SDL_max(t->nxt - t->una, 1u) + t->una;
        sent(t);
        tcp_out(g, t->addr, t->port, t->phone_port, t->una, t->rcv, ACK, tcp_window(t), t->buf, 1);
        t->rto_at = g->now + t->rto;
        return;
    }
    t->nxt = t->una; /* everything again */
    if (t->fin_sent == 1) {
        t->fin_sent = 0;
    }
}

static void tcp_poll(NgNetGw *g, Tcp *t)
{
    if (t->state == TCP_CONNECTING) {
        NET_Status st = NET_GetConnectionStatus(t->s);
        if (st == NET_FAILURE) {
            tcp_reset(g, t);
        } else if (st == NET_SUCCESS && room(g)) {
            t->state = TCP_SYN;
            tcp_send_syn(g, t);
        }
        return;
    }
    if (t->s && t->n < TCP_BUF && !t->eof) {
        int k = NET_ReadFromStreamSocket(t->s, t->buf + t->n, (int)(TCP_BUF - t->n));
        if (k > 0) {
            t->n += (u32)k;
            t->heard = g->now;
        } else if (k < 0 || (t->fin_in && g->now - t->heard > LINGER_US && !NET_GetStreamSocketPendingWrites(t->s))) {
            t->eof = 1;
            NET_DestroyStreamSocket(t->s);
            t->s = NULL;
        }
    }
    if (t->rto_at && g->now >= t->rto_at) {
        tcp_timeout(g, t);
    }
    if (t->state != TCP_OPEN) {
        return;
    }
    tcp_push(g, t);
    if (t->ack && room(g)) {
        t->ack = 0;
        tcp_out(g, t->addr, t->port, t->phone_port, t->nxt, t->rcv, ACK, tcp_window(t), NULL, 0);
    }
    if (t->fin_in && t->fin_sent == 2 && !t->ack) {
        tcp_free(t);
    } else if (!t->fin_in && t->fin_sent == 2 && !t->s && g->now - t->heard > CLOSE_US) {
        tcp_reset(g, t); /* a program that never closes would use up the slots */
    }
}

/* --- Name lookups (RFC 1035) --------------------------------------------- */

static void lookup_unref(Lookup *l)
{
    if (SDL_AtomicDecRef(&l->refs)) {
        SDL_free(l);
    }
}

/* SDL3_net gives one address for a name, which can be an IPv6 one; the
 * phone needs the IPv4 ones. */
static int SDLCALL lookup_thread(void *data)
{
    Lookup *l = (Lookup *)data;
    struct addrinfo hints, *list = NULL, *i;
    int rc;
    SDL_memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    rc = getaddrinfo(l->name, NULL, &hints, &list);
    if (rc) {
        l->failed = rc == EAI_NONAME ? 3 : 2; /* no such name, or no answer */
#ifdef EAI_NODATA
        if (rc == EAI_NODATA && rc != EAI_NONAME) {
            l->failed = 0; /* a name without an IPv4 address */
        }
#endif
    }
    for (i = rc ? NULL : list; i && l->n < DNS_ADDR; i = i->ai_next) {
        struct sockaddr_in in;
        SDL_memcpy(&in, i->ai_addr, sizeof in);
        l->addr[l->n++] = SDL_Swap32BE((u32)in.sin_addr.s_addr);
    }
    if (!rc) {
        freeaddrinfo(list);
    }
    SDL_SetAtomicInt(&l->done, 1);
    lookup_unref(l);
    return 0;
}

static void dns_answer(NgNetGw *g, u32 port, const u8 *q, u32 qn, int code, const u32 *addr, u32 n)
{
    u8 a[512];
    u32 i;
    n = SDL_min(n, (512u - qn) / 16u);
    SDL_memcpy(a, q, qn);
    a[2] = (u8)(0x80u | (q[2] & 0x79u)); /* a response; opcode and RD as asked */
    a[3] = (u8)(0x80u | (u32)code);      /* recursion available */
    SDL_memset(a + 6, 0, 6);
    a[7] = (u8)n;
    for (i = 0; i < n; i++, qn += 16u) {
        put16(a + qn, 0xC00C); /* the name asked for */
        put16(a + qn + 2, 1);
        put16(a + qn + 4, 1);
        put32(a + qn + 6, DNS_TTL);
        put16(a + qn + 10, 4);
        put32(a + qn + 12, addr[i]);
    }
    udp_out(g, DNS, 53, port, a, qn);
}

static void dns_in(NgNetGw *g, u32 port, const u8 *q, u32 n)
{
    char name[256];
    u32 at = 12, k = 0, i, type;
    Lookup *l;
    SDL_Thread *th;
    if (n < 17 || n > 512 || (q[2] & 0x80u)) {
        return;
    }
    if ((q[2] & 0x78u) || get16(q + 4) != 1) {
        dns_answer(g, port, q, 12, 4, NULL, 0); /* not implemented */
        return;
    }
    while (at < n && q[at]) {
        u32 len = q[at++];
        if (len > 63 || at + len >= n || k + len + 2u > sizeof name) {
            return;
        }
        if (k) {
            name[k++] = '.';
        }
        for (i = 0; i < len; i++) {
            name[k++] = q[at + i] > 32 && q[at + i] < 127 ? (char)q[at + i] : '?';
        }
        at += len;
    }
    if (at + 5u > n) {
        return;
    }
    name[k] = 0;
    type = get16(q + at + 1u);
    at += 5;
    ng_log(NG_LOG_DEBUG, "net: look up %s, type %u", name, (unsigned)type);
    if (type != 1 || !k) { /* only addresses are known */
        dns_answer(g, port, q, at, 0, NULL, 0);
        return;
    }
    for (i = 0; i < DNS_MAX; i++) {
        if (g->dns[i] && g->dns[i]->phone_port == port && get16(g->dns[i]->q) == get16(q)) {
            return; /* asked again */
        }
    }
    for (i = 0; i < DNS_MAX && g->dns[i]; i++) {
    }
    l = i < DNS_MAX ? (Lookup *)SDL_calloc(1, sizeof *l) : NULL;
    if (!l) {
        return;
    }
    SDL_SetAtomicInt(&l->refs, 2);
    SDL_memcpy(l->name, name, k + 1u);
    SDL_memcpy(l->q, q, at);
    l->qn = at;
    l->phone_port = (u16)port;
    th = SDL_CreateThread(lookup_thread, "lookup", l);
    if (!th) {
        SDL_free(l);
        return;
    }
    SDL_DetachThread(th);
    g->dns[i] = l;
}

static void dns_poll(NgNetGw *g)
{
    u32 i;
    for (i = 0; i < DNS_MAX; i++) {
        Lookup *l = g->dns[i];
        if (l && SDL_GetAtomicInt(&l->done) && room(g)) {
            dns_answer(g, l->phone_port, l->q, l->qn, l->failed, l->addr, l->n);
            lookup_unref(l);
            g->dns[i] = NULL;
        }
    }
}

/* --- UDP ---------------------------------------------------------------- */

static void udp_free(Udp *u)
{
    NET_DestroyDatagramSocket(u->s);
    u->s = NULL;
}

/* A datagram of the phone's; 0 when it cannot be sent. */
static int udp_in(NgNetGw *g, u32 dst, const u8 *d, u32 n)
{
    Udp *u = NULL, *old = NULL;
    u32 i, sport = get16(d), dport = get16(d + 2);
    NET_Address *a;
    int ok;
    for (i = 0; i < UDP_MAX; i++) {
        Udp *c = &g->udp[i];
        if (c->s && c->phone_port == sport) {
            u = c;
            break;
        }
        if (!old || !c->s || (old->s && c->used < old->used)) {
            old = c;
        }
    }
    a = resolve(dst);
    if (!a) {
        return 0;
    }
    if (!u) {
        u = old;
        udp_free(u);
        SDL_memset(u, 0, sizeof *u);
        u->s = NET_CreateDatagramSocket(NULL, 0, 0);
        u->phone_port = (u16)sport;
        if (!u->s) {
            NET_UnrefAddress(a);
            return 0;
        }
    }
    u->used = g->now;
    for (i = 0; i < UDP_PEERS && (u->addr[i] != dst || u->port[i] != dport); i++) {
    }
    if (i == UDP_PEERS) {
        u->addr[u->next] = dst;
        u->port[u->next] = (u16)dport;
        u->next = (u8)((u->next + 1u) % UDP_PEERS);
    }
    ok = NET_SendDatagram(u->s, a, (Uint16)dport, d + 8, (int)(n - 8u));
    NET_UnrefAddress(a);
    return ok;
}

static void udp_poll(NgNetGw *g, Udp *u)
{
    NET_Datagram *d = NULL;
    while (room(g) > OUT_MAX / 2u && NET_ReceiveDatagram(u->s, &d) && d) {
        u32 addr = address_of(d->addr), i;
        for (i = 0; i < UDP_PEERS; i++) {
            if (addr && u->addr[i] == addr && u->port[i] == d->port) {
                udp_out(g, addr, d->port, u->phone_port, d->buf, (u32)d->buflen);
                u->used = g->now;
                break;
            }
        }
        NET_DestroyDatagram(d);
        d = NULL;
    }
    if (g->now - u->used > UDP_IDLE_US) {
        udp_free(u);
    }
}

/* --- The gateway -------------------------------------------------------- */

void ng_netgw_packet(void *ctx, const u8 *pkt, u32 n)
{
    NgNetGw *g = (NgNetGw *)ctx;
    u32 h, dst, len;
    const u8 *p;
    if (n < 20 || pkt[0] >> 4 != 4) {
        return;
    }
    h = (pkt[0] & 15u) * 4u;
    len = get16(pkt + 2);
    if (h < 20 || len < h || len > n || sum16(0, pkt, h) != 0xFFFFu) {
        return;
    }
    if (get16(pkt + 6) & 0x3FFFu) {
        ng_log(NG_LOG_WARN, "net: a fragment of an IP packet from the phone is not supported");
        return;
    }
    dst = get32(pkt + 16);
    p = pkt + h;
    n = len - h;
    if (pkt[9] == IP_TCP && n >= 20) {
        u32 th = (u32)(p[12] >> 4) * 4u;
        if (th >= 20 && th <= n && sum16(pseudo(get32(pkt + 12), dst, IP_TCP, n), p, n) == 0xFFFFu) {
            tcp_in(g, dst, p, n, th);
        }
    } else if (pkt[9] == IP_UDP && n >= 8) {
        u32 ul = get16(p + 4);
        if (ul < 8 || ul > n ||
            (get16(p + 6) && sum16(pseudo(get32(pkt + 12), dst, IP_UDP, ul), p, ul) != 0xFFFFu)) {
            return;
        }
        if (dst == DNS && get16(p + 2) == 53) {
            dns_in(g, get16(p), p + 8, ul - 8u);
        } else if (dst == DNS) {
            unreachable(g, pkt, len, 3); /* port */
        } else if (dst != 0xFFFFFFFFu && (!routable(dst) || !udp_in(g, dst, p, ul))) {
            unreachable(g, pkt, len, 1); /* host */
        }
    } else if (pkt[9] == IP_ICMP && n >= 8 && n <= MTU - 20u && p[0] == 8 && (dst == HOST || dst == DNS)) {
        u8 m[MTU - 20u];
        SDL_memcpy(m, p, n);
        m[0] = 0; /* echo reply */
        put16(m + 2, 0);
        put16(m + 2, ~sum16(0, m, n));
        ip_out(g, dst, IP_ICMP, ++g->id, 0, 0, m, n);
    }
}

/* Ends every connection. */
static void drop_all(NgNetGw *g)
{
    u32 i;
    for (i = 0; i < TCP_MAX; i++) {
        if (g->tcp[i].state != TCP_FREE) {
            tcp_free(&g->tcp[i]);
        }
    }
    for (i = 0; i < UDP_MAX; i++) {
        if (g->udp[i].s) {
            udp_free(&g->udp[i]);
        }
    }
    for (i = 0; i < DNS_MAX; i++) {
        if (g->dns[i]) {
            lookup_unref(g->dns[i]);
            g->dns[i] = NULL;
        }
    }
    g->n = 0;
}

void ng_netgw_poll(NgNetGw *g, u64 cycles, u32 hz)
{
    u32 i;
    if (cycles > g->cycles && hz) {
        g->now += (cycles - g->cycles) * 1000000u / hz;
    }
    g->cycles = cycles;
    for (i = 0; i < TCP_MAX; i++) {
        if (g->tcp[i].state != TCP_FREE) {
            tcp_poll(g, &g->tcp[i]);
        }
    }
    for (i = 0; i < UDP_MAX; i++) {
        if (g->udp[i].s) {
            udp_poll(g, &g->udp[i]);
        }
    }
    dns_poll(g);
    while (g->n) {
        int r = g->out(g->ctx, g->pkt[g->head], g->len[g->head]);
        if (r < 0) {
            drop_all(g);
        }
        if (r <= 0) {
            break;
        }
        g->head = (g->head + 1u) % OUT_MAX;
        g->n--;
    }
}

NgNetGw *ng_netgw_open(NgNetGwOut *out, void *ctx, char *err, int errlen)
{
    NgNetGw *g;
    if (!NET_Init()) {
        SDL_snprintf(err, (size_t)errlen, "SDL_net: %s", SDL_GetError());
        return NULL;
    }
    g = (NgNetGw *)SDL_calloc(1, sizeof *g);
    if (!g) {
        SDL_snprintf(err, (size_t)errlen, "out of memory");
        NET_Quit();
        return NULL;
    }
    g->out = out;
    g->ctx = ctx;
    g->iss = SDL_rand_bits();
    return g;
}

void ng_netgw_close(NgNetGw *g)
{
    if (g) {
        drop_all(g);
        SDL_free(g);
        NET_Quit();
    }
}

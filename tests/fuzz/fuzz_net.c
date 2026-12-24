/* The phone's network gateway against made-up packets. SDL3_net and the name
 * look-up are replaced, so that nothing reaches the computer's network: what
 * the other side does comes from the fuzzer's bytes too. */
#define _DEFAULT_SOURCE
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

#include "fuzz.h"

#include <SDL3/SDL.h>
#include <SDL3_net/SDL_net.h>
#include <string.h>

static int some_address;

/* Each socket is an allocation, so that using a closed one is found. */
static void *made(void)
{
    char *s = (char *)SDL_malloc(1);
    if (s) {
        *s = 1;
    }
    return s;
}

static int alive(void *s) { return *(volatile char *)s; }

static int fake_getaddrinfo(const char *name, const char *service, const struct addrinfo *hints, struct addrinfo **out)
{
    static struct addrinfo ai[12];
    static struct sockaddr_in in;
    int i, n = (int)(strlen(name) % 12);
    (void)service;
    (void)hints;
    if (n == 11) {
        return EAI_NONAME;
    }
    in.sin_family = AF_INET;
    in.sin_addr.s_addr = 0x01020304;
    for (i = 0; i <= n; i++) {
        ai[i].ai_addr = (struct sockaddr *)&in;
        ai[i].ai_next = i < n ? &ai[i + 1] : NULL;
    }
    *out = ai;
    return 0;
}

static const void *fake_address(int *n)
{
    static struct sockaddr_in in;
    in.sin_family = AF_INET;
    in.sin_addr.s_addr = SDL_Swap32BE(0x7F000001u);
    *n = (int)sizeof in;
    return &in;
}

static NET_Status fake_status(void *s)
{
    u32 k = alive(s) ? fz8() & 7u : 0u;
    return k < 5u ? NET_SUCCESS : k == 5u ? NET_FAILURE
                                          : NET_WAITING;
}

static int fake_read(void *s, void *buf, int cap)
{
    int k = alive(s) ? (int)fz8() : 0;
    if (k == 255) {
        return -1;
    }
    k = SDL_min(64 * k, cap);
    memset(buf, 'A', (size_t)k);
    return k;
}

static bool fake_receive(void *s, NET_Datagram **d)
{
    static Uint8 buf[65536];
    static NET_Datagram g;
    *d = NULL;
    if (alive(s) && (fz8() & 1u)) {
        g.addr = (NET_Address *)&some_address;
        g.port = (Uint16)fz16();
        g.buf = buf;
        g.buflen = (int)fz16();
        *d = &g;
    }
    return (fz8() & 31u) != 0;
}

#define getaddrinfo                              fake_getaddrinfo
#define freeaddrinfo(a)                          ((void)(a))
#define NET_Init()                               true
#define NET_Quit()                               ((void)0)
#define NET_ResolveHostname(name)                ((void)(name), (NET_Address *)&some_address)
#define NET_WaitUntilResolved(a, ms)             ((fz8() & 7u) ? NET_SUCCESS : NET_FAILURE)
#define NET_UnrefAddress(a)                      ((void)(a))
#define NET_GetAddressBytes(a, n)                ((void)(a), fake_address(n))
#define NET_CreateClient(a, port, props)         ((fz8() & 7u) ? (NET_StreamSocket *)made() : NULL)
#define NET_DestroyStreamSocket(s)               SDL_free(s)
#define NET_GetConnectionStatus(s)               fake_status(s)
#define NET_GetStreamSocketPendingWrites(s)      (alive(s) ? (int)(fz8() & 1u) : 0)
#define NET_ReadFromStreamSocket(s, buf, n)      fake_read(s, buf, n)
#define NET_WriteToStreamSocket(s, buf, n)       ((void)(buf), (void)(n), alive(s) && (fz8() & 31u))
#define NET_CreateDatagramSocket(a, port, props) ((NET_DatagramSocket *)made())
#define NET_DestroyDatagramSocket(s)             SDL_free(s)
#define NET_SendDatagram(s, a, port, buf, n)     ((void)(a), (void)(buf), (void)(n), alive(s) && (fz8() & 15u))
#define NET_ReceiveDatagram(s, d)                fake_receive(s, d)
#define NET_DestroyDatagram(d)                   ((void)(d))

#include "../../src/frontend/netgw.c"

static int to_phone(void *ctx, const u8 *pkt, u32 n)
{
    static u8 copy[2048];
    u32 k = fz8() & 7u;
    (void)ctx;
    memcpy(copy, pkt, SDL_min(n, (u32)sizeof copy));
    return k > 1u ? 1 : (int)k - 1;
}

/* One packet: mostly well-formed headers, with the checksums made right so
 * that it is not turned away at the door. */
static u32 make_packet(u8 *p, u32 cap, u32 op)
{
    static const u32 to[4] = { HOST, DNS, 0x01020304u, LOCAL };
    static const u8 protocol[3] = { IP_TCP, IP_UDP, IP_ICMP };
    static const u32 sum_at[3] = { 16, 6, 2 };
    u32 kind = op % 3u, body = fz8() + (op & 1u ? 4u * fz8() : 0u), n = SDL_min(20u + body, cap), i;
    memset(p, 0, 20);
    p[0] = 0x45;
    p[8] = 64;
    p[9] = protocol[kind];
    put32(p + 12, PHONE);
    put32(p + 16, to[fz8() & 3u]);
    for (i = 20; i < n; i++) {
        p[i] = (u8)fz8();
    }
    put16(p + 2, n);
    if (kind == 0 && n >= 40u && (op & 8u)) {
        p[20] = p[22] = 0; /* few ports, so that segments meet a connection */
        p[21] &= 3;
        p[23] &= 3;
        p[32] = 0x50;
        p[33] &= 0x1F;
    }
    if (kind == 1 && n >= 28u) {
        put16(p + 24, n - 20u);
        if (op & 8u) {
            put16(p + 22, 53);
        }
    }
    if (n >= 20u + sum_at[kind] + 2u) {
        u8 *s = p + 20 + sum_at[kind];
        put16(s, 0);
        put16(s, ~sum16(kind == 2 ? 0 : pseudo(PHONE, get32(p + 16), p[9], n - 20u), p + 20, n - 20u) & 0xFFFFu);
    }
    put16(p + 10, ~sum16(0, p, 20) & 0xFFFFu);
    return (op & 16u) && n > 40u ? n - (fz8() & 7u) : n; /* sometimes cut short */
}

void fuzz_net(void)
{
    char err[96];
    u64 now = 0;
    NgNetGw *g = ng_netgw_open(to_phone, NULL, err, (int)sizeof err);
    while (g && fz_n) {
        u8 p[MTU];
        u32 op = fz8();
        if (op < 200u) {
            u32 n = make_packet(p, (u32)sizeof p, op);
            ng_netgw_packet(g, p, n);
        }
        now += op & 32u ? 100000u * (u64)fz16() : 1000u * fz8();
        ng_netgw_poll(g, now, 26000000u);
    }
    ng_netgw_close(g);
}

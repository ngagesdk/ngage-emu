/* ngage-emu: a real N-Gage as the controller (pad.h). */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE /* getaddrinfo(), SOCK_CLOEXEC */
#endif

#ifdef _WIN32
#include <winsock2.h>

#include <ws2bth.h>
#include <ws2tcpip.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#include "keys.h"
#include "log.h"
#include "pad.h"

#include <SDL3/SDL.h>

#define PAD_CHANNEL 2    /* as in the phone's pad.h */
#define PAD_SILENT  1500 /* ms; it says something every 250 */
#define PAD_CONNECT 15000
#define PAD_AGAIN   3000 /* after an attempt */
#define PAD_MESSAGE 8

#ifdef _WIN32
typedef SOCKET Sock;
#define NO_SOCK        INVALID_SOCKET
#define sock_close(s)  closesocket(s)
#define sock_goes_on() (WSAGetLastError() == WSAEWOULDBLOCK)
#define SOCK_FDS(s)    0
#define ADDRESS_LEN(n) ((int)(n))
#else
typedef int Sock;
#define NO_SOCK        (-1)
#define sock_close(s)  close(s)
#define sock_goes_on() (errno == EINPROGRESS || errno == EAGAIN || errno == EWOULDBLOCK)
#define SOCK_FDS(s)    ((s) + 1)
#define ADDRESS_LEN(n) ((socklen_t)(n))
#endif

struct NgPad
{
    char where[128];
    SDL_Thread *thread;
    SDL_AtomicInt stop;
    SDL_AtomicU32 keys;
};

int ng_pad_address(const char *text, unsigned long long *address)
{
    int digits = 0;
    *address = 0;
    for (; *text; text++) {
        int c = SDL_toupper((unsigned char)*text);
        if (c == ':' || c == '-') {
            continue;
        }
        if (!SDL_isxdigit(c) || ++digits > 12) {
            return 0;
        }
        *address = *address << 4 | (unsigned)(c >= 'A' ? c - 'A' + 10 : c - '0');
    }
    return digits == 12;
}

int ng_pad_take(u8 *b, int n, u32 *keys)
{
    int at = 0;
    while (n - at >= PAD_MESSAGE) {
        if (SDL_memcmp(b + at, "NGP1", 4) != 0) {
            return -1;
        }
        *keys = ((u32)b[at + 4] | (u32)b[at + 5] << 8 | (u32)b[at + 6] << 16 | (u32)b[at + 7] << 24) & (NG_KEY_BIT(NG_KEY_COUNT) - 1);
        at += PAD_MESSAGE;
    }
    SDL_memmove(b, b + at, (size_t)(n - at));
    return n - at;
}

static int sock_later(Sock s)
{
#ifdef _WIN32
    u_long on = 1;
    return ioctlsocket(s, FIONBIO, &on);
#else
    return fcntl(s, F_SETFL, O_NONBLOCK);
#endif
}

/* Waits until it can be read, or written: 1, or 0 after ms, or -1 */
static int sock_wait(Sock s, int writes, int ms)
{
    struct timeval t = { ms / 1000, ms % 1000 * 1000 };
    fd_set set, bad;
    int r;
    FD_ZERO(&set);
    FD_ZERO(&bad);
    FD_SET(s, &set);
    FD_SET(s, &bad); /* Windows tells here that it could not connect */
    r = select(SOCK_FDS(s), writes ? NULL : &set, writes ? &set : NULL, &bad, &t);
    return r <= 0 ? r : FD_ISSET(s, &bad) ? -1
                                          : 1;
}

#ifdef _WIN32
/* The first phone that Windows remembers whose name begins with "N-Gage"; 0: none */
static unsigned long long pad_find(void)
{
    union
    {
        WSAQUERYSETW q;
        char room[4096];
    } u;
    HANDLE look;
    DWORD size;
    unsigned long long found = 0;
    SDL_memset(&u, 0, sizeof u);
    u.q.dwSize = sizeof u.q;
    u.q.dwNameSpace = NS_BTH;
    if (WSALookupServiceBeginW(&u.q, LUP_CONTAINERS, &look)) {
        return 0;
    }
    for (size = sizeof u; !found && !WSALookupServiceNextW(look, LUP_CONTAINERS | LUP_RETURN_NAME | LUP_RETURN_ADDR, &size, &u.q); size = sizeof u) {
        if (u.q.lpszServiceInstanceName && !SDL_wcsncmp(u.q.lpszServiceInstanceName, L"N-Gage", 6) && u.q.dwNumberOfCsAddrs) {
            found = ((const SOCKADDR_BTH *)u.q.lpcsaBuffer->RemoteAddr.lpSockaddr)->btAddr;
        }
    }
    WSALookupServiceEnd(look);
    return found;
}
#endif

/* Begins to connect. NO_SOCK if that did not work. */
static Sock pad_connect(const char *where)
{
    Sock s = NO_SOCK;
    int r = -1;
    if (!SDL_strncmp(where, "tcp:", 4)) {
        struct addrinfo ask, *a = NULL;
        char host[128], *port;
        SDL_strlcpy(host, where + 4, sizeof host);
        port = SDL_strrchr(host, ':');
        if (!port) {
            return NO_SOCK;
        }
        *port++ = 0;
        SDL_memset(&ask, 0, sizeof ask);
        ask.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(host, port, &ask, &a) || !a) {
            return NO_SOCK;
        }
        s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s != NO_SOCK && !sock_later(s)) {
            r = connect(s, a->ai_addr, ADDRESS_LEN(a->ai_addrlen));
        }
        freeaddrinfo(a);
    } else {
#if defined(_WIN32)
        SOCKADDR_BTH to; /* packed: no pointer to what is in it */
        unsigned long long address;
        SDL_memset(&to, 0, sizeof to);
        to.addressFamily = AF_BTH;
        to.port = PAD_CHANNEL;
        if (!SDL_strcmp(where, "auto")) {
            address = pad_find();
        } else {
            ng_pad_address(where, &address);
        }
        to.btAddr = address;
        if (!address) {
            return NO_SOCK;
        }
        s = socket(AF_BTH, SOCK_STREAM, BTHPROTO_RFCOMM);
        if (s != NO_SOCK && !sock_later(s)) {
            r = connect(s, (const struct sockaddr *)&to, sizeof to);
        }
#elif defined(__linux__)
        /* struct sockaddr_rc, whose header is not everywhere: family, address with its
         * lowest byte first, channel */
        union
        {
            struct sockaddr any;
            struct
            {
                unsigned short family;
                u8 address[6], channel;
            } rc;
        } to;
        unsigned long long address;
        int i;
        SDL_memset(&to, 0, sizeof to);
        ng_pad_address(where, &address);
        to.rc.family = 31; /* AF_BLUETOOTH */
        to.rc.channel = PAD_CHANNEL;
        for (i = 0; i < 6; i++) {
            to.rc.address[i] = (u8)(address >> 8 * i);
        }
        s = socket(31, SOCK_STREAM | SOCK_CLOEXEC, 3 /* BTPROTO_RFCOMM */);
        if (s != NO_SOCK && !sock_later(s)) {
            r = connect(s, &to.any, sizeof to.rc);
        }
#endif
    }
    if (s != NO_SOCK && r && !sock_goes_on()) {
        sock_close(s);
        s = NO_SOCK;
    }
    return s;
}

static int pad_connected(NgPad *p, Sock s)
{
    int r = 0, e = 0, ms;
#ifdef _WIN32
    int size = sizeof e;
#else
    socklen_t size = sizeof e;
#endif
    for (ms = 0; !r && ms < PAD_CONNECT && !SDL_GetAtomicInt(&p->stop); ms += 100) {
        r = sock_wait(s, 1, 100);
    }
    return r > 0 && !getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&e, &size) && !e;
}

/* Until the phone's app is closed or out of reach */
static void pad_read(NgPad *p, Sock s)
{
    u8 b[PAD_MESSAGE * 32];
    Uint64 heard = SDL_GetTicks();
    u32 keys = 0;
    int n = 0;
    while (!SDL_GetAtomicInt(&p->stop)) {
        int r = sock_wait(s, 0, 100);
        if (r > 0) {
            r = (int)recv(s, (char *)b + n, sizeof b - (size_t)n, 0);
            if (r <= 0) {
                break;
            }
            n = ng_pad_take(b, n + r, &keys);
            if (n < 0) {
                ng_log(NG_LOG_WARN, "controller: this is no N-Gage with nglinux's Controller");
                break;
            }
            SDL_SetAtomicU32(&p->keys, keys);
            heard = SDL_GetTicks();
        } else if (r < 0) {
            break;
        } else if (SDL_GetTicks() - heard > PAD_SILENT) {
            SDL_SetAtomicU32(&p->keys, 0); /* no key stays down when it is gone */
        }
    }
    SDL_SetAtomicU32(&p->keys, 0);
}

static int SDLCALL pad_thread(void *with)
{
    NgPad *p = with;
    while (!SDL_GetAtomicInt(&p->stop)) {
        Sock s = pad_connect(p->where);
        int i;
        if (s != NO_SOCK && pad_connected(p, s)) {
            ng_log(NG_LOG_INFO, "controller: the N-Gage is connected");
            pad_read(p, s);
            ng_log(NG_LOG_INFO, "controller: the N-Gage is gone");
        }
        if (s != NO_SOCK) {
            sock_close(s);
        }
        for (i = 0; i < PAD_AGAIN && !SDL_GetAtomicInt(&p->stop); i += 100) {
            SDL_Delay(100);
        }
    }
    return 0;
}

NgPad *ng_pad_open(const char *where, char *err, int errlen)
{
    unsigned long long address;
    int tcp = !SDL_strncmp(where, "tcp:", 4), any = !SDL_strcmp(where, "auto");
    NgPad *p;
#ifdef _WIN32
    WSADATA data;
#else
    if (any) {
        SDL_snprintf(err, (size_t)errlen, "auto works on Windows only: give the phone's address, which its Bluetooth page shows");
        return NULL;
    }
#endif
#if !defined(_WIN32) && !defined(__linux__)
    if (!tcp) {
        SDL_snprintf(err, (size_t)errlen, "Bluetooth works on Windows and Linux only");
        return NULL;
    }
#endif
    if (!tcp && !any && !ng_pad_address(where, &address)) {
        SDL_snprintf(err, (size_t)errlen, "\"%s\" is no Bluetooth address, such as 00:60:57:12:34:56", where);
        return NULL;
    }
#ifdef _WIN32
    if (WSAStartup(MAKEWORD(2, 2), &data)) {
        SDL_snprintf(err, (size_t)errlen, "Windows' sockets do not start");
        return NULL;
    }
#endif
    p = SDL_calloc(1, sizeof *p);
    if (p) {
        SDL_strlcpy(p->where, where, sizeof p->where);
        p->thread = SDL_CreateThread(pad_thread, "controller", p);
    }
    if (!p || !p->thread) {
        SDL_snprintf(err, (size_t)errlen, "%s", SDL_GetError());
        SDL_free(p);
#ifdef _WIN32
        WSACleanup();
#endif
        return NULL;
    }
    return p;
}

void ng_pad_close(NgPad *p)
{
    if (!p) {
        return;
    }
    SDL_SetAtomicInt(&p->stop, 1);
    SDL_WaitThread(p->thread, NULL);
    SDL_free(p);
#ifdef _WIN32
    WSACleanup();
#endif
}

u32 ng_pad_keys(NgPad *p) { return p ? SDL_GetAtomicU32(&p->keys) : 0; }

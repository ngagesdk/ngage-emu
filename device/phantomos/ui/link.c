/* ngage-link's agent for Linux: a paired computer reaches the phone over
 * Bluetooth, as it does in Symbian (ngage-toolchain, tools/ngage-link/
 * PROTOCOL.md). It also does what BlueZ's bluetoothd would do elsewhere:
 * switches Bluetooth on, keeps the pairings and answers "which services are
 * there?".
 *
 * Drive E: is the memory card, C: the running system, from its /, so that
 * C:\proc\meminfo and the screen, C:\dev\fb0, can be fetched as well. A
 * program that is started writes to C:\out.txt; "reboot" and "off" are
 * programs too.
 *
 * Only paired computers get in, over an encrypted link. To pair, the user
 * interface makes the file LINK_PAIR; for two minutes the phone can then be
 * found, and shows a new PIN for each try. The keys are in bt.txt on the card.
 */
#define STORE_WAITS
#include "store.h"

#include "link.h"
#include "model.h"

#define SOCK_STREAM    1
#define SOCK_RAW       3
#define SOCK_SEQPACKET 5
#define AF_BLUETOOTH   31
#define BTPROTO_L2CAP  0
#define BTPROTO_HCI    1
#define BTPROTO_RFCOMM 3
#define SOL_BLUETOOTH  274
#define BT_SECURITY    4
#define BT_LOW         1
#define BT_MEDIUM      2 /* authenticated and encrypted */

#define MGMT_CHANNEL 3
#define NO_INDEX     0xFFFF

#define KEYS        STORE "bt.txt"
#define MAX_KEYS    8
#define CHANNEL     1
#define PAIR_MS     120000
#define MAX_PAYLOAD 65536
#define OUTPUT      "/out.txt"
#define UPLOAD      "ngl.tmp"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

static u8 frame[10 + MAX_PAYLOAD], reply[10 + MAX_PAYLOAD];

static int sys_socket(int domain, int type, int protocol)
{
    return __sysret(my_syscall3(__NR_socket, domain, type, protocol));
}

static int sys_bind(int fd, const void *a, int n)
{
    return __sysret(my_syscall3(__NR_bind, fd, a, n));
}

static int sys_accept(int fd, int flags)
{
    return __sysret(my_syscall4(__NR_accept4, fd, 0, 0, flags));
}

/* A listening socket that takes only links of this security. */
static int listener(int type, int protocol, const void *address, int n, int security)
{
    int fd = sys_socket(AF_BLUETOOTH, type | O_NONBLOCK, protocol); /* who asked may be gone again */
    u8 s[2] = { (u8)security, 0 };

    if (fd < 0) {
        return -1;
    }
    if (my_syscall5(__NR_setsockopt, fd, SOL_BLUETOOTH, BT_SECURITY, s, 2) < 0 || sys_bind(fd, address, n) ||
        my_syscall2(__NR_listen, fd, 1) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void status(const char *s)
{
    int fd = open(LINK_STATUS, O_WRONLY | O_CREAT | O_TRUNC, 0644);

    if (fd >= 0) {
        write(fd, s, strlen(s));
        close(fd);
    }
}

/* --- the controller: Linux' management interface --- */

enum
{
    READ_INFO = 4,
    SET_POWERED = 5,
    SET_DISCOVERABLE = 6,
    SET_CONNECTABLE = 7,
    SET_BONDABLE = 9,
    SET_CLASS = 0x0E,
    SET_NAME = 0x0F,
    LOAD_KEYS = 0x12,
    PIN_REPLY = 0x16,
    EV_DONE = 1,
    EV_STATUS = 2,
    EV_SETTINGS = 6,
    EV_NEW_KEY = 9,
    EV_PIN = 0x0E
};

typedef struct Key
{
    u8 address[6], type, value[16], pin;
} Key;

static int mgmt = -1;
static int usable;    /* the module is on, and paired computers can connect */
static u32 off_since; /* the kernel restarts a silent module, which can fail; 0: it is on */
#define OFF_MS 10000
static Key keys[MAX_KEYS];
static int key_n;
static int keys_loaded;       /* those on the card are among them */
static unsigned int pair_end; /* 0: not pairing */

static void mgmt_send(int op, const void *data, int n)
{
    static u8 b[6 + 512];

    b[0] = (u8)op;
    b[1] = (u8)(op >> 8);
    b[2] = b[3] = 0;
    b[4] = (u8)n;
    b[5] = (u8)(n >> 8);
    memcpy(b + 6, data, (size_t)n);
    write(mgmt, b, (size_t)n + 6);
}

static void mgmt_set(int op, int v) { mgmt_send(op, &(u8){ (u8)v }, 1); }

/* Linux refuses a PIN by itself unless this is on. With a bridge it has to be; who
 * gets a PIN is for mgmt_event() to say. */
static void bondable(int on) { mgmt_set(SET_BONDABLE, on || !access(BRIDGE_FILE, F_OK)); }

static void discoverable(int on)
{
    u8 d[3] = { (u8)on, on ? PAIR_MS / 1000 : 0, 0 };

    bondable(on);
    mgmt_send(SET_DISCOVERABLE, d, 3);
}

static void send_keys(void)
{
    static u8 b[3 + MAX_KEYS * 25];
    int i, n = 3;

    memset(b, 0, sizeof b);
    b[1] = (u8)key_n;
    for (i = 0; i < key_n; i++, n += 25) { /* address, its type 0, key type, key, PIN length */
        memcpy(b + n, keys[i].address, 6);
        b[n + 7] = keys[i].type;
        memcpy(b + n + 8, keys[i].value, 16);
        b[n + 24] = keys[i].pin;
    }
    mgmt_send(LOAD_KEYS, b, n);
}

static int hex(const char *s, u8 *out, int n)
{
    int i;

    for (i = 0; i < n * 2; i++) {
        int c = s[i], v = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                                                                : -1;

        if (v < 0) {
            return 0;
        }
        out[i / 2] = (u8)(i & 1 ? out[i / 2] | v : v << 4);
    }
    return 1;
}

static char *put_hex(char *p, const u8 *b, int n)
{
    int i;

    for (i = 0; i < n * 2; i++) {
        *p++ = "0123456789ABCDEF"[b[i / 2] >> (i & 1 ? 0 : 4) & 15];
    }
    return p;
}

/* A line of bt.txt: the address as it is sent, key type and PIN length, key. A device
 * that was paired before the card was there keeps its new one. */
static void keys_load(void)
{
    static Store s;
    char line[64];
    int i;

    keys_loaded = 1;
    if (store_read(&s, KEYS)) {
        return;
    }
    while (key_n < MAX_KEYS && store_line(&s, line, sizeof line)) {
        Key k;
        u8 t[2];

        if (strlen(line) == 50 && hex(line, k.address, 6) && hex(line + 13, t, 2) && hex(line + 18, k.value, 16)) {
            k.type = t[0];
            k.pin = t[1];
            for (i = 0; i < key_n && memcmp(keys[i].address, k.address, 6); i++) {
            }
            if (i == key_n) {
                keys[key_n++] = k;
            }
        }
    }
}

static void keys_save(void)
{
    int fd, i, ok = 1;

    if (!keys_loaded || store_broken || store_writable(1)) { /* the file has more than is known here */
        return;
    }
    mkdir("/card/nglinux", 0755);
    fd = open(STORE "bt.tmp", O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0) {
        for (i = 0; i < key_n; i++) {
            char line[64], *p = put_hex(line, keys[i].address, 6);

            *p++ = ' ';
            p = put_hex(p, (u8[]){ keys[i].type, keys[i].pin }, 2);
            *p++ = ' ';
            p = put_hex(p, keys[i].value, 16);
            *p++ = '\n';
            ok &= write(fd, line, (size_t)(p - line)) == p - line;
        }
        ok &= !fsync(fd);
        close(fd);
        if (!ok || syscall(__NR_rename, STORE "bt.tmp", KEYS)) { /* the old one is better than a part */
            unlink(STORE "bt.tmp");
        }
    }
    store_writable(0);
}

/* From /dev/urandom; 0 if it has none. */
static int new_pin(char *pin)
{
    u8 r[LINK_PIN];
    int fd = open("/dev/urandom", O_RDONLY), n = fd < 0 ? 0 : (int)read(fd, r, sizeof r), i;

    if (fd >= 0) {
        close(fd);
    }
    for (i = 0; i < LINK_PIN; i++) {
        pin[i] = (char)('0' + r[i] % 10);
    }
    pin[LINK_PIN] = 0;
    return n == LINK_PIN;
}

#include "bridge.h"

static struct
{
    u8 address[6], pin; /* the PIN length that this device was told; the kernel's event has 0 */
} told;

static void mgmt_event(void)
{
    static u8 b[1024];
    int n = (int)read(mgmt, b, sizeof b), event = b[0] | b[1] << 8, i;
    const u8 *d = b + 6;

    if (n < 6) {
        return;
    }
    if (event == EV_NEW_KEY && n >= 6 + 26) {
        if (!keys_loaded && store_open()) {
            keys_load();
        }
        for (i = 0; i < key_n && memcmp(keys[i].address, d + 1, 6); i++) {
        }
        if (i == MAX_KEYS) { /* the oldest goes */
            memmove(keys, keys + 1, sizeof keys - sizeof keys[0]);
            i--;
        }
        if (i == key_n || memcmp(keys[i].address, d + 1, 6)) {
            keys[i].pin = 0;
        }
        memcpy(keys[i].address, d + 1, 6);
        keys[i].type = d[8];
        memcpy(keys[i].value, d + 9, 16);
        if (!memcmp(told.address, d + 1, 6) && told.pin) { /* else it only changed the key */
            keys[i].pin = told.pin;
        }
        told.pin = 0;
        key_n = i == key_n ? i + 1 : key_n;
        keys_save();
        pair_end = 0;
        discoverable(0);
        status("paired");
    } else if (event == EV_PIN && n >= 6 + 7) {
        char pin[LINK_PIN + 1], text[32];
        u8 r[24];

        memset(r, 0, sizeof r);
        memcpy(r, d, 7);
        if (bridge_wants_pin(d)) {
            r[7] = sizeof BRIDGE_PIN - 1;
            memcpy(r + 8, BRIDGE_PIN, sizeof BRIDGE_PIN - 1);
            mgmt_send(PIN_REPLY, r, 24);
        } else if (pair_end && new_pin(pin)) {
            r[7] = LINK_PIN;
            memcpy(r + 8, pin, LINK_PIN);
            mgmt_send(PIN_REPLY, r, 24);
            snprintf(text, sizeof text, "pin %s", pin);
            status(text);
        } else {
            mgmt_send(PIN_REPLY + 1, r, 7);
        }
        memcpy(told.address, d, 6);
        told.pin = r[7];
    } else if (event == EV_SETTINGS && n >= 6 + 4) {
        off_since = d[0] & 1 ? 0 : ng_ms() | 1;
        if (pair_end && (d[0] & 9) == 1) { /* on, but not to be found: it was started again meanwhile */
            discoverable(1);
        }
    } else if ((event == EV_DONE || event == EV_STATUS) && n >= 9 && !d[2]) {
        if ((d[0] | d[1] << 8) == SET_POWERED) {
            usable = 1;
            status("ready");
            mgmt_send(READ_INFO, "", 0);
        } else if ((d[0] | d[1] << 8) == READ_INFO && n >= 9 + 6) {
            char text[18];
            int i, fd = open(LINK_ADDRESS, O_WRONLY | O_CREAT | O_TRUNC, 0644);

            for (i = 0; i < 6; i++) { /* the last byte first; nolibc has no %02x */
                text[i * 3] = "0123456789ABCDEF"[d[8 - i] >> 4];
                text[i * 3 + 1] = "0123456789ABCDEF"[d[8 - i] & 15];
                text[i * 3 + 2] = ':';
            }
            if (fd >= 0) {
                write(fd, text, sizeof text - 1);
                close(fd);
            }
        }
    } else if ((event == EV_DONE || event == EV_STATUS) && n >= 9) {
        if (!usable) {
            status("none");
        }
        printf("bluetooth: command %x: error %d\n", d[0] | d[1] << 8, d[2]);
    } else {
        bridge_event(event, d, n - 6);
    }
}

static int mgmt_open(void)
{
    static u8 name[249 + 11] = "PhantomOS";
    u16 a[3] = { AF_BLUETOOTH, NO_INDEX, MGMT_CHANNEL };

    mgmt = sys_socket(AF_BLUETOOTH, SOCK_RAW, BTPROTO_HCI);
    if (mgmt < 0 || sys_bind(mgmt, a, sizeof a)) {
        return 0;
    }
    mgmt_send(SET_NAME, name, sizeof name);
    mgmt_send(SET_CLASS, "\x02\x04", 2); /* phone, cellular */
    bondable(0);
    send_keys();
    mgmt_set(SET_POWERED, 1);
    mgmt_set(SET_CONNECTABLE, 1);
    return 1;
}

/* --- service discovery: one record --- */

static const u8 uuid_base[12] = { 0, 0, 0x10, 0, 0x80, 0, 0, 0x80, 0x5F, 0x9B, 0x34, 0xFB };
#define NGL_UUID 0x7D, 0x4E, 0x47, 0xA1, 0x5C, 0x2B, 0x4C, 0x1E, 0x9A, 0x6F, 0x0E, 0x4E, 0x4C, 0x00, 0x00, 0x01
static const u8 ngl_uuid[16] = { NGL_UUID };

#define HANDLE 0x00, 0x01, 0x00, 0x00
static const struct
{
    u16 id;
    u8 n, value[24];
} record[] = {
    { 0x0000, 5, { 0x0A, HANDLE } },
    { 0x0001, 22, { 0x35, 20, 0x1C, NGL_UUID, 0x19, 0x11, 0x01 } },
    { 0x0004, 14, { 0x35, 12, 0x35, 3, 0x19, 0x01, 0x00, 0x35, 5, 0x19, 0x00, 0x03, 0x08, CHANNEL } },
    { 0x0005, 5, { 0x35, 3, 0x19, 0x10, 0x02 } },
    { 0x0006, 11, { 0x35, 9, 0x09, 0x65, 0x6E, 0x09, 0x00, 0x6A, 0x09, 0x01, 0x00 } }, /* English, UTF-8 */
    { 0x0100, 12, { 0x25, 10, 'n', 'g', 'a', 'g', 'e', '-', 'l', 'i', 'n', 'k' } },
};

/* The data element at *p: its type, and where its contents are. 0 at the end. */
static int element(const u8 **p, const u8 *end, const u8 **data, int *n)
{
    int type, size, more;

    if (*p >= end) {
        return 0;
    }
    type = **p >> 3;
    size = *(*p)++ & 7;
    more = size < 5 ? 0 : 1 << (size - 5);
    if (end - *p < more) {
        return 0;
    }
    *n = more ? 0 : type ? 1 << size
                         : 0;
    while (more--) {
        *n = *n << 8 | *(*p)++;
    }
    if (*n < 0 || *n > end - *p) {
        return 0;
    }
    *data = *p;
    *p += *n;
    return type;
}

static int uuid_known(const u8 *u, int n)
{
    static const u16 known[] = { 0x1101, 0x0100, 0x0003, 0x1002 };
    u8 full[16] = { 0 };
    unsigned int i;

    if (n != 2 && n != 4 && n != 16) { /* anybody in reach can ask, with any length */
        return 0;
    }
    if (n == 16) {
        memcpy(full, u, 16);
    } else {
        memcpy(full + 4 - n, u, (size_t)n);
        memcpy(full + 4, uuid_base, 12);
    }
    if (!memcmp(full, ngl_uuid, 16)) {
        return 1;
    }
    for (i = 0; i < sizeof known / sizeof known[0]; i++) {
        if (!full[0] && !full[1] && full[2] == known[i] >> 8 && full[3] == (known[i] & 255) && !memcmp(full + 4, uuid_base, 12)) {
            return 1;
        }
    }
    return 0;
}

/* The attributes asked for, as a sequence. -1 for a request that is not one. */
static int attributes(const u8 *list, int list_n, u8 *out)
{
    unsigned int i;
    int n = 2;

    for (i = 0; i < sizeof record / sizeof record[0]; i++) {
        const u8 *p = list, *d;
        int type, size, wanted = 0;

        while ((type = element(&p, list + list_n, &d, &size)) != 0) {
            u32 from, to;

            if (type != 1 || (size != 2 && size != 4)) {
                return -1;
            }
            from = (u32)(d[0] << 8 | d[1]);
            to = size == 4 ? (u32)(d[2] << 8 | d[3]) : from;
            wanted |= record[i].id >= from && record[i].id <= to;
        }
        if (wanted) {
            out[n++] = 0x09;
            out[n++] = (u8)(record[i].id >> 8);
            out[n++] = (u8)record[i].id;
            memcpy(out + n, record[i].value, record[i].n);
            n += record[i].n;
        }
    }
    out[0] = 0x35;
    out[1] = (u8)(n - 2);
    return n;
}

/* Answers a request; 0 when the link has ended. */
static int sdp(int fd)
{
    static u8 in[1024], out[256], body[200];
    int n = (int)read(fd, in, sizeof in), size, type, ok = 1, found = 1, whole = 0, from, part, max, list_n = 0;
    const u8 *p = in + 5, *end, *d, *q, *u, *list = NULL;

    if (n <= 0) {
        return 0;
    }
    end = in + n;
    ok = n >= 5 && (in[3] << 8 | in[4]) == n - 5;
    if (ok && (in[0] == 2 || in[0] == 6)) { /* a search: all of the UUIDs have to fit */
        ok = element(&p, end, &d, &size) == 6;
        for (q = d; ok && (type = element(&q, d + size, &u, &part)) != 0;) {
            ok = type == 3;
            found &= ok && uuid_known(u, part);
        }
    } else if (ok && in[0] == 4) {
        ok = end - p >= 4;
        found = ok && !memcmp(p, (const u8[]){ HANDLE }, 4);
        p += 4;
    }
    ok = ok && end - p >= 2;
    max = ok ? p[0] << 8 | p[1] : 0;
    p += 2;
    if (ok && (in[0] == 4 || in[0] == 6)) {
        ok = element(&p, end, &list, &list_n) == 6;
    }
    ok = ok && end - p >= 1 && end - p >= 1 + p[0] && p[0] <= 1;
    from = ok && p[0] ? p[1] : 0;
    out[0] = (u8)(in[0] + 1);
    out[1] = in[1];
    out[2] = in[2];
    if (ok && in[0] == 2) {
        static const u8 one[] = { 0, 1, 0, 1, HANDLE, 0 };

        memset(out + 5, 0, 5);
        size = found ? 9 : 5;
        if (found) {
            memcpy(out + 5, one, 9);
        }
    } else if (ok && (in[0] == 4 || in[0] == 6)) {
        if (in[0] == 6) { /* a sequence of records */
            whole = found ? attributes(list, list_n, body + 2) : 0;
            body[0] = 0x35;
            body[1] = (u8)whole;
            whole = whole < 0 ? -1 : whole + 2;
        } else {
            whole = found ? attributes(list, list_n, body) : -1;
        }
        ok = whole >= 0 && from <= whole && max >= 7;
        if (ok) {
            part = whole - from < max ? whole - from : max;
            out[5] = 0;
            out[6] = (u8)part;
            memcpy(out + 7, body + from, (size_t)part);
            size = 7 + part - 5;
            out[5 + size++] = from + part < whole;
            if (from + part < whole) {
                out[5 + size++] = (u8)(from + part);
            }
        }
    } else {
        ok = 0;
    }
    if (!ok) { /* invalid request syntax */
        out[0] = 1;
        out[5] = 0;
        out[6] = 3;
        size = 2;
    }
    out[3] = 0;
    out[4] = (u8)size;
    write(fd, out, (size_t)size + 5);
    return 1;
}

/* --- the agent --- */

enum
{
    ERR_NOT_FOUND = -1,
    ERR_GENERAL = -2,
    ERR_NOT_SUPPORTED = -5,
    ERR_ARGUMENT = -6,
    ERR_DENIED = -21,
    ERR_DISK_FULL = -26,
    ERR_CORRUPT = -20
};

static int host = -1; /* the computer */
static int got;       /* of frame */
static int child;
static int put_fd = -1;
static char put_path[256], put_tmp[256];
static u32 put_size, put_crc, put_n, put_sum;
static int put_card;

static u32 get32(const u8 *p) { return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }

static void set32(u8 *p, u32 v)
{
    p[0] = (u8)v;
    p[1] = (u8)(v >> 8);
    p[2] = (u8)(v >> 16);
    p[3] = (u8)(v >> 24);
}

static u32 crc32(u32 c, const u8 *p, int n)
{
    static u32 table[256];
    int i, k;

    if (!table[1]) {
        for (i = 0; i < 256; i++) {
            u32 v = (u32)i;

            for (k = 0; k < 8; k++) {
                v = v & 1 ? v >> 1 ^ 0xEDB88320u : v >> 1;
            }
            table[i] = v;
        }
    }
    c = ~c;
    while (n--) {
        c = table[(c ^ *p++) & 255] ^ c >> 8;
    }
    return ~c;
}

static int send_all(const u8 *b, int n)
{
    while (n > 0) {
        int k = (int)write(host, b, (size_t)n);

        if (k <= 0) {
            return 0;
        }
        b += k;
        n -= k;
    }
    return 1;
}

/* What is in reply + 10 goes out, for the request in frame. */
static int answer(int error, int n)
{
    memcpy(reply, frame, 6);
    reply[3] |= 0x80;
    n = error ? 4 : n + 4;
    set32(reply + 6, (u32)n);
    set32(reply + 10, (u32)error);
    return send_all(reply, n + 10);
}

static int from_errno(void)
{
    return errno == ENOENT || errno == ENOTDIR ? ERR_NOT_FOUND : errno == ENOSPC                 ? ERR_DISK_FULL
                                                             : errno == EACCES || errno == EROFS ? ERR_DENIED
                                                                                                 : ERR_GENERAL;
}

/* A string of the request at *at. 0 if it is not all there or too long. */
static int string(int *at, int n, char *out, int max)
{
    const u8 *p = frame + 10 + *at;
    int k, i;

    if (n - *at < 2) {
        return 0;
    }
    k = p[0] | p[1] << 8;
    if (k >= max || n - *at < 2 + k * 2) {
        return 0;
    }
    for (i = 0; i < k; i++) {
        out[i] = (char)(p[3 + i * 2] ? '?' : p[2 + i * 2]);
    }
    out[k] = 0;
    *at += 2 + k * 2;
    return 1;
}

static int put_string(u8 *p, const char *s)
{
    int k = (int)strlen(s), i;

    p[0] = (u8)k;
    p[1] = (u8)(k >> 8);
    for (i = 0; i < k; i++) {
        p[2 + i * 2] = (u8)s[i];
        p[3 + i * 2] = 0;
    }
    return 2 + k * 2;
}

/* E:\a\b is /card/a/b, C:\a\b is /a/b. 1 for the card, 0, or -1. */
static int path(int *at, int n, char *out, int max)
{
    char s[240], *p;
    int card;

    if (!string(at, n, s, sizeof s) || !s[0] || s[1] != ':') {
        return -1;
    }
    card = (s[0] | 32) == 'e';
    if ((!card && (s[0] | 32) != 'c') || (card && !store_open())) {
        return -1;
    }
    for (p = s; *p; p++) {
        *p = *p == '\\' ? '/' : *p;
    }
    if (p > s + 3 && p[-1] == '/') {
        p[-1] = 0;
    }
    snprintf(out, (size_t)max, "%s%s", card ? "/card" : "", s[2] ? s + 2 : "/");
    return card;
}

static void put_stop(void)
{
    if (put_fd >= 0) {
        close(put_fd);
        put_fd = -1;
        unlink(put_tmp);
        if (put_card) {
            store_writable(0);
        }
    }
}

/* All folders above the file. */
static void folders(char *p)
{
    char *s = p;

    while ((s = strchr(s + 1, '/')) != NULL) {
        *s = 0;
        mkdir(p, 0755);
        *s = '/';
    }
}

/* The size of a file that says 0, as those in /proc and /dev do. */
static u32 file_size(int fd, const struct stat *st)
{
    static u8 b[1024];
    u32 total = 0;
    int n;

    if (st->st_size) {
        return (u32)st->st_size;
    }
    while (total < 0x100000 && (n = (int)read(fd, b, sizeof b)) > 0) {
        total += (u32)n;
    }
    return total;
}

static int readable(const struct stat *st, const char *p)
{
    return S_ISREG(st->st_mode) || !strcmp(p, "/dev/fb0");
}

static int do_stat(const char *p)
{
    static u8 b[4096];
    struct stat st;
    u32 crc = 0, size = 0;
    int fd, n;

    if (stat(p, &st)) {
        return answer(from_errno(), 0);
    }
    if (readable(&st, p)) {
        fd = open(p, O_RDONLY | O_NONBLOCK);
        if (fd < 0) {
            return answer(from_errno(), 0);
        }
        while (size < 0x4000000 && (n = (int)read(fd, b, sizeof b)) > 0) {
            crc = crc32(crc, b, n);
            size += (u32)n;
        }
        close(fd);
    }
    set32(reply + 14, size);
    set32(reply + 18, crc);
    set32(reply + 22, S_ISDIR(st.st_mode) ? 0x10 : 0x20);
    return answer(0, 12);
}

static int do_list(const char *p)
{
    DIR *d = opendir(p);
    struct dirent e, *got_one;
    u32 count = 0;
    int n = 18;

    if (!d) {
        return answer(from_errno(), 0);
    }
    while (!readdir_r(d, &e, &got_one) && got_one && n < MAX_PAYLOAD - 600) {
        char f[512];
        struct stat st;

        if (!strcmp(e.d_name, ".") || !strcmp(e.d_name, "..")) {
            continue;
        }
        snprintf(f, sizeof f, "%s/%s", p, e.d_name);
        if (stat(f, &st)) {
            continue;
        }
        reply[n] = S_ISDIR(st.st_mode) != 0;
        set32(reply + n + 1, (u32)st.st_size);
        n += 5;
        n += put_string(reply + n, e.d_name);
        count++;
    }
    closedir(d);
    set32(reply + 14, count);
    return answer(0, n - 14);
}

static int do_get(const char *p, u32 from, u32 want)
{
    struct stat st;
    u32 size, n = 0;
    int fd, k;

    if (stat(p, &st)) {
        return answer(from_errno(), 0);
    }
    fd = readable(&st, p) ? open(p, O_RDONLY | O_NONBLOCK) : -1; /* some in /proc wait for more */
    if (fd < 0) {
        return answer(ERR_DENIED, 0);
    }
    size = file_size(fd, &st);
    lseek(fd, (off_t)from, SEEK_SET);
    want = want < MAX_PAYLOAD - 8 ? want : MAX_PAYLOAD - 8;
    while (n < want && (k = (int)read(fd, reply + 18 + n, want - n)) > 0) {
        n += (u32)k;
    }
    close(fd);
    set32(reply + 14, size);
    return answer(0, (int)n + 4);
}

static int do_put_begin(int card, u32 size, u32 crc)
{
    char *slash;

    if (card && store_writable(1)) {
        return answer(ERR_DENIED, 0);
    }
    folders(put_path);
    snprintf(put_tmp, sizeof put_tmp, "%s", put_path);
    slash = strrchr(put_tmp, '/');
    if (!slash || slash + sizeof UPLOAD > put_tmp + sizeof put_tmp) {
        return answer(ERR_ARGUMENT, 0);
    }
    strcpy(slash + 1, UPLOAD);
    put_fd = open(put_tmp, O_WRONLY | O_CREAT | O_TRUNC, 0755);
    put_card = card;
    put_size = size;
    put_crc = crc;
    put_n = put_sum = 0;
    if (put_fd < 0) {
        int error = from_errno();

        if (card) {
            store_writable(0);
        }
        return answer(error, 0);
    }
    return answer(0, 0);
}

static int do_put_data(int n)
{
    if (put_fd < 0) {
        return answer(ERR_ARGUMENT, 0);
    }
    if (write(put_fd, frame + 10, (size_t)n) != n) {
        put_stop();
        return answer(ERR_DISK_FULL, 0);
    }
    put_n += (u32)n;
    put_sum = crc32(put_sum, frame + 10, n);
    return answer(0, 0);
}

/* The size and the checksum can come here, too, from who did not know them before */
static int do_put_end(int n)
{
    int error = 0, system;

    if (put_fd < 0) {
        return answer(ERR_ARGUMENT, 0);
    }
    if (n >= 8) {
        put_size = get32(frame + 10);
        put_crc = get32(frame + 14);
    }
    if (put_n != put_size || put_sum != put_crc) {
        put_stop();
        return answer(ERR_CORRUPT, 0);
    }
    if (fsync(put_fd)) {
        put_stop();
        return answer(ERR_DISK_FULL, 0);
    }
    close(put_fd);
    put_fd = -1;
    system = put_card && !strcmp(put_path, SYSTEM_NAME);
    if (system) { /* the one before stays, as phantomos.py keeps it */
        syscall(__NR_rename, put_path, SYSTEM_OLD);
    }
    if (syscall(__NR_rename, put_tmp, put_path)) {
        error = from_errno();
        unlink(put_tmp);
        if (system) {
            syscall(__NR_rename, SYSTEM_OLD, put_path);
        }
    }
    if (put_card) {
        store_writable(0);
    }
    return answer(error, 0);
}

static int do_remove(const char *p, int card)
{
    struct stat st;
    int error = 0;

    if (stat(p, &st)) {
        return answer(from_errno(), 0);
    }
    if (card && store_writable(1)) {
        return answer(ERR_DENIED, 0);
    }
    if (S_ISDIR(st.st_mode) ? rmdir(p) : unlink(p)) {
        error = from_errno();
    }
    if (card) {
        store_writable(0);
    }
    return answer(error, 0);
}

/* Takes the place of a file with the new name, not of a folder with something in it */
static int do_rename(const char *p, const char *to, int card)
{
    int error = 0;

    if (card && store_writable(1)) {
        return answer(ERR_DENIED, 0);
    }
    if (syscall(__NR_rename, p, to)) {
        error = from_errno();
    }
    if (card) {
        store_writable(0);
    }
    return answer(error, 0);
}

static int do_mkdir(char *p, int card)
{
    int error = 0;

    if (card && store_writable(1)) {
        return answer(ERR_DENIED, 0);
    }
    folders(p);
    if (mkdir(p, 0755) && errno != EEXIST) {
        error = from_errno();
    }
    if (card) {
        store_writable(0);
    }
    return answer(error, 0);
}

static int do_start(const char *p, char *args)
{
    char *argv[16] = { (char *)p }, *envp[1] = { NULL };
    const char *name = strrchr(p, '/');
    int n = 1, fd;

    name = name ? name + 1 : p;
    if (!strcmp(name, "reboot") || !strcmp(name, "off")) {
        set32(reply + 14, 1);
        answer(0, 4);
        sleep(1); /* the answer goes out first */
        reboot(name[0] == 'r' ? LINUX_REBOOT_CMD_RESTART : LINUX_REBOOT_CMD_POWER_OFF);
        return 0;
    }
    if (access(p, X_OK)) {
        return answer(from_errno(), 0);
    }
    while (*args && n < 15) {
        while (*args == ' ') {
            *args++ = 0;
        }
        if (*args) {
            argv[n++] = args;
        }
        while (*args && *args != ' ') {
            args++;
        }
    }
    argv[n] = NULL;
    child = fork();
    if (!child) {
        for (fd = 3; fd < 32; fd++) {
            close(fd);
        }
        fd = open(OUTPUT, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        dup2(fd, 1);
        dup2(fd, 2);
        execve(p, argv, envp);
        exit(127);
    }
    set32(reply + 14, (u32)child);
    return child < 0 ? answer(ERR_GENERAL, 0) : answer(0, 4);
}

/* A program has ended: an event, with no request before it. */
static void child_look(void)
{
    int s, n, pid;

    while ((pid = waitpid(-1, &s, WNOHANG)) > 0 && pid != child) { /* one that was started before that */
    }
    if (pid <= 0) {
        return;
    }
    if (host >= 0) {
        memcpy(reply, "NL\2\x81\0\0", 6);
        set32(reply + 10, (u32)child);
        reply[14] = WIFEXITED(s) ? 0 : 2;
        set32(reply + 15, (u32)(WIFEXITED(s) ? WEXITSTATUS(s) : WTERMSIG(s)));
        n = 9 + put_string(reply + 19, WIFEXITED(s) ? "" : "signal");
        set32(reply + 6, (u32)n);
        send_all(reply, n + 10);
    }
    child = 0;
}

static int do_hello(void)
{
    static const char letters[] = "CE";
    u8 *p = reply + 14;
    int i, drives = store_open() ? 2 : 1;

    *p++ = 1; /* protocol */
    *p++ = 0;
    *p++ = 3; /* does what the agent of this version does */
    *p++ = 0;
    *p++ = (u8)drives;
    for (i = 0; i < drives; i++) {
        u32 s[32] = { 0 }; /* struct statfs64: type, block size, then blocks, free, available with 64 bits */

        my_syscall3(__NR_statfs64, i ? "/card" : "/", 88, s);
        *p++ = (u8)letters[i];
        set32(p, s[6] * (s[1] / 512) / 2);
        set32(p + 4, s[2] * (s[1] / 512) / 2);
        p += 8;
    }
    p += put_string(p, "C:\\bin\\link");
    p += put_string(p, "ngage-link");
    return answer(0, (int)(p - reply) - 14);
}

/* The request in frame, with n bytes of payload; 0 when the link has ended. */
static int request(int n)
{
    char p[256], to[256], args[240] = "";
    const u8 *b = frame + 10;
    int at = 0, card, what = frame[2] << 8 | frame[3];

    if (what == 0x0001) {
        return do_hello();
    } else if (what == 0x0002) {
        return answer(0, 0);
    } else if (what == 0x0003) {
        answer(0, 0);
        return 0;
    } else if (what == 0x0103) {
        return do_put_data(n);
    } else if (what == 0x0104) {
        return do_put_end(n);
    } else if (what == 0x0202) {
        return answer(child > 0 && !kill(child, SIGKILL) ? 0 : ERR_NOT_FOUND, 0);
    }
    if (what != 0x0201 && (frame[2] != 1 || !frame[3] || frame[3] > 9)) {
        return answer(ERR_NOT_SUPPORTED, 0);
    }
    card = path(&at, n, p, sizeof p);
    if (card < 0) {
        return answer(ERR_NOT_FOUND, 0);
    }
    switch (what) {
    case 0x0101:
        return do_stat(p);
    case 0x0102:
        put_stop();
        strcpy(put_path, p);
        return n - at < 8 ? answer(ERR_ARGUMENT, 0) : do_put_begin(card, get32(b + at), get32(b + at + 4));
    case 0x0105:
        return do_remove(p, card);
    case 0x0106:
        return do_mkdir(p, card);
    case 0x0107:
        return do_list(p);
    case 0x0108:
        return n - at < 8 ? answer(ERR_ARGUMENT, 0) : do_get(p, get32(b + at), get32(b + at + 4));
    case 0x0109: /* not in Symbian's agent */
        return path(&at, n, to, sizeof to) != card ? answer(ERR_ARGUMENT, 0) : do_rename(p, to, card);
    default:
        string(&at, n, args, sizeof args);
        return do_start(p, args);
    }
}

/* Reads what has come; 0 when the link has ended. */
static int host_read(void)
{
    int want = got < 10 ? 10 : 10 + (int)get32(frame + 6);
    int n = (int)read(host, frame + got, (size_t)(want - got));

    if (n <= 0) {
        return 0;
    }
    got += n;
    if (got == 10 && (frame[0] != 'N' || frame[1] != 'L' || get32(frame + 6) > MAX_PAYLOAD)) {
        return 0;
    }
    if (got < 10 || got < 10 + (int)get32(frame + 6)) {
        return 1;
    }
    got = 0;
    return request((int)get32(frame + 6));
}

static void host_end(void)
{
    close(host);
    host = -1;
    got = 0;
    put_stop();
    status("ready");
}

/* A computer connects. It is let in only if it was paired with a PIN from this screen:
 * a bridge's is no secret. Keys of before that was noted have 0 there and stay good. 0 if
 * it is not, and nothing changes for the one that is there. */
static int host_welcome(int fd)
{
    u8 from[10]; /* struct sockaddr_rc: family, address, channel */
    int size = sizeof from, i;
    struct pollfd p = { mgmt, POLLIN, 0 };

    while (poll(&p, 1, 0) > 0 && p.revents & POLLIN) { /* its key may have come just now */
        mgmt_event();
    }
    if (my_syscall3(__NR_getpeername, fd, from, &size)) {
        return 0;
    }
    for (i = 0; i < key_n && memcmp(keys[i].address, from + 2, 6); i++) {
    }
    return i < key_n && (!keys[i].pin || keys[i].pin >= LINK_PIN);
}

int main(void)
{
    static const u8 l2cap[14] = { AF_BLUETOOTH, 0, 1 }; /* PSM 1, any address */
    static const u8 rfcomm[10] = { AF_BLUETOOTH, 0, 0, 0, 0, 0, 0, 0, CHANNEL };
    int sdp_wait, rf_wait, sdp_fd = -1, tries, fd;

    /* The card takes some seconds to be found; the keys are on it. */
    for (tries = 0; tries < 20 && !store_open(); tries++) {
        sleep(1);
    }
    if (store_mounted) {
        keys_load();
    }
    if (!mgmt_open()) {
        status("none");
        return 0;
    }
    sdp_wait = listener(SOCK_SEQPACKET, BTPROTO_L2CAP, l2cap, sizeof l2cap, BT_LOW);
    rf_wait = listener(SOCK_STREAM, BTPROTO_RFCOMM, rfcomm, sizeof rfcomm, BT_MEDIUM);
    if (sdp_wait < 0 || rf_wait < 0) {
        printf("link: no sockets, error %d\n", errno);
        return 1;
    }
    for (;;) {
        struct pollfd p[6] = {
            { mgmt, POLLIN, 0 }, { sdp_wait, POLLIN, 0 }, { rf_wait, POLLIN, 0 }, { sdp_fd, POLLIN, 0 }, { host, POLLIN, 0 }, { bridge.ask, (short)(bridge.sent ? POLLIN : POLLOUT), 0 }
        };

        poll(p, 6, 1000);
        if (p[0].revents) {
            mgmt_event();
        }
        if (p[3].revents && !sdp(sdp_fd)) {
            close(sdp_fd);
            sdp_fd = -1;
        }
        if (p[1].revents) {
            if (sdp_fd >= 0) {
                close(sdp_fd);
            }
            sdp_fd = sys_accept(sdp_wait, O_NONBLOCK);
        }
        if (p[4].revents && !host_read()) {
            host_end();
        }
        if (p[2].revents) {
            fd = sys_accept(rf_wait, 0);
            if (fd >= 0 && !host_welcome(fd)) {
                close(fd);
            } else if (fd >= 0) {
                if (host >= 0) {
                    host_end();
                }
                host = fd;
                status("connected");
            }
        }
        if (!keys_loaded && store_open()) { /* the check of a large card takes a while */
            keys_load();
            send_keys();
        }
        if (p[5].revents) {
            bridge_ready(p[5].revents);
        }
        if (usable && off_since && ng_ms() - off_since >= OFF_MS) {
            off_since = ng_ms() | 1;
            mgmt_set(SET_POWERED, 1);
        }
        if (usable) {
            bridge_look();
        }
        child_look();
        if (usable && !access(LINK_PAIR, F_OK)) {
            unlink(LINK_PAIR);
            pair_end = ng_ms() + PAIR_MS;
            pair_end += !pair_end;
            discoverable(1);
            status("pairing");
        }
        if (pair_end && (int)(ng_ms() - pair_end) >= 0) {
            pair_end = 0;
            discoverable(0);
            status(host >= 0 ? "connected" : "ready");
        }
    }
}

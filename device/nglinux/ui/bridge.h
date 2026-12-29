/* PhantomLink's bridge (https://github.com/ngagesdk/PhantomLink): the device that takes
 * a game's Bluetooth connection to the server. link.c's part: it looks for devices, and
 * asks the chosen one for the channel of its serial port. The user interface asks by
 * files, see link.h. The games layer makes the connection itself (symbian/socket.h). */
#define BRIDGE_PIN "1234" /* what the bridges have from the start */
#define FOUND_MAX  12
#define ASK_MS     25000

enum
{
    START_DISCOVERY = 0x23,
    CONFIRM_NAME = 0x25,
    EV_FOUND = 0x12,
    EV_DISCOVERING = 0x13
};

static struct
{
    char list[FOUND_MAX * 48]; /* a line each: address, blank, name */
    int n;
    int ask;             /* the connection to the chosen one */
    unsigned int end;    /* when to give up; 0: nothing is asked */
    u8 address[6], sent; /* as it is sent, lowest byte first */
    char text[48];       /* its line */
} bridge = { .ask = -1 };

static void put_file(const char *path, const char *s)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);

    if (fd >= 0) {
        write(fd, s, strlen(s));
        close(fd);
    }
}

/* A device in reach: address (6), its type, signal, flags (4), length (2), its data,
 * with the name in it as type 8 or 9. It may come again, then with a name. */
static void bridge_found(const u8 *d, int n)
{
    char line[48], *p, *old;
    int i, len = n >= 14 ? d[12] | d[13] << 8 : 0, at;

    if (n < 14 || len > n - 14 || d[6]) {
        return;
    }
    if (d[8] & 1) { /* its name is not known: Linux asks the device after the search */
        u8 ask[8] = { 0 };

        memcpy(ask, d, 7);
        mgmt_send(CONFIRM_NAME, ask, 8);
    }
    for (i = 0; i < 6; i++) {
        put_hex(line + i * 2, &d[5 - i], 1);
    }
    strlcpy(line + 12, " ", sizeof line - 12);
    for (at = 14; at + 1 < 14 + len && d[at] && at + 1 + d[at] <= 14 + len; at += d[at] + 1) {
        if (d[at + 1] == 8 || d[at + 1] == 9) {
            p = line + 13;
            for (i = 0; i < d[at] - 1 && i < 30; i++) {
                *p++ = d[at + 2 + i] < ' ' ? ' ' : (char)d[at + 2 + i];
            }
            *p = 0;
        }
    }
    strlcat(line, "\n", sizeof line);
    line[12] = 0;
    old = strstr(bridge.list, line);
    line[12] = ' ';
    if (old) {
        if (old[13] != '\n' || line[13] == '\n') {
            return;
        }
        p = strchr(old, '\n') + 1;
        memmove(old, p, strlen(p) + 1);
        bridge.n--;
    }
    if (bridge.n < FOUND_MAX) {
        strlcat(bridge.list, line, sizeof bridge.list);
        bridge.n++;
        put_file(LINK_FOUND, bridge.list);
    }
}

static void bridge_event(int event, const u8 *d, int n)
{
    if (event == EV_FOUND) {
        bridge_found(d, n);
    } else if (event == EV_DISCOVERING && n >= 2 && !d[1]) {
        put_file(LINK_STATE, "found");
    }
}

static void bridge_end(const char *state)
{
    if (bridge.ask >= 0) {
        close(bridge.ask);
    }
    bridge.ask = -1;
    bridge.end = 0;
    bondable(pair_end != 0);
    put_file(LINK_STATE, state);
}

/* Is this the saved bridge? The address as it is sent. */
static int bridge_is(const u8 *address)
{
    char b[13], a[12];
    int fd = open(BRIDGE_FILE, O_RDONLY), n = fd < 0 ? 0 : (int)read(fd, b, 12), i;

    if (fd >= 0) {
        close(fd);
    }
    for (i = 0; i < 6; i++) {
        put_hex(a + i * 2, &address[5 - i], 1);
    }
    return n == 12 && !memcmp(a, b, 12);
}

/* Is this device paired by the bridges' PIN only? */
static int bridge_pairing(const u8 *address)
{
    int i;

    for (i = 0; i < key_n; i++) {
        if (!memcmp(keys[i].address, address, 6)) {
            return keys[i].pin == sizeof BRIDGE_PIN - 1 && bridge_is(address);
        }
    }
    return bridge_is(address); /* it was paired just now, or not at all */
}

/* Is it the bridge that wants a PIN, because this side connects to it? Its PIN is no
 * secret, so nobody gets it who connects by himself, and link.c lets nobody in who is paired by it. */
static int bridge_wants_pin(const u8 *address)
{
    return (bridge.end && !memcmp(address, bridge.address, 6)) || (!access(LINK_GAME, F_OK) && bridge_is(address));
}

/* Another choice, or a search. Called about once a second. */
static void bridge_look(void)
{
    struct
    {
        u16 family, psm;
        u8 address[6];
        u16 cid;
        u8 type, unused;
    } to = { AF_BLUETOOTH, 1, { 0 }, 0, 0, 0 };
    u8 a[6];
    int i, n;

    if (!access(LINK_FIND, F_OK)) {
        unlink(LINK_FIND);
        bridge.list[0] = 0;
        bridge.n = 0;
        put_file(LINK_FOUND, "");
        put_file(LINK_STATE, "search");
        mgmt_set(START_DISCOVERY, 1); /* those with classic Bluetooth */
    }
    if (!access(LINK_CHOICE, F_OK)) {
        int fd = open(LINK_CHOICE, O_RDONLY);
        n = fd < 0 ? 0 : (int)read(fd, bridge.text, sizeof bridge.text - 1);
        if (fd >= 0) {
            close(fd);
        }
        unlink(LINK_CHOICE);
        bridge.text[n > 0 ? n : 0] = 0;
        if (n < 13 || !hex(bridge.text, a, 6)) {
            return;
        }
        for (i = 0; i < 6; i++) {
            to.address[i] = bridge.address[i] = a[5 - i];
        }
        if (bridge.ask >= 0) {
            close(bridge.ask);
        }
        mgmt_set(START_DISCOVERY + 1, 1); /* no search beside a connection */
        bondable(1);
        put_file(LINK_STATE, "ask");
        bridge.sent = 0;
        bridge.end = ng_ms() + ASK_MS;
        bridge.end += !bridge.end;
        bridge.ask = sys_socket(AF_BLUETOOTH, SOCK_SEQPACKET | O_NONBLOCK, BTPROTO_L2CAP);
        n = bridge.ask < 0 ? -1 : (int)my_syscall3(__NR_connect, bridge.ask, &to, sizeof to);
        if (n < 0 && n != -EINPROGRESS) {
            bridge_end("lost");
        }
    }
    if (bridge.end && (int)(ng_ms() - bridge.end) >= 0) {
        bridge_end("lost");
    }
}

/* The channel in an answer: what follows the UUID of RFCOMM. 0 if there is none. */
static int bridge_channel(const u8 *b, int n)
{
    int i;

    for (i = 0; i + 5 <= n; i++) {
        if (b[i] == 0x19 && !b[i + 1] && b[i + 2] == 3 && b[i + 3] == 8 && b[i + 4] >= 1 && b[i + 4] <= 30) {
            return b[i + 4];
        }
    }
    return 0;
}

static void bridge_save(int channel)
{
    char line[64];
    int fd, ok = 0;

    if (store_mounted && !store_writable(1)) {
        mkdir("/card/nglinux", 0755);
        mkdir("/card/nglinux/link", 0755);
        fd = open(BRIDGE_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            /* nolibc's printf has no leading zeros and no lengths */
            memcpy(line, bridge.text, 13);
            snprintf(line + 13, sizeof line - 13, "%d%d%s", channel / 10, channel % 10, bridge.text + 12);
            ok = write(fd, line, strlen(line)) == (ssize_t)strlen(line);
            close(fd);
        }
        store_writable(0);
    }
    bridge_end(ok ? "ok" : "card");
}

/* The chosen device answers, or is not there */
static void bridge_ready(int events)
{
    /* Search with attributes: the serial port (1101), 512 bytes at most, attribute 4 */
    static const u8 ask[] = { 6, 0, 1, 0, 13, 0x35, 3, 0x19, 0x11, 0x01, 2, 0, 0x35, 3, 0x09, 0, 4, 0 };
    static u8 in[1024];
    int n;

    if (!bridge.sent && events & POLLOUT) {
        if (write(bridge.ask, ask, sizeof ask) != sizeof ask) {
            bridge_end("lost");
        }
        bridge.sent = 1;
        return;
    }
    n = (int)read(bridge.ask, in, sizeof in);
    if (n < 0 && errno == EAGAIN) {
        return;
    }
    if (n <= 0) {
        bridge_end("lost");
    } else {
        n = bridge_channel(in, n);
        if (n) {
            bridge_save(n);
        } else {
            bridge_end("none"); /* no serial port: not a bridge */
        }
    }
}

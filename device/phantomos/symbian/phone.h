/* Symbian's telephone server for programs of the N-Gage, as far as games ask it:
 * whether there is a call. Nokia's own (ETel.dll with phonetsy.tsy) needs its
 * drivers, here the telephone belongs to Linux. */
#define PHONE_NAME "Calypso" /* these names are the ones in phonetsy.tsy */
#define LINE_NAME  "VoiceLine1"

enum
{
    TELEPHONE = 1, /* what a subsession is */
    LINE = 2,
    CALL_IDLE = 1, /* RCall::TStatus */
};

/* A structure with a name of up to 128 characters: numbers, name, more numbers */
static void phone_info(u32 *to, u32 *info, int numbers, const char *name)
{
    u32 *d = info + numbers;
    u16 *text = (u16 *)(d + 2);
    int i;

    for (i = 0; name[i]; i++) {
        text[i] = (u8)name[i];
    }
    d[0] = 3u << 28 | (u32)i; /* a TBuf */
    d[1] = 128;
    answer(to, info, 0x114);
}

/* Requests to be told of a call or a change: there is none, so they wait until the
 * program does not want to know any more. */
#define NOT_YET 1 /* phone_server() has kept the request */
static struct
{
    struct object *thread;
    u32 number, *status;
} phone_waits[8];

static int phone_wait(u32 number, u32 *status)
{
    int i;
    for (i = 0; i < 8; i++) {
        if (!phone_waits[i].status) {
            phone_waits[i].thread = current;
            phone_waits[i].number = number;
            phone_waits[i].status = status;
            return NOT_YET;
        }
    }
    return E_NO_MEMORY;
}

/* The thread has ended, and its memory goes */
static void phone_forget(const struct object *t)
{
    int i;
    for (i = 0; i < 8; i++) {
        if (phone_waits[i].thread == t) {
            phone_waits[i].status = 0;
        }
    }
}

/* For 0 all of this thread's */
static void phone_wait_ends(u32 number)
{
    int i;
    for (i = 0; i < 8; i++) {
        u32 *status = phone_waits[i].status;
        if (status && phone_waits[i].thread == current && (!number || phone_waits[i].number == number)) {
            phone_waits[i].status = 0;
            done(current, status, (u32)E_CANCEL);
        }
    }
}

/* RBasicGsmPhone::GetGsmPhoneId: maker, model, revision and serial number, each in a
 * TBuf<50>. The library for N-Gage Arena asks for it when a game starts, and Call
 * of Duty ends without an answer. */
static void phone_identity(u32 *to)
{
    static const char *const names[] = { "Nokia", "N-Gage", "" };
    char serial[16] = "000000000000000"; /* if the kernel has no telephone */
    u32 id[4 * 27] = { 0 };
    int fd = open("/sys/module/uem/parameters/imei", O_RDONLY), i, k;

    if (fd >= 0) {
        char b[16];

        if (read(fd, b, sizeof b) >= 15 && b[0] >= '0' && b[0] <= '9') {
            memcpy(serial, b, 15);
        }
        close(fd);
    }
    for (i = 0; i < 4; i++) {
        const char *text = i < 3 ? names[i] : serial;
        u32 *d = id + i * 27;

        for (k = 0; text[k]; k++) {
            ((u16 *)(d + 2))[k] = (u8)text[k];
        }
        d[0] = 3u << 28 | (u32)k;
        d[1] = 50;
    }
    answer(to, id, sizeof id);
}

static int phone_server(u32 number, u32 *a, u32 *status)
{
    u32 info[0x218 / 4] = { 0 }, v = 0;

    switch (number) {
    case 0x04: /* a phone or a line is closed */
        phone_wait_ends(0);
        return 0;
    case 0x11: /* a modem, */
    case 0x14: /* what the phone can do, */
    case 0x1b: /* a call, */
    case 0x1d: /* the line's hook, */
    case 0x1f: /* its status, */
    case 0x21: /* a call of one's own, */
    case 0x23: /* what the line can do */
        return phone_wait(number, status);
    case 0x12:
    case 0x15:
    case 0x1c:
    case 0x1e:
    case 0x20:
    case 0x22:
    case 0x24:
        phone_wait_ends(number - 1);
        return 0;
    case 0xffffffffu: /* the connection itself */
    case 0x0b:        /* this program comes first */
    case 0x0e:        /* how exact errors are to be */
    case 0x0f:        /* the phone is to start */
    case 0x10:
    case 0x07: /* load Nokia's module, and the end of it */
    case 0x08:
        return 0;
    case 0x00: /* a phone, or one of its lines, by name */
    case 0x01:
        if (!is_name((u32 *)a[0], number ? "VOICELINE1" : "CALYPSO")) {
            return E_NOT_FOUND;
        }
        v = number ? LINE : TELEPHONE;
        answer((u32 *)a[3], &v, 4);
        return 0;
    case 0x16: /* what the phone can do, */
    case 0x25: /* what the line can do: speech */
        v = 4;
        answer((u32 *)a[0], &v, 4);
        return 0;
    case 0x17: /* the phone waits, and is there */
        info[0] = 1;
        answer((u32 *)a[0], info, 8);
        return 0;
    case 0x27: /* the hook: off */
    case 0x28: /* how many calls */
        answer((u32 *)a[0], &v, 4);
        return 0;
    case 0x1a: /* the line: hook, status, the names of its last calls */
        info[1] = CALL_IDLE;
        info[2] = info[0x110 / 4] = 3u << 28;
        info[3] = info[0x114 / 4] = 128;
        answer((u32 *)a[0], info, 0x218);
        return 0;
    case 0x18: /* how many lines */
    case 0x09: /* how many phones */
        v = 1;
        answer((u32 *)a[0], &v, 4);
        return 0;
    case 0x0a: /* network type, name, lines, extensions */
        if (a[1]) {
            return E_ARGUMENT;
        }
        info[0] = 2; /* GSM */
        info[0x10c / 4] = 1;
        phone_info((u32 *)a[0], info, 1, PHONE_NAME);
        return 0;
    case 0x19: /* number, status, what it can do, name */
        memcpy(&v, text_of((u32 *)a[0]), 4);
        if (v) {
            return E_ARGUMENT;
        }
        info[1] = CALL_IDLE;
        info[2] = 4; /* speech */
        phone_info((u32 *)a[0], info, 3, LINE_NAME);
        return 0;
    case 1000:
        phone_identity((u32 *)a[0]);
        return 0;
    case 2167:
    { /* RAdvGsmPhone::GetSubscriberId: the SIM card's, in a TBuf<15>. It is
       * not told: this is a number of a test network. */
        static const char subscriber[] = "001010000000000";
        int i;

        for (i = 0; subscriber[i]; i++) {
            ((u16 *)(info + 2))[i] = (u8)subscriber[i];
        }
        info[0] = 3u << 28 | 15;
        info[1] = 15;
        answer((u32 *)a[0], info, 0x28);
        return 0;
    }
    case 0x26:
        v = CALL_IDLE;
        answer((u32 *)a[0], &v, 4);
        return 0;
    }
    say("the telephone server does not know %x\n", number);
    return E_NOT_SUPPORTED;
}

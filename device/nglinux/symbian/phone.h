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

static int phone_server(u32 number, u32 *a)
{
    u32 info[0x114 / 4] = { 0 }, v = 0;

    switch (number) {
    case 0xffffffffu: /* the connection itself */
    case 0x04:        /* a phone or a line is closed */
    case 0x07:        /* load Nokia's module, and the end of it */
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
    case 0x26:
        v = CALL_IDLE;
        answer((u32 *)a[0], &v, 4);
        return 0;
    }
    say("the telephone server does not know %x\n", number);
    return E_NOT_SUPPORTED;
}

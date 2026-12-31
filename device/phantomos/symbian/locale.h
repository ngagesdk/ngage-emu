/* The language's words and formats, from the phone's own file for English. Its
 * functions only return an address or a number. For kernel.h. */

enum
{
    AM_AND_PM = 1,
    CURRENCY = 4,
    SUFFIXES,
    SHORT_DAYS,
    DAYS,
    LANGUAGE = 9,
    SETTINGS,
    SHORT_MONTHS = 12,
    MONTHS,
    SHORT_DATE = 18,
    LONG_DATE,
    TIME_FORMAT
};

static u32 locale(u32 what, u32 to)
{
    static u32 at;
    if (!at) {
        at = rom_path("system/libs/elocl.01");
    }
    return ((u32 (*)(u32)) export(at, what))(to);
}

static void put_words(u32 *d, const u16 *p)
{
    int n;
    for (n = 0; p[n]; n++) {
    }
    write16(d, p, n);
}

/* TDayName and its like: the descriptor, and which one
 * (that is first) */
static u32 locale_call(u32 swi, u32 *r)
{
    static const u8 lists[] = { DAYS, SHORT_DAYS, MONTHS, SHORT_MONTHS, SUFFIXES, AM_AND_PM };
    static const u8 formats[] = { SHORT_DATE, LONG_DATE, TIME_FORMAT };

    if (swi == 0x800060) {
        return locale(LANGUAGE, 0);
    }
    if (swi == 0x800068) {
        locale(SETTINGS, r[0]);
    } else if (swi == 0x800067) {
        put_words((u32 *)r[0], (u16 *)locale(CURRENCY, 0));
    } else if (swi >= 0x8000c5) {
        put_words((u32 *)r[0], (u16 *)locale(formats[swi - 0x8000c5], 0));
    } else {
        put_words((u32 *)r[1], ((u16 **)locale(lists[swi - 0x800061], 0))[r[0]]);
    }
    return 0;
}

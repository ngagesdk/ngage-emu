/* The dates of the Linux user interface (device/phantomos/ui/date.h). */
#include "../device/phantomos/ui/date.h"
#include "../device/phantomos/ui/zone.h"
#include "test.h"

#define CHECK(what) CHECK_EQ("date: " #what, what, 1)

static int is(unsigned int s, const char *want)
{
    char b[DATE_TEXT];
    Date d = date_of(s), back;

    date_text(&d, b);
    return !strcmp(b, want) && date_seconds(&d) == s && (d.year < DATE_FIRST || (date_read(b, &back) && date_seconds(&back) == s - s % 60u));
}

static int refused(const char *b)
{
    Date d;

    return !date_read(b, &d);
}

/* Summer time begins, or ends, at this second */
static int turns(const char *zone, unsigned int utc, int to)
{
    int z = zone_find(zone);
    char name[40];

    zone_name(name, z < 0 ? 0 : z);
    return z >= 0 && !strcmp(name, zone) && zone_summer(z, utc) == to && zone_summer(z, utc - 1) == !to;
}

void test_date(void)
{
    unsigned int s;
    int all = 1, at, n;

    CHECK(is(0, "01.01.1970 00:00"));
    CHECK(is(951782399, "28.02.2000 23:59"));
    CHECK(is(951782400, "29.02.2000 00:00"));
    CHECK(is(1798416000, "28.12.2026 00:00"));
    CHECK(is(2145916799, "31.12.2037 23:59"));
    for (s = 946684800; s < 2145916800; s += 86399) {
        Date d = date_of(s);

        all &= date_seconds(&d) == s;
    }
    CHECK(all);
    CHECK(refused("29.02.2026 00:00"));
    CHECK(refused("31.04.2026 00:00"));
    CHECK(refused("00.01.2026 00:00"));
    CHECK(refused("01.13.2026 00:00"));
    CHECK(refused("01.01.1999 00:00"));
    CHECK(refused("01.01.2026 24:00"));
    CHECK(refused("01.01.2026 00:60"));
    for (at = 0, n = 1; date_step(at, 1) != at; n++) {
        at = date_step(at, 1);
        all &= date_step(date_step(at, -1), 1) == at;
    }
    CHECK(all && n == 12 && at == 15 && date_step(0, -1) == 0);
    CHECK(turns("Berlin", 1774746000, 1));      /* 29 March 2026, 1:00 UTC */
    CHECK(turns("London", 1792890000, 0));      /* 25 October 2026, 1:00 UTC */
    CHECK(turns("New York", 1772953200, 1));    /* 8 March 2026, 7:00 UTC */
    CHECK(turns("Los Angeles", 1793523600, 0)); /* 1 November 2026, 9:00 UTC */
    CHECK(turns("Sydney", 1775318400, 0));      /* 4 April 2026, 16:00 UTC */
    CHECK(turns("Auckland", 1790431200, 1));    /* 26 September 2026, 14:00 UTC */
    CHECK(!zone_summer(zone_find("Brisbane"), 1798416000) && zone_summer(zone_find("Sydney"), 1798416000));
    CHECK(zone_find("Berl") < 0 && zone_find("") < 0 && zone_find("Berlin, Paris, Rome") < 0);
}

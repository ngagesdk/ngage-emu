/* Time zones and their summer times, for the clock that PhantomLink's server sets. No
 * screen here, so tests/test_date.c can check it on a PC. */
#ifndef ZONE_H
#define ZONE_H

#include "date.h"

typedef enum Summer
{
    SUMMER_NONE,
    SUMMER_EUROPE,
    SUMMER_AMERICA,
    SUMMER_AUSTRALIA,
    SUMMER_ZEALAND
} Summer;

/* Settings keep a zone by its name up to the first comma */
static const struct
{
    const char *name;
    short minutes; /* to add to UTC in winter */
    unsigned char summer;
} zones[] = {
    { "Honolulu", -600, SUMMER_NONE },
    { "Anchorage", -540, SUMMER_AMERICA },
    { "Los Angeles, Seattle", -480, SUMMER_AMERICA },
    { "Phoenix", -420, SUMMER_NONE },
    { "Denver", -420, SUMMER_AMERICA },
    { "Mexico City", -360, SUMMER_NONE },
    { "Chicago", -360, SUMMER_AMERICA },
    { "Bogota, Lima", -300, SUMMER_NONE },
    { "New York, Toronto", -300, SUMMER_AMERICA },
    { "Caracas, La Paz", -240, SUMMER_NONE },
    { "Halifax", -240, SUMMER_AMERICA },
    { "Sao Paulo, Buenos Aires", -180, SUMMER_NONE },
    { "Azores", -60, SUMMER_EUROPE },
    { "UTC, Reykjavik", 0, SUMMER_NONE },
    { "London, Lisbon", 0, SUMMER_EUROPE },
    { "Lagos, Algiers", 60, SUMMER_NONE },
    { "Berlin, Paris, Rome", 60, SUMMER_EUROPE },
    { "Johannesburg", 120, SUMMER_NONE },
    { "Helsinki, Kyiv, Athens", 120, SUMMER_EUROPE },
    { "Istanbul, Moscow", 180, SUMMER_NONE },
    { "Tehran", 210, SUMMER_NONE },
    { "Dubai, Baku", 240, SUMMER_NONE },
    { "Karachi, Tashkent", 300, SUMMER_NONE },
    { "Delhi, Mumbai", 330, SUMMER_NONE },
    { "Kathmandu", 345, SUMMER_NONE },
    { "Dhaka", 360, SUMMER_NONE },
    { "Bangkok, Hanoi, Jakarta", 420, SUMMER_NONE },
    { "Beijing, Singapore, Perth", 480, SUMMER_NONE },
    { "Tokyo, Seoul", 540, SUMMER_NONE },
    { "Darwin", 570, SUMMER_NONE },
    { "Adelaide", 570, SUMMER_AUSTRALIA },
    { "Brisbane", 600, SUMMER_NONE },
    { "Sydney, Melbourne", 600, SUMMER_AUSTRALIA },
    { "Auckland", 720, SUMMER_ZEALAND },
};
#define ZONES ((int)(sizeof zones / sizeof zones[0]))

/* The length of the part that settings keep */
static int zone_length(int zone)
{
    const char *s = zones[zone].name, *comma = strchr(s, ',');

    return (int)(comma ? comma - s : (int)strlen(s));
}

static void zone_name(char *to, int zone)
{
    memcpy(to, zones[zone].name, (size_t)zone_length(zone));
    to[zone_length(zone)] = 0;
}

/* -1 if there is none of this name */
static int zone_find(const char *name)
{
    int i;

    for (i = 0; i < ZONES && ((int)strlen(name) != zone_length(i) || memcmp(name, zones[i].name, strlen(name))); i++) {
    }
    return i < ZONES ? i : -1;
}

/* Midnight before the n-th Sunday of a month, 0 for the last one */
static unsigned int zone_sunday(int year, int month, int n)
{
    Date d = { year, month, 1, 0, 0, 0 };
    int first;

    first = 1 + (int)((10 - date_seconds(&d) / 86400u % 7) % 7); /* 1 January 1970 was a Thursday */
    d.day = first + 7 * (n - 1);
    if (!n) {
        d.day = first + 28 > date_days(year, month) ? first + 21 : first + 28;
    }
    return date_seconds(&d);
}

/* Is it summer time there? All rules are as of 2026. */
static int zone_summer(int zone, unsigned int utc)
{
    static const struct
    {
        unsigned char month, sunday, hour, until_month, until_sunday, until_hour;
    } rules[] = {
        { 0, 0, 0, 0, 0, 0 },
        { 3, 0, 1, 10, 0, 1 }, /* in UTC */
        { 3, 2, 2, 11, 1, 1 }, /* in the zone's winter time, as the others */
        { 10, 1, 2, 4, 1, 2 },
        { 9, 0, 2, 4, 1, 2 },
    };
    int rule = zones[zone].summer, year;
    unsigned int t = rule == SUMMER_EUROPE ? utc : utc + (unsigned int)(zones[zone].minutes * 60), from, until;

    if (rule == SUMMER_NONE) {
        return 0;
    }
    year = date_of(t).year;
    from = zone_sunday(year, rules[rule].month, rules[rule].sunday) + rules[rule].hour * 3600u;
    until = zone_sunday(year, rules[rule].until_month, rules[rule].until_sunday) + rules[rule].until_hour * 3600u;
    return from < until ? t >= from && t < until : t >= from || t < until;
}

#endif

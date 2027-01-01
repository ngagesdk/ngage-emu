/* The alarms of the Linux user interface (device/phantomos/ui/alarms.h). */
#include "../device/phantomos/ui/alarms.h"
#include "test.h"

#define CHECK(what) CHECK_EQ("alarms: " #what, what, 1)

static unsigned int at(const char *b)
{
    Date d;

    return date_read(b, &d) ? date_seconds(&d) : 0;
}

static int next_is(int hour, int minute, int days, const char *after, const char *want)
{
    Alarm a = { 0 };

    a.hour = (unsigned char)hour;
    a.minute = (unsigned char)minute;
    a.days = (unsigned char)days;
    return alarm_next(&a, at(after)) == at(want);
}

static int length_is(unsigned int s, const char *want)
{
    char b[12];

    alarm_length(b, s);
    return !strcmp(b, want);
}

void test_alarms(void)
{
    char title[16], line[EVENT_TEXT + 1], b[80];
    unsigned int now = at("01.01.2027 07:00"); /* a Friday */
    int i, n;

    CHECK(alarm_weekday(now) == 4);
    CHECK(next_is(7, 30, 0, "01.01.2027 07:00", "01.01.2027 07:30"));
    CHECK(next_is(7, 0, 0, "01.01.2027 07:00", "02.01.2027 07:00"));
    CHECK(next_is(7, 0, 31, "01.01.2027 07:00", "04.01.2027 07:00"));
    CHECK(next_is(7, 0, 16, "01.01.2027 07:00", "08.01.2027 07:00"));
    CHECK(next_is(0, 0, 127, "31.12.2027 23:59", "01.01.2028 00:00"));
    CHECK(length_is(0, "0:00"));
    CHECK(length_is(599, "9:59"));
    CHECK(length_is(600, "10:00"));
    CHECK(length_is(3600, "1:00:00"));
    CHECK(length_is(3600 + 125, "1:02:05"));
    CHECK(length_is(359999, "99:59:59"));
    alarm_days(b, 1 | 4);
    CHECK(!strcmp(b, "Mon Wed"));

    /* from a file, and back to the same lines */
    memset(&cl, 0, sizeof cl);
    alarms_line("alarm\t07:01\t0\ton", 1000);
    alarms_line("alarm\t07:01\t31\ton", 1000);
    alarms_line("alarm\t25:01\t31\ton", 1000);
    alarms_line("timer\t300\t300\t1200", 1000);
    alarms_line("timer\t300\t20\t0", 1000);
    alarms_line("timer\t300\t300\t90000", 1000); /* another clock's */
    alarms_line("nonsense", 1000);
    alarms_line("", 1000);
    CHECK(cl.alarms == 2 && cl.timers == 3 && !cl.timer[2].end);
    alarm_text(b, sizeof b, &cl.alarm[1]);
    CHECK(!strcmp(b, "alarm\t07:01\t31\ton\r\n"));
    timer_text(b, sizeof b, &cl.timer[0]);
    CHECK(!strcmp(b, "timer\t300\t300\t1200\r\n"));
    event_line("01.01.2027 07:02\trings\tBreakfast");
    event_line("01.01.2027 07:01\tquiet\tEarlier");
    event_line("01.01.2027 06:00\trings\tPast");
    event_line("32.01.2027 06:00\trings\tNo such day");
    event_line("01.01.2027\trings\tShort");
    CHECK(cl.events == 3 && !strcmp(cl.event[0].text, "Past") && !strcmp(cl.event[2].text, "Breakfast"));
    event_head(b, sizeof b, &cl.event[2]);
    CHECK(!strcmp(b, "01.01.2027 07:02\trings\t"));
    CHECK(event_first(at("01.01.2027 07:01")) == 1 && event_first(at("02.01.2027 00:00")) == 3);

    /* nothing of the past rings, then each thing once */
    CHECK(!alarms_ring(now, 1000, title, line));
    CHECK(alarms_rest(now, 1000) == 60);
    CHECK(!alarms_ring(now + 59, 1059, title, line));
    CHECK(alarms_ring(now + 60, 1060, title, line) == 2 && !strcmp(title, "Alarm") && !cl.alarm[0].on);
    CHECK(alarms_ring(now + 60, 1060, title, line) == 1 && cl.alarm[1].on);
    CHECK(!alarms_ring(now + 60, 1060, title, line));
    CHECK(alarm_snooze(1060, title, line));
    CHECK(alarms_ring(now + 121, 1121, title, line) == 1 && !strcmp(title, "Calendar") && !strcmp(line, "Breakfast"));
    CHECK(!alarms_ring(now + 121, 1121, title, line));
    CHECK(alarms_rest(now + 121, 1121) == 79);
    CHECK(alarms_ring(now + 200, 1200, title, line) == 2 && !strcmp(line, "5:00 is over") && cl.timer[0].left == 300);
    CHECK(alarms_rest(now + 200, 1200) == 460);
    CHECK(alarms_ring(now + 660, 1660, title, line) == 1 && !strcmp(title, "Alarm"));
    CHECK(alarms_rest(now + 660, 1660) == 3600);

    /* summer time ends: not twice; the clock is set to another day: nothing of the days between */
    cl.alarm[1].days = 127;
    cl.alarm[1].hour = 2;
    alarms_begin(at("31.10.2027 02:00"));
    CHECK(alarms_ring(at("31.10.2027 02:01"), 2000, title, line) == 1);
    CHECK(!alarms_ring(at("31.10.2027 01:30"), 2100, title, line));
    CHECK(!alarms_ring(at("31.10.2027 02:02"), 2200, title, line));
    CHECK(!alarms_ring(at("05.11.2027 12:00"), 2300, title, line));
    CHECK(alarms_ring(at("05.11.2027 12:00") + 50460, 2400, title, line) == 0); /* that is a jump, too */

    /* full, and empty again */
    memset(&cl, 0, sizeof cl);
    for (i = n = 0; i < EVENTS + 5; i++) {
        n += event_add((unsigned int)(EVENTS - i % 7) * 100, 0, "x") != NULL;
    }
    CHECK(n == EVENTS);
    for (i = 1, n = 1; i < cl.events; i++) {
        n &= cl.event[i - 1].when <= cl.event[i].when;
    }
    CHECK(n == 1);
    while (cl.events) {
        event_remove(cl.events / 2);
    }
    CHECK(!alarms_ring(now, 1, title, line) && alarms_rest(now, 1) == 3600);
}

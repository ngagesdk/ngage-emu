/* The calculator of the Linux user interface (device/phantomos/ui/calc.h). */
#include "../device/phantomos/ui/calc.h"
#include "test.h"

#include <stdio.h>

#define CHECK(what) CHECK_EQ("calculator: " #what, what, 1)

/* Types keys as text: n is +/-, d deletes,
 * p is percent, & | ^ < > ~ the bit operations, and upper case hex digits. */
static Calc type(int base, const char *keys)
{
    static const char ops[] = "+-*/%&|^<>~n.=dC"; /* CalcKey's order */
    Calc c;

    memset(&c, 0, sizeof c);
    c.base = base;
    for (; *keys; keys++) {
        if (*keys >= '0' && *keys <= '9') {
            calc_key(&c, (CalcKey)(CALC_DIGIT + *keys - '0'));
        } else if (*keys >= 'a' && *keys <= 'f' && *keys != 'd') {
            calc_key(&c, (CalcKey)(CALC_DIGIT + *keys - 'a' + 10));
        } else if (*keys == 'D') { /* d deletes */
            calc_key(&c, (CalcKey)(CALC_DIGIT + 13));
        } else {
            calc_key(&c, (CalcKey)(strchr(ops, *keys) - ops + 1));
        }
    }
    return c;
}

static int shows(int base, const char *keys, const char *want)
{
    char b[CALC_TEXT];
    Calc c = type(base, keys);

    calc_text(&c, b);
    if (strcmp(c.error ? c.error : b, want)) {
        printf("calculator: shows %s, not %s\n", c.error ? c.error : b, want);
        return 0;
    }
    return 1;
}

static int waits(int base, const char *keys, const char *want)
{
    char b[CALC_TEXT];
    Calc c = type(base, keys);

    calc_first_text(&c, b);
    return !strcmp(b, want);
}

static int changes(int from, unsigned int u, const char *num, int to, const char *want)
{
    char b[CALC_TEXT];
    Calc c;

    memset(&c, 0, sizeof c);
    c.base = from;
    c.u = u;
    c.num = calc_parse(num);
    calc_base(&c, to);
    calc_text(&c, b);
    return !strcmp(c.error ? c.error : b, want);
}

void test_calc(void)
{
    CHECK(shows(0, "", "0"));
    CHECK(shows(0, "0012", "12"));
    CHECK(shows(0, "1.50", "1.50"));
    CHECK(shows(0, ".5+.25=", "0.75"));
    CHECK(shows(0, ".1+.2=", "0.3"));
    CHECK(shows(0, "2+3*4=", "20"));
    CHECK(shows(0, "2+*3=", "6")); /* another operation instead */
    CHECK(shows(0, "5+=", "10"));
    CHECK(shows(0, "5-8=", "-3"));
    CHECK(shows(0, "5n-8n=", "3"));
    CHECK(shows(0, "1000-.001=", "999.999"));
    CHECK(shows(0, "8-8=", "0"));
    CHECK(shows(0, "1/3=", "0.333333333333"));
    CHECK(shows(0, "2/3=", "0.666666666667"));
    CHECK(shows(0, "1/3*3=", "0.999999999999"));
    CHECK(shows(0, "144/12=", "12"));
    CHECK(shows(0, "7/8=", "0.875"));
    CHECK(shows(0, "1/0=", "Division by 0"));
    CHECK(shows(0, "1/0=7", "7"));
    CHECK(shows(0, "999999999999+1=", "1e+12"));
    CHECK(shows(0, "999999999999*999999999999=", "9.99999999998e+23"));
    CHECK(shows(0, "1234567890123", "123456789012")); /* 12 digits */
    CHECK(shows(0, "1/8/100000=", "1.25e-6"));
    CHECK(shows(0, ".00012*1=", "0.00012"));
    CHECK(shows(0, "200+10%=", "220"));
    CHECK(shows(0, "200*10%=", "20"));
    CHECK(shows(0, "50%", "0.5"));
    CHECK(shows(0, "12.5ddd", "1"));
    CHECK(shows(0, "5ndd", "0"));
    CHECK(shows(0, "2+3=d", "0"));
    CHECK(shows(0, "2+3=4", "4"));
    CHECK(shows(0, "n5", "5")); /* a sign needs a number first */

    CHECK(shows(16, "ff+1=", "100"));
    CHECK(shows(16, "Dea", "DEA"));
    CHECK(shows(16, "ffffffffff", "FFFFFFFF")); /* no more fits */
    CHECK(shows(16, "0-1=", "FFFFFFFF"));
    CHECK(shows(16, "ffffffff/2=", "7FFFFFFF"));
    CHECK(shows(16, "f0&3c=", "30"));
    CHECK(shows(16, "f0|3c=", "FC"));
    CHECK(shows(16, "f0^3c=", "CC"));
    CHECK(shows(16, "0~", "FFFFFFFF"));
    CHECK(shows(16, "1<1f=", "80000000"));
    CHECK(shows(16, "1<20=", "0"));
    CHECK(shows(16, "80000000>1f=", "1"));
    CHECK(shows(16, "5%0=", "Division by 0"));
    CHECK(shows(16, "ffd", "F"));
    CHECK(shows(2, "1021", "101")); /* no 2 */
    CHECK(shows(8, "17+1=", "20"));
    CHECK(shows(10, "7n/2=", "-3"));
    CHECK(shows(10, "7n%4=", "-3"));
    CHECK(shows(10, "8n>1=", "-4"));
    CHECK(shows(10, "1n>40=", "-1"));
    CHECK(shows(10, "2147483648", "214748364"));
    CHECK(shows(10, "2147483647+1=", "-2147483648"));
    CHECK(shows(10, "2147483647+1=/1n=", "-2147483648"));
    CHECK(shows(10, "3.", "3"));

    CHECK(waits(0, "12.5*3", "12.5 x"));
    CHECK(waits(16, "ff^3", "FF XOR"));
    CHECK(waits(16, "ff^3=", ""));

    CHECK(changes(0, 0, "255.9", 16, "FF"));
    CHECK(changes(0, 0, "-1", 16, "FFFFFFFF"));
    CHECK(changes(0, 0, "4294967295", 16, "FFFFFFFF"));
    CHECK(changes(0, 0, "4294967296", 16, "More than 32 bits"));
    CHECK(changes(0, 0, "-2147483648", 10, "-2147483648"));
    CHECK(changes(0, 0, "-2147483649", 10, "More than 32 bits"));
    CHECK(changes(0, 0, "0.5", 2, "0"));
    CHECK(changes(16, 255, "0", 2, "11111111"));
    CHECK(changes(10, 0u - 5u, "0", 0, "-5"));
    CHECK(changes(10, 1000000, "0", 0, "1000000"));
}

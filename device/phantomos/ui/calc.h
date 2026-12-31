/* The calculator's arithmetic, without its screen, so tests/test_calc.c can
 * check it on a PC. Two kinds of numbers:
 *
 *  - base 0, the everyday one: 12 decimal digits and an exponent. It counts
 *    in decimal, so 0.1 + 0.2 is 0.3;
 *  - base 2, 8, 10 and 16: 32 bits. Base 10 takes them as signed, the others
 *    as unsigned, which matters for /, % and >>.
 *
 * It works from left to right, as a desk calculator: 2 + 3 x 4 is 20. */
#ifndef CALC_H
#define CALC_H

#include <string.h>

#define CALC_DIGITS 12
#define CALC_MAX_E  99
#define CALC_TEXT   40 /* bytes calc_text() needs */

/* 0.d0 d1 d2 ... x 10^e; d0 is 0 only for zero. */
typedef struct CalcNum
{
    int neg, e;
    unsigned char d[CALC_DIGITS];
} CalcNum;

typedef enum CalcKey
{
    CALC_NONE, /* no operation waits */
    CALC_ADD,
    CALC_SUB,
    CALC_MUL,
    CALC_DIV,
    CALC_MOD, /* in base 0 percent, at once */
    CALC_AND,
    CALC_OR,
    CALC_XOR,
    CALC_SHL,
    CALC_SHR,
    CALC_NOT, /* these at once */
    CALC_NEG,
    CALC_POINT,
    CALC_EQUALS,
    CALC_DELETE, /* a digit, or a result as a whole */
    CALC_CLEAR,
    CALC_DIGIT = 32 /* and the digit's value */
} CalcKey;

typedef struct Calc
{
    int base;
    CalcKey op;               /* waits for its second number */
    int given;                /* a number came since op */
    int typing;               /* the next digit goes behind the others */
    const char *error;        /* or NULL; the next key clears it */
    CalcNum first, num;       /* base 0 */
    char in[CALC_DIGITS + 3]; /* what was typed of num, with sign and point */
    unsigned int ufirst, u;   /* the other bases */
} Calc;

/* s at the end of b, which has the room. */
static void calc_put(char *b, const char *s)
{
    memcpy(b + strlen(b), s, strlen(s) + 1);
}

/* --- decimal numbers --- */

static int calc_zero(const CalcNum *a)
{
    return !a->d[0];
}

/* The n digits w, 0.w0 w1 ... x 10^e, rounded. */
static CalcNum calc_round(const int *w, int n, int e, int neg)
{
    CalcNum r;
    int i, k = 0;

    memset(&r, 0, sizeof r);
    while (k < n && !w[k]) {
        k++;
    }
    if (k == n) {
        return r;
    }
    r.neg = neg;
    r.e = e - k;
    for (i = 0; i < CALC_DIGITS && k + i < n; i++) {
        r.d[i] = (unsigned char)w[k + i];
    }
    if (k + CALC_DIGITS < n && w[k + CALC_DIGITS] >= 5) {
        for (i = CALC_DIGITS - 1; i >= 0 && r.d[i] == 9; i--) {
            r.d[i] = 0;
        }
        if (i >= 0) {
            r.d[i]++;
        } else { /* 99..9 */
            r.d[0] = 1;
            r.e++;
        }
    }
    if (r.e < -CALC_MAX_E) {
        memset(&r, 0, sizeof r);
    }
    return r;
}

static CalcNum calc_add(CalcNum a, CalcNum b)
{
    int w[2 * CALC_DIGITS + 2], i, shift, carry = 0;

    if (calc_zero(&a)) {
        return b;
    }
    if (calc_zero(&b)) {
        return a;
    }
    if (a.e < b.e || (a.e == b.e && memcmp(a.d, b.d, CALC_DIGITS) < 0)) {
        CalcNum t = a;
        a = b;
        b = t;
    }
    shift = a.e - b.e;
    if (shift > CALC_DIGITS) {
        return a;
    }
    memset(w, 0, sizeof w);
    for (i = 0; i < CALC_DIGITS; i++) {
        w[1 + i] += a.d[i];
        w[1 + shift + i] += a.neg == b.neg ? b.d[i] : -b.d[i];
    }
    for (i = 2 * CALC_DIGITS + 1; i >= 0; i--) {
        w[i] += carry;
        carry = w[i] < 0 ? -1 : w[i] / 10;
        w[i] -= carry * 10;
    }
    return calc_round(w, 2 * CALC_DIGITS + 2, a.e + 1, a.neg);
}

static CalcNum calc_mul(const CalcNum *a, const CalcNum *b)
{
    int w[2 * CALC_DIGITS], i, j;

    memset(w, 0, sizeof w);
    for (i = 0; i < CALC_DIGITS; i++) {
        for (j = 0; j < CALC_DIGITS; j++) {
            w[i + j + 1] += a->d[i] * b->d[j];
        }
    }
    for (i = 2 * CALC_DIGITS - 1; i > 0; i--) {
        w[i - 1] += w[i] / 10;
        w[i] %= 10;
    }
    return calc_round(w, 2 * CALC_DIGITS, a->e + b->e, a->neg != b->neg);
}

/* b is not zero. */
static CalcNum calc_div(const CalcNum *a, const CalcNum *b)
{
    int w[CALC_DIGITS + 2], rest[CALC_DIGITS + 1], i, j;

    rest[0] = 0;
    for (i = 0; i < CALC_DIGITS; i++) {
        rest[i + 1] = a->d[i];
    }
    for (i = 0; i < CALC_DIGITS + 2; i++) {
        for (w[i] = 0;; w[i]++) {
            if (!rest[0]) {
                for (j = 0; j < CALC_DIGITS && rest[j + 1] == b->d[j]; j++) {
                }
                if (j < CALC_DIGITS && rest[j + 1] < b->d[j]) {
                    break;
                }
            }
            for (j = CALC_DIGITS; j > 0; j--) {
                rest[j] -= b->d[j - 1];
                if (rest[j] < 0) {
                    rest[j] += 10;
                    rest[j - 1]--;
                }
            }
        }
        for (j = 0; j < CALC_DIGITS; j++) {
            rest[j] = rest[j + 1];
        }
        rest[CALC_DIGITS] = 0;
    }
    return calc_round(w, CALC_DIGITS + 2, a->e - b->e + 1, a->neg != b->neg);
}

static CalcNum calc_from(unsigned int u, int neg)
{
    int w[10], i;

    for (i = 9; i >= 0; i--) {
        w[i] = (int)(u % 10);
        u /= 10;
    }
    return calc_round(w, 10, 10, neg);
}

/* As typed: "-12.5". */
static CalcNum calc_parse(const char *s)
{
    int w[CALC_DIGITS], n = 0, e = 0, point = 0, neg = *s == '-';

    for (s += neg; *s; s++) {
        if (*s == '.') {
            point = 1;
        } else if (n < CALC_DIGITS) {
            w[n++] = *s - '0';
            e += !point;
        }
    }
    return calc_round(w, n, e, neg);
}

/* b holds CALC_TEXT bytes. */
static void calc_num_text(const CalcNum *a, char *b)
{
    int n = CALC_DIGITS, i, e = a->e, small = 0;

    if (calc_zero(a)) {
        b[0] = '0';
        b[1] = 0;
        return;
    }
    while (!a->d[n - 1]) {
        n--;
    }
    if (a->neg) {
        *b++ = '-';
    }
    if (e > CALC_DIGITS || e < -4) { /* 1.5e+20 */
        small = e - 1;
        e = 1;
    }
    if (e <= 0) {
        *b++ = '0';
        *b++ = '.';
        for (i = e; i < 0; i++) {
            *b++ = '0';
        }
    }
    for (i = 0; i < n || i < e; i++) {
        if (i && i == e) {
            *b++ = '.';
        }
        *b++ = (char)('0' + (i < n ? a->d[i] : 0));
    }
    if (small) {
        *b++ = 'e';
        *b++ = small < 0 ? '-' : '+';
        small = small < 0 ? -small : small;
        if (small >= 100) {
            *b++ = (char)('0' + small / 100);
        }
        if (small >= 10) {
            *b++ = (char)('0' + small / 10 % 10);
        }
        *b++ = (char)('0' + small % 10);
    }
    *b = 0;
}

/* --- 32 bits --- */

/* u in a base; b holds CALC_TEXT bytes. */
static void calc_base_text(unsigned int u, int base, char *b)
{
    char t[32];
    int n = 0;

    if (base == 10 && u >> 31) {
        *b++ = '-';
        u = 0u - u;
    }
    do {
        t[n++] = "0123456789ABCDEF"[u % (unsigned int)base];
        u /= (unsigned int)base;
    } while (u);
    while (n) {
        *b++ = t[--n];
    }
    *b = 0;
}

static unsigned int calc_bits(const Calc *c, unsigned int a, unsigned int b)
{
    int is_signed = c->base == 10, minus_a = is_signed && a >> 31, minus_b = is_signed && b >> 31;
    unsigned int r;

    switch (c->op) {
    case CALC_ADD:
        return a + b;
    case CALC_SUB:
        return a - b;
    case CALC_MUL:
        return a * b;
    case CALC_DIV:
        r = (minus_a ? 0u - a : a) / (minus_b ? 0u - b : b);
        return minus_a != minus_b ? 0u - r : r;
    case CALC_MOD: /* the sign of the first number, as in C */
        r = (minus_a ? 0u - a : a) % (minus_b ? 0u - b : b);
        return minus_a ? 0u - r : r;
    case CALC_AND:
        return a & b;
    case CALC_OR:
        return a | b;
    case CALC_XOR:
        return a ^ b;
    case CALC_SHL:
        return b < 32 ? a << b : 0;
    case CALC_SHR:
        r = b < 32 ? a >> b : 0;
        return minus_a && b ? r | (b < 32 ? ~0u << (32 - b) : ~0u) : r;
    default:
        return b;
    }
}

/* --- the keys --- */

static void calc_clear(Calc *c)
{
    int base = c->base;

    memset(c, 0, sizeof *c);
    c->base = base;
}

static void calc_fail(Calc *c, const char *why)
{
    calc_clear(c);
    c->error = why;
}

static void calc_check(Calc *c)
{
    if (c->num.e > CALC_MAX_E) {
        calc_fail(c, "Too large");
    }
}

/* What waits, with the number that is there now. */
static void calc_finish(Calc *c)
{
    if ((c->op == CALC_DIV || c->op == CALC_MOD) && (c->base ? !c->u : calc_zero(&c->num))) {
        calc_fail(c, "Division by 0");
        return;
    }
    if (c->base) {
        c->u = calc_bits(c, c->ufirst, c->u);
        return;
    }
    switch (c->op) {
    case CALC_SUB:
        c->num.neg = !c->num.neg; /* fall through */
    case CALC_ADD:
        c->num = calc_add(c->first, c->num);
        break;
    case CALC_MUL:
        c->num = calc_mul(&c->first, &c->num);
        break;
    case CALC_DIV:
        c->num = calc_div(&c->first, &c->num);
        break;
    default:
        break;
    }
    calc_check(c);
}

static void calc_digit(Calc *c, int digit)
{
    size_t n;

    if (digit >= (c->base ? c->base : 10)) {
        return;
    }
    if (!c->typing) {
        c->u = 0;
        c->in[0] = 0;
    }
    c->typing = c->given = 1;
    if (c->base) {
        unsigned int most = c->base == 10 ? 0x7FFFFFFFu : 0xFFFFFFFFu;

        if (c->u <= (most - (unsigned int)digit) / (unsigned int)c->base) {
            c->u = c->u * (unsigned int)c->base + (unsigned int)digit;
        }
        return;
    }
    n = strlen(c->in);
    if (!strcmp(c->in, "0") || !strcmp(c->in, "-0")) {
        n--; /* no zeros in front */
    }
    if (n - (c->in[0] == '-') - (strchr(c->in, '.') != NULL) < CALC_DIGITS) {
        c->in[n] = (char)('0' + digit);
        c->in[n + 1] = 0;
    }
    c->num = calc_parse(c->in);
}

static void calc_delete(Calc *c)
{
    size_t n = strlen(c->in);

    if (!c->typing) {
        c->u = 0;
        memset(&c->num, 0, sizeof c->num);
    } else if (c->base) {
        c->u /= (unsigned int)c->base;
    } else {
        c->in[n - 1] = 0;
        if (n == 1 || !strcmp(c->in, "-")) {
            c->in[0] = '0';
            c->in[1] = 0;
        }
        c->num = calc_parse(c->in);
    }
}

static void calc_key(Calc *c, CalcKey key)
{
    static const CalcNum percent = { 0, -1, { 1 } }; /* 0.01 */

    if (c->error) {
        calc_clear(c);
        if (key == CALC_DELETE) {
            return;
        }
    }
    if (key >= CALC_DIGIT) {
        calc_digit(c, (int)key - CALC_DIGIT);
        return;
    }
    switch (key) {
    case CALC_NONE:
        break;
    case CALC_CLEAR:
        calc_clear(c);
        break;
    case CALC_DELETE:
        calc_delete(c);
        break;
    case CALC_POINT:
        if (!c->base) {
            if (!c->typing) {
                calc_digit(c, 0);
            }
            if (!strchr(c->in, '.')) {
                calc_put(c->in, ".");
            }
        }
        break;
    case CALC_NOT:
        c->u = ~c->u;
        c->typing = 0;
        c->given = 1;
        break;
    case CALC_NEG:
        if (c->base) {
            c->u = 0u - c->u;
            c->typing = 0;
        } else if (c->typing) {
            if (c->in[0] == '-') {
                memmove(c->in, c->in + 1, strlen(c->in));
            } else {
                memmove(c->in + 1, c->in, strlen(c->in) + 1);
                c->in[0] = '-';
            }
            c->num = calc_parse(c->in);
        } else if (!calc_zero(&c->num)) {
            c->num.neg = !c->num.neg;
        }
        c->given = 1;
        break;
    case CALC_EQUALS:
        if (c->op) {
            calc_finish(c);
        }
        c->op = CALC_NONE;
        c->typing = 0;
        c->given = 1;
        break;
    case CALC_MOD:
        if (!c->base) { /* 200 + 10 % is 220, 200 x 10 % is 20 */
            c->num = calc_mul(&c->num, &percent);
            if (c->op == CALC_ADD || c->op == CALC_SUB) {
                c->num = calc_mul(&c->num, &c->first);
                calc_check(c);
            }
            c->typing = 0;
            c->given = 1;
            break;
        } /* fall through */
    default:
        if (c->op && c->given) {
            calc_finish(c);
        }
        if (!c->error) {
            c->first = c->num;
            c->ufirst = c->u;
            c->op = key;
            c->typing = c->given = 0;
        }
        break;
    }
}

/* The number on the screen in another base; from and to base 0 what waits is
 * dropped, and a fraction too. */
static void calc_base(Calc *c, int base)
{
    unsigned int u = c->u, i;
    CalcNum num = c->num;

    if (c->error || !c->base == !base) {
        c->base = base;
        c->typing = 0;
        return;
    }
    c->base = base;
    calc_clear(c);
    c->given = 1;
    if (!base) {
        c->num = calc_from(u >> 31 ? 0u - u : u, (int)(u >> 31));
        return;
    }
    for (i = 0, u = 0; (int)i < num.e; i++) {
        unsigned int digit = i < CALC_DIGITS ? num.d[i] : 0;

        if (u > (0xFFFFFFFFu - digit) / 10) {
            calc_fail(c, "More than 32 bits");
            return;
        }
        u = u * 10 + digit;
    }
    if (num.neg && u > 0x80000000u) {
        calc_fail(c, "More than 32 bits");
        return;
    }
    c->u = num.neg ? 0u - u : u;
}

/* The number on the screen; b holds CALC_TEXT bytes. */
static void calc_text(const Calc *c, char *b)
{
    if (c->base) {
        calc_base_text(c->u, c->base, b);
    } else if (c->typing) {
        memcpy(b, c->in, sizeof c->in);
    } else {
        calc_num_text(&c->num, b);
    }
}

/* The one that waits, with its operation, or "". */
static void calc_first_text(const Calc *c, char *b)
{
    static const char *const names[] = { "", "+", "-", "x", "/", "%", "AND", "OR", "XOR", "<<", ">>" };

    b[0] = 0;
    if (c->op) {
        if (c->base) {
            calc_base_text(c->ufirst, c->base, b);
        } else {
            calc_num_text(&c->first, b);
        }
        calc_put(b, " ");
        calc_put(b, names[c->op]);
    }
}

#endif
